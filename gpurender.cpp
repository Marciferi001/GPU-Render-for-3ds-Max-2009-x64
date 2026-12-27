/**********************************************************************
    gpurender.cpp - GPU Render for 3ds Max 2009 x64

    The renderer plugin's render flow (its rollups: panel.cpp, settings:
    settings.cpp, GPUs: backends.h/.cpp, ActiveShade: activeshade.cpp):
      export the scene (export.cpp) -> region / exposure / depth of field
      -> texture memory
      -> trace on the GPUs (or the CPU fallback, cpurender.cpp)
      -> denoise (denoise.cpp) -> write the Max frame buffer.
    Every render writes a diagnostic log to %TEMP%\gpurender_log.txt.
    Also registers the GPU PBR Material (pbrmtl.cpp).
 **********************************************************************/

#include "gpurender.h"

HINSTANCE hInstance = NULL;
LastRender gLast;
GrElementCompat gElementCompat;

TCHAR* GrGetString(int id)
{
    static TCHAR buf[256];
    if (hInstance && LoadString(hInstance, id, buf, sizeof(buf) / sizeof(buf[0])))
        return buf;
    return _T("");
}

//---------------------------------------------------------------------
// Open / Render / Close
//---------------------------------------------------------------------
// Max's renderers call RenderBegin on everything in the scene before
// rendering and RenderEnd afterwards: objects and modifiers switch to their
// render state then (TurboSmooth / MeshSmooth render iterations, Hair and
// Fur's geometry, particle render counts, ...). ActiveShade does it only for passes
// that read shapes again (GrIRender::DoRender).
class GrRenderStateProc : public RefEnumProc
{
public:
    TimeValue t;
    bool begin;
    ULONG flags;
    GrRenderStateProc(TimeValue tt, bool b, ULONG f) : t(tt), begin(b), flags(f) {}
    int proc(ReferenceMaker* rm)
    {
        if (begin) rm->RenderBegin(t, flags); else rm->RenderEnd(t);
        return REF_ENUM_CONTINUE;
    }
};

static void GrEnumNodes(INode* n, RefEnumProc& p)
{
    if (!n) return;
    n->EnumRefHierarchy(p);
    for (int i = 0; i < n->NumberOfChildren(); i++)
        GrEnumNodes(n->GetChildNode(i), p);
}

void GrRenderState(INode* scene, TimeValue t, bool begin, ULONG flags)
{
    GrRenderStateProc p(t, begin, flags);
    p.BeginEnumeration();
    GrEnumNodes(scene, p);
    p.EndEnumeration();
}

// Animation time report: %TEMP%\gpurender_frames.txt (first: start a new file).
static void GrFrameNote(bool first, const TCHAR* fmt, ...)
{
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 40) return;
    _tcscat(path, _T("gpurender_frames.txt"));
    FILE* f = _tfopen(path, first ? _T("w") : _T("a"));
    if (!f) return;
    va_list a;
    va_start(a, fmt);
    _vftprintf(f, fmt, a);
    va_end(a);
    _ftprintf(f, _T("\n"));
    fclose(f);
}

int GPURenderer::Open(INode* scene, INode* vnode, ViewParams* viewPar, RendParams& rp,
                      HWND hwnd, DefaultLight* defaultLights, int numDefLights,
                      RendProgressCallback* prog)
{
    sceneNode = scene;
    viewNode  = vnode;
    history = TemporalHistory();
    framesSinceOpen = 0;
    animCache = false;
    animStartMs = GetTickCount(); animSlowMs = 0; animSlowFrame = 0;
    if (scene && !renderBegun)
    {
        if (!rp.inMtlEdit) BroadcastNotification(NOTIFY_PRE_RENDER, (void*)&rp);   // as Max's renderers do
        GrRenderState(scene, GetCOREInterface()->GetTime(), true, rp.inMtlEdit ? RENDERBEGIN_IN_MEDIT : 0);
        renderBegun = true;
    }
    if (viewPar)
        viewParams = *viewPar;
    RP = rp;
    defLights.clear();
    for (int i = 0; defaultLights && i < numDefLights; i++)
        defLights.push_back(defaultLights[i]);
    return 1;
}

// Max's exposure controls that look at the image (Automatic, Linear)
// sample it in BuildMaps by asking for a sub-render. We give them the
// finished render instead: every pixel goes to SubRenderSample, and the
// requested bitmap gets a scaled copy.
class GrToneContext : public RenderMapsContext
{
public:
    ToneOperator* op;
    const float* rgba;
    int w, h;
    ViewParams view;
    int samples;
    GrToneContext(ToneOperator* o, const float* px, int ww, int hh, const ViewParams& v)
        : op(o), rgba(px), w(ww), h(hh), view(v), samples(0) {}
    INode* GetNode() { return NULL; }
    int NodeRenderID() { return 0; }
    void GetCurrentViewParams(ViewParams& vp) { vp = view; }
    void GetSubRendParams(SubRendParams& srp)
    {
        srp.rendType = RENDTYPE_NORMAL;
        srp.fieldRender = FALSE; srp.evenLines = FALSE; srp.doingMirror = FALSE; srp.doEnvMap = TRUE;
        srp.devWidth = w; srp.devHeight = h; srp.devAspect = 1.0f;
        srp.xorg = 0; srp.yorg = 0; srp.xmin = 0; srp.ymin = 0; srp.xmax = w; srp.ymax = h;
        srp.blowupCenter = Point2(0.5f, 0.5f); srp.blowupFactor = Point2(1.0f, 1.0f);
    }
    int SubMtlIndex() { return 0; }
    void SetSubMtlIndex(int) {}
    void FindMtlPlane(float pl[4]) { pl[0] = pl[1] = pl[3] = 0.0f; pl[2] = 1.0f; }
    void FindMtlScreenBox(Rect& sbox, Matrix3*, int) { sbox.left = 0; sbox.top = 0; sbox.right = w; sbox.bottom = h; }
    Box3 CameraSpaceBoundingBox() { return Box3(); }
    Box3 ObjectSpaceBoundingBox() { return Box3(); }
    Matrix3 ObjectToWorldTM() { return Matrix3(1); }
    int Render(Bitmap* bm, ViewParams&, SubRendParams&, Point4*, int)
    {
        // At most about 250,000 samples.
        int step = 1;
        while ((w / step) * (h / step) > 250000) step++;
        for (int y = 0; y < h; y += step)
            for (int x = 0; x < w; x += step)
            {
                const float* p = rgba + ((size_t)y * w + x) * 4;
                float e[3] = { p[0], p[1], p[2] };
                op->SubRenderSample(e);
                samples++;
            }
        if (bm && bm->Width() > 0 && bm->Height() > 0)
        {
            int bw = bm->Width(), bh = bm->Height();
            std::vector<BMM_Color_fl> row(bw);
            for (int y = 0; y < bh; y++)
            {
                int sy = (int)((y + 0.5f) * h / bh);
                for (int x = 0; x < bw; x++)
                {
                    int sx = (int)((x + 0.5f) * w / bw);
                    const float* p = rgba + ((size_t)(sy < h ? sy : h - 1) * w + (sx < w ? sx : w - 1)) * 4;
                    row[x] = BMM_Color_fl(p[0], p[1], p[2], p[3]);
                }
                bm->PutPixels(0, y, bw, &row[0]);
            }
        }
        return 1;
    }
};

// Focus distance of a camera: the distance to its target when it has one
// (the camera's own stored value is only updated when the viewports redraw),
// else its Target Distance.
static float FocusDistance(CameraObject* co, INode* camNode, TimeValue t)
{
    INode* tgt = camNode ? camNode->GetTarget() : NULL;
    if (tgt)
    {
        float d = Length(tgt->GetNodeTM(t).GetTrans() - camNode->GetNodeTM(t).GetTrans());
        if (d > 0.0f) return d;
    }
    return co->GetTDist(t);
}

// Copies finished rows from the CPU renderer into the Max frame buffer.
// mr Photographic Exposure Control. Max's exposure-control interface
// passes it through unchanged (mental ray applies it as a lens shader), so
// it is applied here, with the curve measured from mental ray
// (tests\probes\mrexpo_curve.ms): x = k L / whitepoint; highlights
// t = x (1 + burn x) / (1 + x); shadows below 1: t^1.5 (1 - t^2c) + t t^2c
// (c = Shadows); then ^ 1 / (gamma x midtones). k = 533.76 / 2^EV for
// mr Sun / mr Sky values; other light is divided by physical scale / pi
// (gMrPhysBoost scales the mr lights up instead).
struct MrPhoto
{
    bool  on;
    float k, burn, shadows, invGamma;
    float wp[3];          // divide by (the whitepoint, green = 1)
    float sat, vig;       // Saturation, Vignetting
    MrPhoto() : on(false), sat(1.0f), vig(0.0f) {}

    void Read(ToneOperator* op, TimeValue t)
    {
        TSTR cls;
        op->GetClassName(cls);
        on = _tcsicmp(cls.data(), _T("mr Photographic Exposure Control")) == 0;
        if (!on) return;
        float ev = PbFloat(op, _T("exposure_value"), t, 15.0f);
        if (PbInt(op, _T("exposure_mode"), t, 0) == 1)
        {
            // Shutter 1/N s, f-stop, film ISO: EV at ISO 100.
            float n = PbFloat(op, _T("f_stop"), t, 16.0f), sh = PbFloat(op, _T("shutter_speed"), t, 125.0f);
            float iso = PbFloat(op, _T("film_iso"), t, 100.0f);
            ev = logf(rtMaxf(n * n * sh, 1e-6f) / rtMaxf(iso / 100.0f, 1e-6f)) / logf(2.0f);
        }
        float phys = rtMaxf(PbFloat(op, _T("physical_scale"), t, 1500.0f), 1e-3f);
        gMrPhysBoost = phys / 3.14159265f;
        k = 533.76f * powf(2.0f, -ev) / gMrPhysBoost;
        burn = PbFloat(op, _T("burn_highlights"), t, 0.25f);
        shadows = rtMaxf(0.0f, PbFloat(op, _T("shadows"), t, 0.2f));
        float g = PbInt(op, _T("gammaOnOff"), t, 1) ? PbFloat(op, _T("gamma"), t, 2.2f) : 1.0f;
        invGamma = 1.0f / rtMaxf(g * PbFloat(op, _T("midtones"), t, 1.0f), 1e-3f);
        Color w = PbColor(op, _T("WhitePoint"), t, Color(1.0f, 1.0f, 1.0f));
        float wg = rtMaxf(w.g, 1e-6f);
        wp[0] = rtMaxf(w.r / wg, 1e-3f); wp[1] = 1.0f; wp[2] = rtMaxf(w.b / wg, 1e-3f);
        GrLog(_T("  mr Photographic: EV %.2f, highlights %.2f, shadows %.2f, gamma x midtones %.2f, physical scale %.0f"),
              ev, burn, shadows, 1.0f / invGamma, phys);
        // Saturation and Vignetting, measured against mental ray
        // (tests\probes\mrexpo_settings.ms): saturation mixes each colour
        // with its Rec. 709 luminance before the gamma; vignetting darkens
        // the final image by 1 - k sin^2 (angle off axis), k = 0.2518 v / (1 + 0.018 v)
        // (fitted at v = 2, 5, 10).
        sat = rtMaxf(0.0f, PbFloat(op, _T("saturation"), t, 1.0f));
        vig = rtMaxf(0.0f, PbFloat(op, _T("vignetting"), t, 0.0f));
    }

    float Map(float L, int c) const
    {
        float x = rtMaxf(0.0f, L * k / wp[c]);
        float tt = x * (1.0f + burn * x) / (1.0f + x);
        if (tt < 1.0f)
        {
            float s = powf(tt, 2.0f * shadows);
            tt = tt * sqrtf(tt) * (1.0f - s) + tt * s;
        }
        return tt;
    }

    // The whole mapping of a pixel: curve, saturation, gamma, vignetting
    // (s2: sin^2 of the pixel's angle off the view axis).
    void MapRgb(const float* px, float* e, float s2) const
    {
        for (int c = 0; c < 3; c++) e[c] = Map(px[c], c);
        if (fabsf(sat - 1.0f) > 1e-4f)
        {
            float L = 0.2126f * e[0] + 0.7152f * e[1] + 0.0722f * e[2];
            for (int c = 0; c < 3; c++) e[c] = rtMaxf(0.0f, L + sat * (e[c] - L));
        }
        float v = vig > 0.0f ? rtMaxf(0.0f, 1.0f - 0.2518f * vig / (1.0f + 0.018f * vig) * s2) : 1.0f;
        for (int c = 0; c < 3; c++) e[c] = powf(e[c], invGamma) * v;
    }
};

class BitmapMonitor : public CpuRenderMonitor
{
public:
    Bitmap* bm;
    RendProgressCallback* prog;
    int width, height;     // rendered image
    int ox, oy;            // where it goes in the bitmap (render region)
    std::vector<unsigned char> pushed;
    std::vector<BMM_Color_fl> row;
    ToneOperator* tone;    // Max's exposure control (Environment dialog), or NULL
    bool toneBG;           // also apply it to the background
    MrPhoto mrp;           // tone is the mr Photographic Exposure Control
    RtCamera cam;          // for vignetting (angle of each pixel off the axis)

    BitmapMonitor(Bitmap* b, RendProgressCallback* p, int w, int h, int x0 = 0, int y0 = 0)
        : bm(b), prog(p), width(w), height(h), ox(x0), oy(y0), pushed(h, 0), row(w), tone(NULL), toneBG(false) {}

    BMM_Color_fl Out(const float* px, int x, int y)
    {
        if (!tone) return BMM_Color_fl(px[0], px[1], px[2], px[3]);
        float e[3] = { px[0], px[1], px[2] };
        if (mrp.on)
        {
            float s2 = 0.0f;
            if (mrp.vig > 0.0f && !cam.ortho)
            {
                float fx = cam.winX0 + (x + 0.5f) * cam.winInv, fy = cam.winY0 + (y + 0.5f) * cam.winInv;
                float tx = (fx - cam.cx) / cam.xscale, ty = (fy - cam.cy) / cam.yscale;
                float t2 = tx * tx + ty * ty;
                s2 = t2 / (1.0f + t2);
            }
            mrp.MapRgb(px, e, s2);
        }
        else tone->ScaledToRGB(e);
        // Without "Process Background", only the covered part is mapped.
        float k = toneBG ? 1.0f : (px[3] < 0.0f ? 0.0f : (px[3] > 1.0f ? 1.0f : px[3]));
        return BMM_Color_fl(e[0] * k + px[0] * (1.0f - k), e[1] * k + px[1] * (1.0f - k),
                            e[2] * k + px[2] * (1.0f - k), px[3]);
    }

    // Max's exposure control (Rendering > Environment > Exposure Control), or NULL.
    ToneOperator* SetTone(ToneOperator* op, TimeValue t, MrPhoto& photo)
    {
        tone = op && !op->TestAFlag(A_TONEOP_DISABLED) ? op : NULL;
        if (!tone) return NULL;
        Interval iv = FOREVER;
        tone->Update(t, iv);
        toneBG = tone->GetProcessBackground() != FALSE;
        if (!photo.on) photo.Read(op, t);
        mrp = photo;
        TSTR cls;
        tone->GetClassName(cls);
        GrLog(_T("Exposure control: %s (physical scale %.0f%s)"), cls.data(), tone->GetPhysicalUnit(t),
              toneBG ? _T(", background too") : _T(""));
        return tone;
    }

    void Reset() { std::fill(pushed.begin(), pushed.end(), 0); }
    // Every row has had at least one pass (so every pixel has a value).
    bool AllRowsSeen() const
    {
        for (size_t y = 0; y < pushed.size(); y++) if (!pushed[y]) return false;
        return true;
    }

    // rowDone[y] is a version number: push the row whenever it changed.
    bool Update(const float* rgba, const unsigned char* rowDone, int rowsDone)
    {
        bool any = false;
        for (int y = 0; y < height; y++)
        {
            if (!rowDone[y] || pushed[y] == rowDone[y]) continue;
            const float* src = rgba + (size_t)y * width * 4;
            for (int x = 0; x < width; x++)
                row[x] = Out(src + x * 4, x, y);
            bm->PutPixels(ox, oy + y, width, &row[0]);
            pushed[y] = rowDone[y];
            any = true;
        }
        if (any)
            bm->RefreshWindow();
        if (prog && prog->Progress(rowsDone, height) == RENDPROG_ABORT)
            return false;
        return true;
    }
};

// Progress callback from the CUDA DLL (called on this thread).
static int __cdecl GpuProgress(void* user, const float* rgba, const unsigned char* rowDone, int rowsDone)
{
    return static_cast<BitmapMonitor*>(user)->Update(rgba, rowDone, rowsDone) ? 1 : 0;
}

//---------------------------------------------------------------------
// The work queue: several back ends (the CUDA DLL's GPUs, the CPU) render
// one image at the same time, each taking the next rows when it is free,
// so faster ones take more: the GPUs a band at a time, the CPU (much slower)
// a row per thread, so it never holds up the end with a band of its own. Each writes only its own rows of
// the shared image and render elements. Their progress callbacks run on
// their own threads and only record; this (Max's) thread shows the image.
//---------------------------------------------------------------------
struct GrQueue;

struct GrQueueGpu                         // one back end's share (its GPUs)
{
    GrQueue* q;
    int backend;
    unsigned localMask;                   // its GPUs, in its own numbering
    TSTR names;                           // "GPUs 0, 1" (plugin numbering), for the log
    std::vector<unsigned char> ver;       // per row: version (as rowDone)
    int rows;                             // progress, rows' worth
    volatile LONG bands;
    int result;
    TSTR error;
    GrcRenderStats stats;
};

struct GrQueue
{
    volatile LONG next, abort;            // next: the first row not handed out
    volatile LONG rowsCpu;                // rows the CPU took
    int bandRows, height;
    CRITICAL_SECTION lock;
    GrQueueGpu gpu[8];
    int nGpu;
    std::vector<unsigned char> cpuVer;    // per row: done by the CPU
    int cpuRows;
    const RtScene* scene;
    int width, aa;
    float noise;
    int cpuThreads;
    GrcOptions opt;
    float* rgba;
    float* aov;
    CpuRenderResult cpuResult;

    bool Take(int rows, int* y0, int* y1)
    {
        if (abort) return false;
        LONG first = InterlockedExchangeAdd(&next, rows);
        if (first >= height) return false;
        *y0 = (int)first;
        *y1 = *y0 + rows < height ? *y0 + rows : height;
        return true;
    }
};

static int __cdecl GrQueueNextGpu(void* user, int* y0, int* y1)
{
    GrQueueGpu* g = static_cast<GrQueueGpu*>(user);
    if (!g->q->Take(g->q->bandRows, y0, y1)) return 0;
    InterlockedIncrement(&g->bands);
    return 1;
}

static int __cdecl GrQueueNextCpu(void* user, int* y0, int* y1)
{
    GrQueue* q = static_cast<GrQueue*>(user);
    if (!q->Take(1, y0, y1)) return 0;
    InterlockedIncrement(&q->rowsCpu);
    return 1;
}

static int __cdecl GrQueueGpuProgress(void* user, const float*, const unsigned char* rowDone, int rowsDone)
{
    GrQueueGpu* g = static_cast<GrQueueGpu*>(user);
    EnterCriticalSection(&g->q->lock);
    memcpy(&g->ver[0], rowDone, g->q->height);
    g->rows = rowsDone;
    LeaveCriticalSection(&g->q->lock);
    return g->q->abort ? 0 : 1;
}

class GrQueueCpuMonitor : public CpuRenderMonitor
{
public:
    GrQueue* q;
    bool Update(const float*, const unsigned char* rowDone, int rowsDone)
    {
        EnterCriticalSection(&q->lock);
        memcpy(&q->cpuVer[0], rowDone, q->height);
        q->cpuRows = rowsDone;
        LeaveCriticalSection(&q->lock);
        return q->abort == 0;
    }
};

static unsigned __stdcall GrQueueGpuThread(void* arg)
{
    GrQueueGpu* g = static_cast<GrQueueGpu*>(arg);
    GrQueue* q = g->q;
    GrcOptions o = q->opt;
    o.nextBand = GrQueueNextGpu;
    o.bandUser = g;
    g->result = gGpu.RenderOn(g->backend, g->localMask, *q->scene, q->width, q->height, q->aa, q->noise, o, q->rgba,
                              GrQueueGpuProgress, g, g->error, g->stats);
    return 0;
}

static unsigned __stdcall GrQueueCpuThread(void* arg)
{
    GrQueue* q = static_cast<GrQueue*>(arg);
    GrQueueCpuMonitor m;
    m.q = q;
    q->cpuResult = CpuRender(*q->scene, q->width, q->height, q->aa, q->rgba, &m, q->aov, GrQueueNextCpu, q, q->cpuThreads);
    return 0;
}

// True if any material has blurry reflection or refraction (PBR).
static bool SceneHasGlossy(const RtSceneData& d)
{
    for (size_t i = 0; i < d.materials.size(); i++)
    {
        const RtMaterial& m = d.materials[i];
        if (m.model == RT_MODEL_PBR && (m.roughness > 0.05f || rtSlotOn(m.roughMap)
                                        || ((m.flags & RT_MF_TRANSCOL) && m.transmission > 0.0f && m.transRough > 0.05f)))
            return true;
    }
    for (size_t i = 0; i < d.matExtra.size(); i++)
        if (d.matExtra[i].flakes > 0.0f || (d.matExtra[i].flags & RT_X_AO) || rtSlotOn(d.matExtra[i].reflGlossMap) || rtSlotOn(d.matExtra[i].refrGlossMap)) return true;
    return false;
}

// Max's G-buffer channels on the output image (Object ID, Material ID, Z,
// coverage), for render effects that pick by them - e.g. Lens Effects Glow
// on an Object ID. Made when an active effect asks for them (or Max made
// them already), filled from the element pass (the centre sample of each
// pixel, as Scanline's).
static void WriteGBuffer(Bitmap* bm, const RtScene& scene, const RtSceneData& data,
                         int width, int height, int aa, int outX, int outY, TimeValue t)
{
    const ULONG ours = BMM_CHAN_Z | BMM_CHAN_MTL_ID | BMM_CHAN_NODE_ID | BMM_CHAN_COVERAGE | BMM_CHAN_COLOR;
    Interface* ip = GetCOREInterface();
    ULONG need = bm->ChannelsPresent() & ours;
    for (int i = 0; i < ip->NumEffects(); i++)
    {
        Effect* e = ip->GetEffect(i);
        if (e && e->Active(t)) need |= e->GBufferChannelsRequired(t) & ours;
    }
    if (!need) return;
    if ((bm->ChannelsPresent() & need) != need) bm->CreateChannels(need);
    ULONG type = 0;
    float* zb = (need & BMM_CHAN_Z) ? (float*)bm->GetChannel(BMM_CHAN_Z, type) : NULL;
    UBYTE* mb = (need & BMM_CHAN_MTL_ID) ? (UBYTE*)bm->GetChannel(BMM_CHAN_MTL_ID, type) : NULL;
    WORD* nb = (need & BMM_CHAN_NODE_ID) ? (WORD*)bm->GetChannel(BMM_CHAN_NODE_ID, type) : NULL;
    UBYTE* cb = (need & BMM_CHAN_COVERAGE) ? (UBYTE*)bm->GetChannel(BMM_CHAN_COVERAGE, type) : NULL;
    // The colour channel (Blur by ID selects by it as well): the finished picture.
    Color24* kb = (need & BMM_CHAN_COLOR) ? (Color24*)bm->GetChannel(BMM_CHAN_COLOR, type) : NULL;
    if (kb)
    {
        const int w = bm->Width();
        std::vector<BMM_Color_64> line(w);
        for (int y = 0; y < bm->Height(); y++)
        {
            if (!bm->GetPixels(0, y, w, &line[0])) continue;
            for (int x = 0; x < w; x++)
            {
                Color24& c = kb[(size_t)y * w + x];
                c.r = (BYTE)(line[x].r >> 8); c.g = (BYTE)(line[x].g >> 8); c.b = (BYTE)(line[x].b >> 8);
            }
        }
    }
    if (!zb && !mb && !nb && !cb)
    {
        GrLog(_T("G-buffer: Max gave no channels to fill (effects by Object ID / Material ID will not work)"));
        return;
    }
    DWORD t0 = GetTickCount();
    // The pass also traces aa x aa rays a pixel for coverage: only when asked
    // for (on 2 CPU cores a 4096 x 4096 frame would otherwise take minutes).
    ElementPass ep;
    ComputeElementPass(scene, width, height, cb ? aa : 1, ep);
    const int bw = bm->Width(), bh = bm->Height();
    for (int y = 0; y < height; y++)
    {
        int Y = outY + y;
        if (Y < 0 || Y >= bh) continue;
        for (int x = 0; x < width; x++)
        {
            int X = outX + x;
            if (X < 0 || X >= bw) continue;
            size_t p = (size_t)y * width + x, q = (size_t)Y * bw + X;
            int tag = ep.tag[p], mtl = ep.mtl[p];
            if (zb) zb[q] = ep.z[p] >= 0.0f ? -ep.z[p] : -1.0e30f;         // camera space: -Z in front
            if (nb) nb[q] = (WORD)(tag >= 0 && tag < (int)data.tagGbuf.size() ? data.tagGbuf[tag] : 0);
            if (mb) mb[q] = (UBYTE)(mtl >= 0 && mtl < (int)data.matGbuf.size() ? data.matGbuf[mtl] : 0);
            if (cb) cb[q] = (UBYTE)(ep.cover[p] * 255.0f + 0.5f);
        }
    }
    GrLog(_T("G-buffer for render effects:%s%s%s%s%s filled in %.2fs"), nb ? _T(" Object ID") : _T(""),
          mb ? _T(" Material ID") : _T(""), zb ? _T(" Z") : _T(""), cb ? _T(" coverage") : _T(""),
          kb ? _T(" colour") : _T(""),
          (GetTickCount() - t0) / 1000.0f);
}

// Fills Max's render element images from the render.
static void WriteElements(const std::vector<ElemOut>& elems, const RtScene& scene, const RtSceneData& data,
                          const std::vector<float>& aov, const std::vector<float>& rgba,
                          int width, int height, int aa, int outX, int outY, TimeValue t)
{
    DWORD t0 = GetTickCount();
    bool needPass = false;
    for (size_t e = 0; e < elems.size(); e++)
    {
        int k = elems[e].kind;
        needPass = needPass || k == EK_Z || k == EK_OBJECTID || k == EK_MATERIALID ||
                   (k == EK_DIFFUSE && !PbInt(elems[e].el, _T("lightingOn"), t, 1));
    }
    ElementPass ep;
    if (needPass)
        ComputeElementPass(scene, width, height, aa, ep);

    std::vector<BMM_Color_fl> row(width);
    for (size_t e = 0; e < elems.size(); e++)
    {
        const ElemOut& eo = elems[e];
        int kind = eo.kind;
        int a = ElementAov(kind);
        bool unlit = kind == EK_DIFFUSE && !PbInt(eo.el, _T("lightingOn"), t, 1);
        if (unlit) a = -1;
        if (a >= 0 && aov.empty()) continue;
        float zMin = 0.0f, zMax = 1.0f;
        if (kind == EK_Z)
        {
            zMin = PbFloat(eo.el, _T("zMin"), t, 100.0f);
            zMax = PbFloat(eo.el, _T("zMax"), t, 300.0f);
            if (zMax <= zMin) zMax = zMin + 1.0f;
        }
        float velMax = 1.0f;
        if (kind == EK_VELOCITY)
        {
            float most = 0.0f;
            for (size_t p = 0; p < (size_t)width * height; p++)
            {
                const float* v = &aov[(p * scene.numAov + a) * 3];
                most = rtMaxf(most, v[1] * v[1] + v[2] * v[2]);
            }
            most = sqrtf(most);
            velMax = PbFloat(eo.el, _T("velocityMax"), t, 1.0f);
            // "Update": the element's Max Velocity becomes the fastest pixel's.
            if (PbInt(eo.el, _T("velocityOn"), t, 0) && most > 0.0f)
            {
                velMax = most;
                IParamBlock2* pb = eo.el->GetParamBlock(0);
                for (int k = 0; pb && k < pb->NumParams(); k++)
                {
                    ParamID id = pb->IndextoID(k);
                    if (_tcsicmp(pb->GetParamDef(id).int_name, _T("velocityMax")) == 0) pb->SetValue(id, 0, most);
                }
            }
            if (velMax <= 0.0f) velMax = 1.0f;
            GrLog(_T("Velocity element: fastest %.1f pixels per frame, white at %.1f"), most, velMax);
        }
        int objMode = kind == EK_OBJECTID ? PbInt(eo.el, _T("colorMode"), t, 1) : 1;
        // mr Photographic: light elements stay in the scene's physical units
        // (x physical scale / pi), as mental ray's do (measured: within 1%,
        // tests\probes\mrexpo_elements2.ms); only the main image is exposed.
        for (int y = 0; y < height; y++)
        {
            for (int x = 0; x < width; x++)
            {
                size_t p = (size_t)y * width + x;
                float alpha = rgba[p * 4 + 3];
                BMM_Color_fl c(0.0f, 0.0f, 0.0f, alpha);
                if (a >= 0)
                {
                    const float* v = &aov[(p * scene.numAov + a) * 3];
                    if (kind == EK_SHADOW) c.r = c.g = c.b = v[0];           // white = in shadow, as Max's element
                    else if (kind == EK_VELOCITY)
                    {
                        // As Max's: 0.5 = still, 0 and 1 = the maximum velocity; up is positive.
                        c.r = rtClamp01(0.5f + 0.5f * v[1] / velMax);
                        c.g = rtClamp01(0.5f - 0.5f * v[2] / velMax);
                        c.b = 0.5f;
                    }
                    else { c.r = v[0]; c.g = v[1]; c.b = v[2]; }
                    if (kind == EK_BACKGROUND) c.a = 1.0f;
                }
                else if (unlit)
                {
                    c.r = ep.albedo[p * 3]; c.g = ep.albedo[p * 3 + 1]; c.b = ep.albedo[p * 3 + 2];
                    c.a = ep.cover[p];
                }
                else if (kind == EK_ALPHA)
                {
                    c.r = c.g = c.b = alpha; c.a = 1.0f;
                }
                else if (kind == EK_Z)
                {
                    float z = ep.z[p], v = 0.0f;
                    if (z >= 0.0f) v = z <= zMin ? 1.0f : (z >= zMax ? 0.0f : 1.0f - (z - zMin) / (zMax - zMin));
                    c.r = c.g = c.b = v; c.a = ep.z[p] >= 0.0f ? 1.0f : 0.0f;
                }
                else if (kind == EK_OBJECTID || kind == EK_MATERIALID)
                {
                    c.a = 1.0f;
                    int id = -1;
                    if (kind == EK_OBJECTID && ep.tag[p] >= 0 && ep.tag[p] < (int)data.tagGbuf.size())
                    {
                        if (objMode == 0)
                        {
                            DWORD w = data.tagWire[ep.tag[p]];
                            c.r = GetRValue(w) / 255.0f; c.g = GetGValue(w) / 255.0f; c.b = GetBValue(w) / 255.0f;
                        }
                        else
                            id = data.tagGbuf[ep.tag[p]];
                    }
                    if (kind == EK_MATERIALID && ep.mtl[p] >= 0 && ep.mtl[p] < (int)data.matGbuf.size())
                        id = data.matGbuf[ep.mtl[p]];
                    if (id >= 0)
                    {
                        BMM_Color_24 g;
                        GBuffer::ColorById(id, g);
                        c.r = g.r / 255.0f; c.g = g.g / 255.0f; c.b = g.b / 255.0f;
                    }
                }
                row[x] = c;
            }
            eo.bm->PutPixels(outX, outY + y, width, &row[0]);
        }
        eo.bm->RefreshWindow();
    }
    GrLog(_T("Render elements: %d filled in %.2fs"), (int)elems.size(), (GetTickCount() - t0) / 1000.0f);
}

// The orthographic camera that looks as the view matrix w2c does, or NULL.
static INode* FindOrthoCamera(INode* node, const Matrix3& w2c, TimeValue t)
{
    if (!node) return NULL;
    if (!node->IsRootNode())
    {
        Object* o = node->EvalWorldState(t).obj;
        if (o && o->SuperClassID() == CAMERA_CLASS_ID && static_cast<CameraObject*>(o)->IsOrtho())
        {
            Matrix3 c = Inverse(w2c), tm = node->GetObjTMAfterWSM(t);
            float d = 0.0f, size = 1.0f + Length(tm.GetTrans());
            for (int r = 0; r < 3; r++) d += Length(Normalize(tm.GetRow(r)) - Normalize(c.GetRow(r)));
            if (d < 1e-3f && Length(tm.GetTrans() - c.GetTrans()) < 1e-4f * size) return node;
        }
    }
    for (int i = 0; i < node->NumberOfChildren(); i++)
        if (INode* f = FindOrthoCamera(node->GetChildNode(i), w2c, t)) return f;
    return NULL;
}

// Max's Render Effects (Rendering > Effects) on the finished image: like the
// atmospheres, they are the renderer's to call.
class EffectContext : public RenderGlobalContext
{
public:
    ViewParams view;
    ViewParams* GetViewParams() { return &view; }
};
class EffectProgress : public CheckAbortCallback
{
public:
    RendProgressCallback* prog;
    EffectProgress(RendProgressCallback* p) : prog(p) {}
    BOOL Check() { return FALSE; }
    BOOL Progress(int done, int total) { return prog && prog->Progress(done, total) != RENDPROG_CONTINUE; }
    void SetTitle(const MCHAR* title) { if (prog) prog->SetTitle(title); }
};
static bool ApplyEffectSafe(Effect* e, TimeValue t, Bitmap* bm, RenderGlobalContext* gc, CheckAbortCallback* cb)
{
    __try { e->Apply(t, bm, gc, cb); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
static void RunRenderEffects(Renderer* rend, const RendParams& rp, const ViewParams& vp, const RtCamera& cam,
                             Bitmap* bm, TimeValue t, RendProgressCallback* prog)
{
    if (!rp.effect || rp.inMtlEdit || !rp.effect->Active(t)) return;
    DWORD t0 = GetTickCount();
    EffectContext gc;
    gc.view = vp;
    gc.renderer = rend;
    gc.projType = cam.ortho ? PROJ_PARALLEL : PROJ_PERSPECTIVE;
    gc.devWidth = bm->Width(); gc.devHeight = bm->Height();
    gc.xscale = cam.xscale; gc.yscale = cam.yscale;
    gc.xc = cam.cx; gc.yc = cam.cy;
    gc.antialias = TRUE;
    gc.worldToCam = vp.affineTM; gc.camToWorld = Inverse(vp.affineTM);
    gc.nearRange = vp.nearRange; gc.farRange = vp.farRange;
    gc.devAspect = bm->Aspect();
    gc.frameDur = (float)rp.frameDur;
    gc.envMap = rp.envMap;
    gc.globalLightLevel = Color(1.0f, 1.0f, 1.0f);
    gc.atmos = rp.atmos;
    gc.pToneOp = rp.pToneOp;
    gc.time = t;
    gc.wireMode = FALSE; gc.wire_thick = 1.0f; gc.force2Side = FALSE; gc.inMtlEdit = FALSE;
    gc.fieldRender = FALSE; gc.first_field = TRUE; gc.field_order = 0;
    gc.objMotBlur = FALSE; gc.nBlurFrames = 0;
    EffectProgress cb(prog);
    bool ok = ApplyEffectSafe(rp.effect, t, bm, &gc, &cb);
    GrLog(ok ? _T("Render effects: applied in %.2fs") : _T("Render effects: one of them FAILED - ignored (%.2fs)"),
          (GetTickCount() - t0) / 1000.0f);
}

// Image effects and exposure control on the finished picture.
void GPURenderer::FinishImage(std::vector<float>& rgba, int width, int height, TimeValue t, ToneOperator* tone, BitmapMonitor& mon)
{
    // Image effects (bloom, glare, lens, grain, filmic curve) on the finished
    // linear image, before Max's exposure control (filmic only without one).
    if (bloom > 0.0f || glare > 0.0f || chromatic != 0.0f || distortion != 0.0f || grain > 0.0f || (filmic && !tone))
    {
        DWORD tp = GetTickCount();
        PostFxSettings pfx;
        pfx.bloom = bloom; pfx.bloomSize = bloomSize; pfx.glare = glare; pfx.glareSpikes = glareSpikes;
        pfx.glareAngle = glareAngle; pfx.chromatic = chromatic; pfx.distortion = distortion;
        pfx.grain = grain; pfx.filmic = (filmic && !tone) ? 1 : 0; pfx.seed = (unsigned int)t * 2654435761U + 17u;
        pfx.x0 = mon.cam.winX0; pfx.y0 = mon.cam.winY0; pfx.inv = mon.cam.winInv > 0.0f ? mon.cam.winInv : 1.0f;
        pfx.fullW = mon.cam.fullW; pfx.fullH = mon.cam.fullH;
        PostEffects(&rgba[0], width, height, pfx);
        std::vector<unsigned char> all(height, 1);
        mon.Reset();
        mon.Update(&rgba[0], &all[0], height);
        GrLog(_T("Image effects: bloom %.3f, glare %.3f (%d spikes), lens %.3f / %.3f, grain %.2f, filmic %s - %.2fs"),
              bloom, glare, glareSpikes, chromatic, distortion, grain,
              filmic ? (tone ? _T("off (exposure control in use)") : _T("on")) : _T("off"), (GetTickCount() - tp) / 1000.0f);
    }

    // Exposure controls that measure the image do it now, on the finished
    // render; then the frame buffer is filled again with the final mapping.
    if (tone)
    {
        GrToneContext ctx(tone, &rgba[0], width, height, viewParams);
        if (!tone->BuildMaps(t, ctx))
            GrLog(_T("Exposure control: could not measure the image - using its current settings"));
        else if (ctx.samples > 0)
            GrLog(_T("Exposure control: measured %d pixels"), ctx.samples);
        std::vector<unsigned char> all(height, 1);
        mon.Reset();
        mon.Update(&rgba[0], &all[0], height);
    }
}

//---------------------------------------------------------------------
// Light mixer
//---------------------------------------------------------------------
GrMixer gMixer;
extern __declspec(dllimport) BOOL ExecuteMAXScriptScript(MCHAR* s, BOOL quietErrors, FPValue* fpv);   // maxscrpt.lib

void GrMixer::Mix(std::vector<float>& out) const
{
    out = rgba;
    const size_t np = (size_t)w * h;
    const int n = (int)names.size();
    const float rest = mult[RT_MAX_GROUPS];
    for (size_t p = 0; p < np; p++)
        for (int c = 0; c < 3; c++)
        {
            float v = rgba[p * 4 + c] * rest;
            for (int g = 0; g < n; g++) v += (mult[g] - rest) * lights[(p * n + g) * 3 + c];
            out[p * 4 + c] = rgba[p * 4 + c] >= 0.0f && v < 0.0f ? 0.0f : v;
        }
}

bool GrRemix()
{
    Renderer* r = GetCOREInterface()->GetCurrentRenderer();
    if (gMixer.w <= 0 || !r || r->ClassID() != GPURENDER_CLASS_ID) return false;
    gMixer.apply = true;
    FPValue v;
    TSTR s;
    s.printf(_T("(render outputWidth:%d outputHeight:%d vfb:on quiet:true; 1)"), gMixer.w, gMixer.h);
    BOOL ok = ExecuteMAXScriptScript(s, TRUE, &v);
    gMixer.apply = false;
    return ok != FALSE;
}

int GrMixToLights()
{
    int n = 0;
    const TimeValue t = GetCOREInterface()->GetTime();
    std::set<Object*> done;
    if (gMixer.w <= 0) return 0;
    theHold.Begin();
    for (size_t g = 0; g < gMixer.nodes.size(); g++)
    {
        if (gMixer.mult[g] == 1.0f || !gMixer.nodes[g]) continue;
        // (The light may have been deleted since: look for it by name.)
        INode* node = GetCOREInterface()->GetINodeByName(TSTR(gMixer.names[g].c_str()).data());
        if (node != gMixer.nodes[g]) continue;
        Object* obj = node->EvalWorldState(t).obj;
        Object* base = node->GetObjectRef() ? node->GetObjectRef()->FindBaseObject() : obj;
        if (!base || base->SuperClassID() != LIGHT_CLASS_ID || !done.insert(base).second) continue;
        LightObject* lo = static_cast<LightObject*>(base);
        float a = lo->GetIntensity(t);
        lo->SetIntensity(t, a * gMixer.mult[g]);
        if (fabsf(lo->GetIntensity(t) - a * gMixer.mult[g]) > 1e-3f * (1.0f + fabsf(a))) continue;
        gMixer.mult[g] = 1.0f;
        n++;
    }
    theHold.Accept(_T("Light mixer"));
    if (n > 0) { gMixer.w = gMixer.h = 0; GetCOREInterface()->RedrawViews(t); }      // the kept images no longer fit
    return n;
}

int GPURenderer::Render(TimeValue t, Bitmap* tobm, FrameRendParams& frp, HWND hwnd,
                        RendProgressCallback* prog, ViewParams* vp)
{
    if (!tobm)
        return 0;
    const int bmW = tobm->Width();
    const int bmH = tobm->Height();
    if (bmW <= 0 || bmH <= 0)
        return 0;
    lastError = _T("");
    lastMemInfo = _T("");

    // The light mixer, "Mix again": no tracing, only the kept images summed anew.
    if (gMixer.apply)
    {
        gMixer.apply = false;
        if (gMixer.w == bmW && gMixer.h == bmH)
        {
            DWORD tm = GetTickCount();
            GrLogOpen();
            std::vector<float> img;
            gMixer.Mix(img);
            BitmapMonitor mon(tobm, prog, bmW, bmH);
            MrPhoto photo;
            ToneOperator* tone = mon.SetTone(RP.pToneOp, t, photo);
            ViewParams v;
            MakeCamera(ViewFromCameraNode(viewNode, t, bmW, v) ? v : viewParams, bmW, bmH, tobm->Aspect(), mon.cam);
            std::vector<unsigned char> all(bmH, 1);
            mon.Update(&img[0], &all[0], bmH);
            FinishImage(img, bmW, bmH, t, tone, mon);
            GrLog(_T("Light mixer: mixed again in %.2fs%s"), (GetTickCount() - tm) / 1000.0f,
                  RP.effect && RP.effect->Active(t) ? _T(" (without Render Effects: they need a full render)") : _T(""));
            GrLogClose();
            tobm->RefreshWindow();
            return 1;
        }
        GrLog(_T("Light mixer: the size changed since the last render - rendering again"));
    }

    // The full frame, and the part of it this render covers:
    //   region - a rectangle of the full frame, into the same place in the bitmap
    //   crop   - the rectangle only (the bitmap is the rectangle's size)
    //   blowup - the rectangle, enlarged to fill the bitmap
    int fullW = RP.width > 0 ? RP.width : bmW, fullH = RP.height > 0 ? RP.height : bmH;
    int rt = RP.rendType;
    bool isRegion = rt == RENDTYPE_REGION || rt == RENDTYPE_REGION_SEL;
    bool isCrop   = rt == RENDTYPE_REGIONCROP || rt == RENDTYPE_CROP_SEL;
    bool isBlowup = rt == RENDTYPE_BLOWUP || rt == RENDTYPE_BLOWUP_SEL;
    int rx0 = frp.regxmin < 0 ? 0 : frp.regxmin, ry0 = frp.regymin < 0 ? 0 : frp.regymin;
    int rx1 = frp.regxmax + 1 > fullW ? fullW : frp.regxmax + 1;
    int ry1 = frp.regymax + 1 > fullH ? fullH : frp.regymax + 1;
    bool rectOk = rx1 > rx0 && ry1 > ry0;
    if (isCrop && bmW == fullW && bmH == fullH) { isCrop = false; isRegion = true; }
    if (!rectOk || (!isRegion && !isCrop && !isBlowup))
    {
        isRegion = isCrop = isBlowup = false;
        fullW = bmW; fullH = bmH;
    }
    float winX0 = 0.0f, winY0 = 0.0f, scaleX = 1.0f, scaleY = 1.0f;
    int width = bmW, height = bmH, outX = 0, outY = 0;
    if (isRegion)
    {
        winX0 = (float)rx0; winY0 = (float)ry0;
        width = rx1 - rx0; height = ry1 - ry0;
        outX = rx0; outY = ry0;
    }
    else if (isCrop)
    {
        winX0 = (float)rx0; winY0 = (float)ry0;
        width = bmW; height = bmH;
    }
    else if (isBlowup)
    {
        winX0 = (float)rx0; winY0 = (float)ry0;
        scaleX = (float)bmW / (float)(rx1 - rx0);
        scaleY = (float)bmH / (float)(ry1 - ry0);
    }

    // Which view: explicit per-frame view, else the camera node, else
    // the viewport parameters given to Open().
    ViewParams view;
    if (vp)
    {
        // For an orthographic camera Max leaves the zoom at 1: take the camera's.
        view = *vp;
        ViewParams c;
        if (view.projType == PROJ_PARALLEL && ViewFromCameraNode(viewNode, t, fullW, c) && c.projType == PROJ_PARALLEL)
            view.zoom = c.zoom;
    }
    else if (!ViewFromCameraNode(viewNode, t, fullW, view))
        view = viewParams;

    GrLogOpen();
    // An orthographic camera arrives as a plain parallel view, without its size:
    // look for it.
    if (!viewNode && view.projType == PROJ_PARALLEL)
        if (INode* cam = FindOrthoCamera(sceneNode, view.affineTM, t))
        {
            viewNode = cam;
            ViewParams c;
            if (ViewFromCameraNode(cam, t, fullW, c)) { view.zoom = c.zoom; view.nearRange = c.nearRange; view.farRange = c.farRange; }
            GrLog(_T("Orthographic camera \"%s\""), cam->GetName());
        }
    if (isRegion || isCrop || isBlowup)
        GrLog(_T("%s: pixels %d,%d - %d,%d of %d x %d, output %d x %d"),
              isRegion ? _T("Region") : (isCrop ? _T("Crop") : _T("Blowup")),
              rx0, ry0, rx1, ry1, fullW, fullH, width, height);

    // Renderers must broadcast this before evaluating the scene (Max SDK):
    // Hair and Fur builds its geometry-mode hairs into the mesh then.
    if (!RP.inMtlEdit)
        BroadcastNotification(NOTIFY_RENDER_PREEVAL, (void*)&t);

    // --- Export (main thread: the Max SDK is not thread-safe) ---
    if (prog)
        prog->SetTitle(_T("GPU Render: exporting scene"));
    DWORD t0 = GetTickCount();

    RtSceneData localData;
    RtSceneData& data = keepExport ? kept : localData;
    ExportInput in;
    in.root         = sceneNode;
    in.t            = t;
    in.rp           = &RP;
    in.frp          = &frp;
    in.view         = &view;
    in.width        = fullW;
    in.height       = fullH;
    in.pixelAspect  = tobm->Aspect();
    in.defLights    = defLights.empty() ? NULL : &defLights[0];
    in.numDefLights = (int)defLights.size();
    in.gi           = giEnabled != FALSE;
    in.fireLight    = fireLight;
    in.lightMixer   = lightMixer && !RP.inMtlEdit && !keepExport;
    // The Velocity element needs the motion even with motion blur off.
    bool wantVel = false, wantShadow = false;
    if (IRenderElementMgr* mgr = RP.GetRenderElementMgr())
        for (int i = 0; mgr->GetElementsActive() && i < mgr->NumRenderElements(); i++)
        {
            IRenderElement* el = mgr->GetRenderElement(i);
            const int k = el && el->IsEnabled() ? ElementKind(el) : -1;
            wantVel = wantVel || k == EK_VELOCITY;
            wantShadow = wantShadow || k == EK_SHADOW;
        }
    in.shutter      = motionBlur ? (shutter < 0.01f ? 0.01f : (shutter > 2.0f ? 2.0f : shutter)) : (wantVel ? 1.0f : 0.0f);
    in.clay         = clayRender != FALSE;
    // Animation: from the second frame since Open, keep each object's
    // triangles and BVH and reuse them while its shape is unchanged (Max's
    // validity interval), as ActiveShade does. Every object becomes an
    // instance for this (tracing is a few percent slower, exporting much
    // faster). Close frees the cache.
    const bool animFrame = !keepExport && framesSinceOpen > 0;
    if (animFrame && !animCache)
    {
        GeomCacheClear();               // nothing from another render
        animCache = true;
    }
    in.instanceAll  = keepExport || animFrame;   // ActiveShade / animation
    // mr Photographic Exposure Control: read before exporting (it scales
    // the mr Sun and mr Sky, gMrPhysBoost).
    gMrPhysBoost = 1.0f;
    gRtBvhCache = keepExport || animFrame;   // reuse unchanged objects' BVHs
    gGeomCacheOn = keepExport || animFrame;  // ... and their triangles
    MrPhoto mrPhoto;
    if (RP.pToneOp && !RP.pToneOp->TestAFlag(A_TONEOP_DISABLED)) mrPhoto.Read(RP.pToneOp, t);
    if (keepExport && reuseExport && keptValid)
        GrLog(_T("ActiveShade: scene unchanged since the quick pass - not exported again"));
    else
    {
        if (keepExport) kept = RtSceneData();
        ExportScene(in, data, lastStats);
        keptValid = keepExport;
    }

    // Motion blur: moving objects were exported as moving instances; a
    // moving render camera blurs everything.
    if (in.shutter > 0.0f)
    {
        data.motionBlur = motionBlur && lastStats.moving > 0 ? 1 : 0;
        data.velScale = 1.0f / in.shutter;
        TimeValue half = (TimeValue)(in.shutter * 0.5f * GetTicksPerFrame() + 0.5f);
        ViewParams v0, v1;
        if (!vp && viewNode && half > 0 && ViewFromCameraNode(viewNode, t - half, fullW, v0)
            && ViewFromCameraNode(viewNode, t + half, fullW, v1))
        {
            RtCamera c0, c1;
            memset(&c0, 0, sizeof(c0)); memset(&c1, 0, sizeof(c1));
            MakeCamera(v0, fullW, fullH, tobm->Aspect(), c0);
            MakeCamera(v1, fullW, fullH, tobm->Aspect(), c1);
            float d = rtLength(c0.trans - c1.trans) + rtLength(c0.row0 - c1.row0)
                    + rtLength(c0.row1 - c1.row1) + rtLength(c0.row2 - c1.row2);
            if (d > 1e-5f * (1.0f + rtLength(c0.trans)))
            {
                RtCamera& c = data.cam;
                c.row0 = c0.row0; c.row1 = c0.row1; c.row2 = c0.row2; c.trans = c0.trans;
                c.row0b = c1.row0; c.row1b = c1.row1; c.row2b = c1.row2; c.transb = c1.trans;
                c.moving = 1;
                data.motionBlur = motionBlur ? 1 : 0;
                GrLog(_T("Motion blur: the camera moves %.1f units during the shutter"), rtLength(c0.trans - c1.trans));
            }
        }
    }

    // 360 degree picture: all around the camera (or the view's own position).
    if (panorama > 0)
    {
        RtCamera& c = data.cam;
        c.pano = panorama > 1 ? 2 : 1;
        c.eyeDist = eyeDistance > 0.0f ? eyeDistance : 65.0f / (float)GetMasterScale(UNITS_MILLIMETERS);
        c.ortho = 0;
        c.pixelSpread = 6.28318530718f / c.fullW;
        float ratio = c.fullW / rtMaxf(c.fullH, 1.0f), want = panorama > 1 ? 1.0f : 2.0f;
        GrLog(_T("360 degree picture%s%s"), panorama > 1 ? _T(", one per eye") : _T(""),
              fabsf(ratio - want) > 0.01f ? (panorama > 1 ? _T(" - NOTE: players expect a square size, e.g. 4096 x 4096") : _T(" - NOTE: viewers expect twice as wide as high, e.g. 4096 x 2048")) : _T(""));
    }

    // Render only the window: shift and scale the camera.
    if (isRegion || isCrop || isBlowup)
    {
        RtCamera& c = data.cam;
        c.cx = (c.cx - winX0) * scaleX;
        c.cy = (c.cy - winY0) * scaleY;
        c.xscale *= scaleX;
        c.yscale *= scaleY;
        c.pixelSpread /= scaleX;
        c.winX0 = winX0; c.winY0 = winY0;
        c.winInv = 1.0f / scaleX;
    }

    // Exposure (manual stops) and depth of field from the render camera.
    {
        float stops = powf(2.0f, exposureEV);
        data.exposure = rtV(stops, stops, stops);
        if (exposureEV != 0.0f)
            GrLog(_T("Exposure: %+.1f stops"), exposureEV);

        INode* camNode = viewNode;
        Object* camObj = camNode ? camNode->EvalWorldState(t).obj : NULL;
        CameraObject* co = (camObj && camObj->SuperClassID() == CAMERA_CLASS_ID)
                           ? static_cast<CameraObject*>(camObj) : NULL;
        if (co && co->GetManualClip())
        {
            data.cam.clipNear = rtMaxf(co->GetClipDist(t, CAM_HITHER_CLIP), 0.0f);
            data.cam.clipFar = rtMaxf(co->GetClipDist(t, CAM_YON_CLIP), data.cam.clipNear + 1e-3f);
            GrLog(_T("Camera: clipping planes at %.1f and %.1f units"), data.cam.clipNear, data.cam.clipFar);
        }
        TSTR camCls;
        if (camObj) camObj->GetClassName(camCls);
        if (camObj && _tcsnicmp(camCls.data(), _T("VRay"), 4) == 0)
            GrLog(_T("Camera %s: V-Ray camera settings (exposure, depth of field) not supported - ignored"),
                  camCls.data());

        // Depth of field: the camera's Depth of Field multi-pass effect
        // (its sample radius is the lens radius), else this panel's f-stop
        // with the lens of a 36 mm film at the camera's field of view.
        Interval iv = FOREVER;
        IMultiPassCameraEffect* fx = (co && co->GetMultiPassEffectEnabled(t, iv)) ? co->GetIMultiPassCameraEffect() : NULL;
        float radius = fx ? PbFloat(fx, _T("sampleRadius"), t, 0.0f) : 0.0f;
        // Per-camera f-stop: the camera's "Depth of Field (mental ray)"
        // multi-pass effect, focused at the camera's target distance.
        float camFStop = fx ? PbFloat(fx, _T("fStop"), t, 0.0f) : 0.0f;
        if (co && camFStop > 0.0f && !data.cam.ortho)
        {
            float N = camFStop < 0.5f ? 0.5f : camFStop;
            float fov = co->GetFOV(t);
            float focal = 18.0f / tanf(0.5f * (fov > 0.01f ? fov : 0.01f));      // mm, 36 mm film
            float mmPerUnit = (float)GetMasterScale(UNITS_MILLIMETERS);
            if (mmPerUnit <= 0.0f) mmPerUnit = 1.0f;
            float focus = FocusDistance(co, camNode, t);
            data.cam.lensRadius = 0.5f * focal / N / mmPerUnit;
            data.cam.focusDist = focus > 0.0f ? focus : 1.0f;
            GrLog(_T("Depth of field (camera's mental ray effect): %.0f mm lens at f/%.1f, focus at %.1f units, lens radius %.3f units"),
                  focal, N, data.cam.focusDist, data.cam.lensRadius);
        }
        else if (co && radius > 0.0f)
        {
            float focus = PbInt(fx, _T("useTargetDistance"), t, 1) ? FocusDistance(co, camNode, t)
                                                                  : PbFloat(fx, _T("focalDepth"), t, 100.0f);
            data.cam.lensRadius = radius;
            data.cam.focusDist = focus > 0.0f ? focus : 1.0f;
            GrLog(_T("Depth of field (camera multi-pass effect): radius %.2f, focus at %.1f units"),
                  radius, data.cam.focusDist);
        }
        else if (co && dofEnabled && !data.cam.ortho)
        {
            float N = fStop < 0.5f ? 0.5f : fStop;
            float fov = co->GetFOV(t);
            float focal = 18.0f / tanf(0.5f * (fov > 0.01f ? fov : 0.01f));      // mm, 36 mm film
            float mmPerUnit = (float)GetMasterScale(UNITS_MILLIMETERS);
            if (mmPerUnit <= 0.0f) mmPerUnit = 1.0f;
            float focus = FocusDistance(co, camNode, t);
            data.cam.lensRadius = 0.5f * focal / N / mmPerUnit;
            data.cam.focusDist = focus > 0.0f ? focus : 1.0f;
            GrLog(_T("Depth of field: %.0f mm lens at f/%.1f, focus at the target (%.1f units), lens radius %.3f units"),
                  focal, N, data.cam.focusDist, data.cam.lensRadius);
        }
        else if (dofEnabled)
            GrLog(_T("Depth of field: needs a camera view (with a target distance) - ignored"));
        if (data.cam.lensRadius > 0.0f && bladeCount >= 3)
        {
            data.cam.blades = bladeCount > 16 ? 16 : bladeCount;
            GrLog(_T("Depth of field: %d aperture blades"), data.cam.blades);
        }
    }

    // Texture memory: the user's size limit, then whatever it takes for
    // the scene to fit on the smallest GPU.
    {
        size_t texBudget = 0;
        size_t gpuMem = (!forceCPU && gGpu.Available()) ? gGpu.MinMemory(GrDevMask()) : 0;
        if (gpuMem > 0)
        {
            const double MB = 1024.0 * 1024.0;
            double other = (double)(data.GpuBytes() - data.texels.size() * sizeof(unsigned int));
            // Keep room for the CUDA context and at least some frame buffer.
            double usable = (double)gpuMem * 0.85 - 400.0 * MB - other;
            texBudget = usable > 4.0 * MB ? (size_t)(usable / sizeof(unsigned int)) : (size_t)(1024 * 1024);
        }
        size_t before = data.texels.size();
        // Compression first (4-8x smaller, little visible loss): when asked
        // for, or when the textures would otherwise be shrunk to fit.
        // Normal and bump maps stay as they are (blocks would show).
        if (!data.textures.empty() && (texCompress || (texBudget > 0 && data.texels.size() > texBudget)))
        {
            std::vector<unsigned char> keep(data.textures.size(), 0);
            for (size_t i = 0; i < data.materials.size(); i++)
            {
                const RtMaterial& m = data.materials[i];
                if (m.normalMap.tex >= 0 && m.normalMap.tex < (int)keep.size()) keep[m.normalMap.tex] = 1;
                if (m.bumpMap.tex >= 0 && m.bumpMap.tex < (int)keep.size()) keep[m.bumpMap.tex] = 1;
            }
            DWORD tc = GetTickCount();
            int nc = data.CompressTextures(keep);
            GrLog(_T("Textures: %d of %d compressed%s in %.2fs: %.0f MB -> %.0f MB (normal and bump maps kept)"),
                  nc, (int)data.textures.size(), texCompress ? _T("") : _T(" to fit the GPU"),
                  (GetTickCount() - tc) / 1000.0f, before * 4.0 / (1024.0 * 1024.0), data.texels.size() * 4.0 / (1024.0 * 1024.0));
            before = data.texels.size();
        }
        std::vector<std::string> tlog;
        int shrunk = data.LimitTextures(texLimit, texBudget, &tlog);
        if (shrunk > 0)
        {
            GrLog(_T("Textures: %d shrunk to fit (limit %d px, GPU budget %.0f MB): %.0f MB -> %.0f MB"),
                  shrunk, texLimit, texBudget * 4.0 / (1024.0 * 1024.0),
                  before * 4.0 / (1024.0 * 1024.0), data.texels.size() * 4.0 / (1024.0 * 1024.0));
            for (size_t i = 0; i < tlog.size(); i++)
                GrLog(_T("  %hs"), tlog[i].c_str());
        }
    }

    // Render elements to fill in (enabled, with an output bitmap).
    std::vector<ElemOut> elems;
    bool needAov = false;
    {
        IRenderElementMgr* mgr = RP.GetRenderElementMgr();
        int n = (mgr && mgr->GetElementsActive()) ? mgr->NumRenderElements() : 0;
        for (int i = 0; i < n; i++)
        {
            IRenderElement* el = mgr->GetRenderElement(i);
            if (!el || !el->IsEnabled()) continue;
            ElemOut eo;
            eo.el = el;
            eo.kind = ElementKind(el);
            eo.name = el->ElementName();
            TSTR cls;
            el->GetClassName(cls);
            if (eo.kind < 0)
            {
                GrLog(_T("Render element \"%s\" (%s): not supported - left empty"), eo.name.data(), cls.data());
                continue;
            }
            PBBitmap* pb = NULL;
            el->GetPBBitmap(pb);
            eo.bm = pb ? pb->bm : NULL;
            if (!eo.bm)
            {
                GrLog(_T("Render element \"%s\": Max gave no image to fill - skipped"), eo.name.data());
                continue;
            }
            if (eo.bm->Width() != bmW || eo.bm->Height() != bmH)
            {
                GrLog(_T("Render element \"%s\": image size %d x %d differs from the render - skipped"),
                      eo.name.data(), eo.bm->Width(), eo.bm->Height());
                continue;
            }
            if (ElementAov(eo.kind) >= 0 && !(eo.kind == EK_DIFFUSE && !PbInt(el, _T("lightingOn"), t, 1)))
                needAov = true;
            elems.push_back(eo);
            GrLog(_T("Render element \"%s\" (%s)"), eo.name.data(), cls.data());
        }
    }

    data.extra = (wantShadow ? RT_EXTRA_SHADOW : 0) | (wantVel ? RT_EXTRA_VELOCITY : 0);
    for (size_t i = 0; i < data.matExtra.size(); i++)
        if (data.matExtra[i].flags & RT_X_INKLINES) data.extra |= RT_EXTRA_INK;
    if (in.lightMixer) needAov = true;
    else data.lightGroups = 0;

    DWORD t1 = GetTickCount();
    lastExportMs = t1 - t0;

    // Check scene: report and stop before tracing.
    if (checkOnly)
    {
        const double MB = 1024.0 * 1024.0;
        double sceneMB = data.GpuBytes() / MB;
        double frameMB = (double)width * height * 48.0 / MB;
        checkReport.printf(_T("%d objects, %d triangles, %d materials, %d maps, %d lights%s\n\n")
                           _T("GPU memory: scene %.0f MB, frame about %.0f MB (less in bucket mode)."),
                           lastStats.objects, lastStats.faces, lastStats.materials, lastStats.textures,
                           lastStats.lights, lastStats.defaultLights ? _T(" (default lights)") : _T(""),
                           sceneMB, frameMB);
        if (lastStats.instances > 0)
        {
            TSTR in;
            in.printf(_T("\nInstancing: %d objects share %d meshes (each mesh is stored once)."),
                      lastStats.instances, lastStats.meshes);
            checkReport += in;
        }
        size_t gpuMem = gGpu.Available() ? gGpu.MinMemory(GrDevMask()) : 0;
        if (gpuMem > 0)
        {
            TSTR g;
            g.printf(_T("\nSmallest GPU: %.0f MB%s"), gpuMem / MB,
                     sceneMB + 400.0 > gpuMem / MB * 0.85 ? _T(" - the scene may NOT fit; textures will be shrunk.") : _T(" - fits."));
            checkReport += g;
        }
        int nw = 0;
        const TSTR& warn = GrWarnings(nw);
        if (nw == 0)
            checkReport += _T("\n\nNo problems found: everything in the scene is supported.");
        else
        {
            TSTR head;
            head.printf(_T("\n\n%d warning%s:\n"), nw, nw == 1 ? _T("") : _T("s"));
            checkReport += head;
            checkReport += warn;
            if (nw > 30)
            {
                TSTR more;
                more.printf(_T("... and %d more (see gpurender_log.txt in the temp folder)."), nw - 30);
                checkReport += more;
            }
        }
        GrLog(_T("Scene check only: not traced."));
        GrLogClose();
        return 1;
    }

    // Top, Front, ... and User views show everything along their direction,
    // also what lies behind the view's own origin: start the rays behind it.
    if (data.cam.ortho && !viewNode && data.sceneMax.x >= data.sceneMin.x)
    {
        RtCamera& c = data.cam;
        RtVec3 lo = data.sceneMin - c.trans, hi = data.sceneMax - c.trans, n = c.row2;
        float behind = rtMaxf(lo.x * n.x, hi.x * n.x) + rtMaxf(lo.y * n.y, hi.y * n.y) + rtMaxf(lo.z * n.z, hi.z * n.z);
        if (behind > 0.0f) c.trans = c.trans + n * (behind + 1000.0f * data.eps);
    }
    // Subsurface scattering much finer than the scene (under 1/5000 of it) looks
    // like a plain diffuse surface, and its steps would be shorter than the rays' offset.
    // (Negative: a mental ray material, which scatters with Global Illumination only.)
    for (size_t i = 0; i < data.materials.size(); i++)
        if (data.materials[i].sssRadius < 0.0f) data.materials[i].sssRadius = giEnabled ? -data.materials[i].sssRadius : 0.0f;
    for (size_t i = 0; i < data.materials.size(); i++)
        if (data.materials[i].sssRadius > 0.0f && data.materials[i].sssRadius < 20.0f * data.eps)
            data.materials[i].sssRadius = 0.0f;

    // --- Trace ---
    const int aa = aaGrid < 1 ? 1 : (aaGrid > 8 ? 8 : aaGrid);
    data.maxDepth = maxDepth < 0 ? 0 : (maxDepth > 16 ? 16 : maxDepth);
    data.giEnabled = giEnabled ? 1 : 0;
    data.giBounces = giBounces < 1 ? 1 : (giBounces > 8 ? 8 : giBounces);
    // Glossy (blurry) reflections and refractions are sampled one ray at
    // a time, so they need the extra paths even with GI off.
    bool glossy = SceneHasGlossy(data);
    // Ambient occlusion element: its ray length (auto: 5% of the scene's size).
    for (size_t e = 0; e < elems.size(); e++)
        if (elems[e].kind == EK_AO)
        {
            float diag = data.eps * 1e5f;           // BuildBVH: eps = 1e-5 x scene diagonal
            data.aoDist = aoDistance > 0.0f ? aoDistance : 0.05f * diag;
            GrLog(_T("Ambient occlusion element: rays %.1f units long%s"), data.aoDist,
                  aoDistance > 0.0f ? _T("") : _T(" (5% of the scene)"));
        }
    if (data.cam.pano) { data.cam.lensRadius = 0.0f; data.cam.clipNear = data.cam.clipFar = 0.0f; }
    // Outlines: width in pixels, creases sharper than the angle.
    data.inkWidth = 0.0f;
    if (outlines && outlineWidth > 0.0f)
    {
        data.inkWidth = outlineWidth;
        data.inkCos = outlineAngle >= 179.0f ? -2.0f : cosf(outlineAngle * 3.14159265f / 180.0f);
        data.inkColor = rtV(((outlineColor >> 16) & 255) / 255.0f, ((outlineColor >> 8) & 255) / 255.0f, (outlineColor & 255) / 255.0f);
        GrLog(_T("Outlines: %.1f pixels, creases from %.0f degrees"), outlineWidth, outlineAngle);
    }
    // Realism options (see the option table).
    data.sampler = lowNoise ? 1 : 0;
    if (lowNoise) GrLog(_T("Low-noise sampling on"));
    data.cloudCover = 0.0f;
    if (cloudCover > 0.0f)
    {
        data.cloudCover = cloudCover > 1.0f ? 1.0f : cloudCover;
        // (either way round, at least 10 m thick)
        data.cloudBase = rtMinf(cloudBase, cloudTop);
        data.cloudTop = rtMaxf(rtMaxf(cloudBase, cloudTop), data.cloudBase + 10.0f);
        data.cloudSize = cloudSize > 10.0f ? cloudSize : 10.0f;
        data.cloudDensity = 0.02f * cloudDensity;
        data.cloudMetres = (float)GetMasterScale(UNITS_METERS);
        data.cloudOffset = rtV(cloudSeed * 5123.7f, cloudSeed * 2971.3f, 0.0f);
        // The sun: the brightest directional light.
        data.cloudSunCol = data.cloudSunDir = rtV(0.0f, 0.0f, 0.0f);
        for (size_t i = 0; i < data.lights.size(); i++)
            if (data.lights[i].type == RT_LIGHT_DIRECT && rtMax3(data.lights[i].color) > rtMax3(data.cloudSunCol))
            {
                data.cloudSunCol = data.lights[i].color;
                data.cloudSunDir = -data.lights[i].dir;
            }
        GrLog(_T("Clouds: %.0f%% cover, %.0f to %.0f m (1 unit = %.4g m), sun %s"), data.cloudCover * 100.0f, data.cloudBase, data.cloudTop,
              data.cloudMetres, rtMax3(data.cloudSunCol) > 0.0f ? _T("from the brightest directional light") : _T("not found: lit by the sky only"));
    }
    data.giMaxBounces = (giEnabled && giMaxBounces > data.giBounces) ? (giMaxBounces > 32 ? 32 : giMaxBounces) : 0;
    data.aerialDist = aerialDist > 0.0f ? aerialDist : 0.0f;
    data.mediumDensity = (giEnabled && mediumDensity > 0.0f) ? mediumDensity : 0.0f;
    data.mediumAlbedo = rtV(mediumAlbedo, mediumAlbedo, mediumAlbedo);
    data.mediumG = mediumG < -0.95f ? -0.95f : (mediumG > 0.95f ? 0.95f : mediumG);
    data.mediumMaxDist = mediumMaxDist > 0.0f ? mediumMaxDist : 0.0f;   // 0: rays to the sky stay clear (interiors)
    if (data.giMaxBounces > 0)
        GrLog(_T("GI: Russian roulette from bounce %d up to %d"), data.giBounces, data.giMaxBounces);
    if (aerialDist > 0.0f) GrLog(_T("Aerial perspective: 63%% faded at %.1f units"), aerialDist);
    if (mediumDensity > 0.0f)
        GrLog(giEnabled ? _T("Scattering medium: density %.4g per unit, albedo %.2f, g %.2f, reaches %.1f units")
                        : _T("Scattering medium: needs GI on (ignored) %.4g %.2f %.2f %.1f"),
              mediumDensity, mediumAlbedo, data.mediumG, data.mediumMaxDist);
    // (Smoke is sampled at random too.)
    bool multiPath = giEnabled || glossy || data.motionBlur || data.aoDist > 0.0f || !data.volumes.empty();
    data.pathsPerSample = multiPath ? (giPaths < 1 ? 1 : giPaths) : 1;
    data.lightSamples = lightSamples < 1 ? 1 : lightSamples;
    data.lightPicks = lightPicks < 0 ? 0 : lightPicks;
    data.BuildLightTree();
    if (!data.lightTree.empty())
        GrLog(_T("Many lights: %d lights in a light tree, %d picked per shading point, %d distant ones always"),
              (int)data.lights.size(), data.lightPicks > 0 ? data.lightPicks : 8, (int)data.lightDistant.size());
    else if (data.lightPicks > 0 && (int)data.lights.size() > 2 * data.lightPicks)
        GrLog(_T("Many lights: %d lights, up to %d shadow-tested per shading point (chosen by their brightness there)"),
              (int)data.lights.size(), data.lightPicks);
    data.skyMult = skyMult;
    // Clamp rare very bright samples (fireflies): 10 x the scene's light
    // level (at least 10), so daylight in physical units (mr Sun / mr Sky,
    // sky radiance 20-100) isn't clamped along with the fireflies.
    {
        float level = rtMax3(data.skyColor) * skyMult;
        for (size_t i = 0; i < data.lights.size(); i++)
            if (data.lights[i].type == RT_LIGHT_DIRECT) level = rtMaxf(level, rtMax3(data.lights[i].color));
        if ((data.envMode == RT_ENV_LATLONG || data.envMode == RT_ENV_SKYLIGHT) && !data.envTexels.empty())
        {
            double sum = 0.0;
            size_t n = data.envTexels.size() / 3;
            for (size_t i = 0; i < n; i++) sum += rtMax3(rtV(data.envTexels[i * 3], data.envTexels[i * 3 + 1], data.envTexels[i * 3 + 2]));
            level = rtMaxf(level, (float)(sum / (n ? n : 1)) * skyMult);
        }
        level *= rtMax3(data.exposure);
        data.sampleClamp = multiPath ? 10.0f * rtMaxf(1.0f, level) : 0.0f;
        data.indirectClamp = 0.0f;
        if (clampBounce && multiPath && in.lightMixer)
            GrLog(_T("Light mixer: the firefly clamp works on whole samples (not on bounce light only)"));
        else if (clampBounce && multiPath)
        {
            data.indirectClamp = data.sampleClamp;
            data.sampleClamp = 0.0f;
            GrLog(_T("Firefly clamp on bounce light only: %.0f"), data.indirectClamp);
        }
        else if (multiPath && level > 1.0f) GrLog(_T("Firefly clamp: %.0f (scene light level %.1f)"), data.sampleClamp, level);
    }
    if (glossy && !giEnabled)
        GrLog(_T("Glossy materials: %d paths per sample with GI off"), data.pathsPerSample);
    std::vector<float> rgba((size_t)width * height * 4, 0.0f);
    std::vector<float> aov(needAov ? (size_t)width * height * data.View().numAov * 3 : 0, 0.0f);
    data.aaScale = 1.0f / aa;
    // Animation with the denoiser (frames after the first of one render
    // session): when the camera moves, each frame gets its own noise
    // pattern, which the temporal filter averages out; with a still camera
    // the same pattern keeps still areas steady.
    const bool animation = denoise && denoiseAmt > 0.0f;
    if (animation && history.w == width && history.h == height)
    {
        const RtCamera& a = history.cam;
        const RtCamera& b = data.cam;
        float moved = rtLength(a.trans - b.trans) + rtLength(a.row0 - b.row0) + rtLength(a.row1 - b.row1)
                    + rtLength(a.row2 - b.row2) + fabsf(a.xscale - b.xscale) / rtMaxf(fabsf(b.xscale), 1e-6f);
        if (moved > 1e-5f || b.moving)
            data.frameSeed = rtHash((unsigned int)t) | 1u;
    }
    // Caustics: the photon map, after the BVH (the photons are traced on
    // the CPU, on all cores) and before tracing.
    if (caustics)
    {
        DWORD tc = GetTickCount();
        int sent = 0;
        float rad = 0.0f;
        // The same seed every frame: photons don't depend on the camera, so a
        // still part of the scene keeps the same photon map (no boiling in
        // animations; a new seed per frame measured 0.7 levels of flicker).
        int kept = data.BuildPhotons(causticPhotons, causticRadius, 0x5bd1e995u, sent, rad);
        if (kept > 0)
            GrLog(_T("Caustics: %d of %d photons reached a diffuse surface through glass or mirrors, gather radius %.3g, %.2fs"),
                  kept, sent, rad, (GetTickCount() - tc) / 1000.0f);
        else
            GrLog(_T("Caustics: none (%s)"), sent > 0 ? _T("no photon got through the glass / mirrors") : _T("no glass or mirror objects, or no lights"));
    }
    RtScene scene = data.View();
    if (gSaveScenePath.Length() > 0)
    {
        GrsSettings gs;
        gs.width = width; gs.height = height; gs.aa = aa; gs.noise = noiseThresh;
        gs.bucketMode = bucketsAlways ? 1 : 0; gs.bucketRows = 0; gs.wavefront = wavefront ? 1 : 0;
        gs.timeLimit = timeLimit;
        const char* e = grsSave(GrNarrow(gSaveScenePath.data()).c_str(), scene, gs);
        if (e) GrLog(_T("Scene file %s: %hs"), gSaveScenePath.data(), e);
        else   GrLog(_T("Scene file %s written (%d x %d, AA %d)"), gSaveScenePath.data(), width, height, aa);
        gSaveScenePath = _T("");
    }
    BitmapMonitor mon(tobm, prog, width, height, outX, outY);
    mon.cam = data.cam;
    ToneOperator* tone = mon.SetTone(RP.pToneOp, t, mrPhoto);

    bool aborted = false;
    bool done = false;
    double pathsTaken = 0.0;
    const unsigned devMask = GrDevMask();
    std::vector<int> beUsed;
    std::vector<unsigned> beMask;
    const int nBe = (!forceCPU && gGpu.Available()) ? gGpu.Split(devMask, beUsed, beMask) : 0;
    // Another PC renders (internal testing); if it can't, this one does.
    const std::string remote = keepExport || RP.inMtlEdit || forceCPU ? std::string() : GrRemoteFolder();
    if (!remote.empty())
    {
        if (prog) prog->SetTitle(_T("GPU Render: tracing on the other PC"));
        GrcOptions opt;
        memset(&opt, 0, sizeof(opt));
        opt.bucketMode = bucketsAlways ? 1 : 0;
        opt.aov = needAov ? &aov[0] : NULL;
        opt.timeLimit = timeLimit;
        opt.wavefront = wavefront ? 1 : 0;
        GrcRenderStats gs;
        memset(&gs, 0, sizeof(gs));
        char err[512] = { 0 };
        DWORD tr = GetTickCount();
        int r = grRemoteRender(remote, scene, width, height, aa, noiseThresh, opt, &rgba[0], GpuProgress, &mon, err, sizeof(err), &gs);
        if (r == GRC_ERROR)
        {
            GrLog(_T("Remote rendering (%hs): %hs - rendering here"), remote.c_str(), err);
            std::fill(rgba.begin(), rgba.end(), 0.0f);
            std::fill(aov.begin(), aov.end(), 0.0f);
            mon.Reset();
        }
        else
        {
            GrLog(_T("Remote rendering (%hs): %.2fs with the copying"), remote.c_str(), (GetTickCount() - tr) / 1000.0f);
            aborted = r == GRC_ABORTED;
            pathsTaken = gs.samplesTaken;
            lastDevice = _T("the other PC's GPU");
            done = true;
        }
    }
    // The queue: GPUs on several back ends, the CPU joining, or asked for.
    const bool useQueue = !done && nBe > 0 && (nBe > 1 || gDevCpu || workQueue);
    if (useQueue)
    {
        if (prog)
            prog->SetTitle(gDevCpu ? _T("GPU Render: tracing on GPU and CPU") : _T("GPU Render: tracing on GPU"));
        GrQueue q;
        q.next = 0; q.abort = 0; q.rowsCpu = 0;
        // About 16 bands, so the back ends finish close together; at most
        // about a million pixels each (GPU memory), at least 16 rows.
        int br = (height + 15) / 16;
        int maxBr = 1024 * 1024 / (width > 0 ? width : 1);
        if (br > maxBr) br = maxBr;
        if (br < 16) br = 16;
        q.bandRows = br; q.height = height;
        InitializeCriticalSection(&q.lock);
        q.cpuVer.assign(height, 0);
        q.cpuRows = 0;
        q.scene = &scene; q.width = width; q.aa = aa; q.noise = noiseThresh;
        memset(&q.opt, 0, sizeof(q.opt));
        q.opt.aov = needAov ? &aov[0] : NULL;
        q.opt.timeLimit = timeLimit;
        q.opt.wavefront = wavefront ? 1 : 0;
        q.opt.bucketRows = br;
        q.rgba = &rgba[0];
        q.aov = needAov ? &aov[0] : NULL;
        q.cpuResult.aborted = false; q.cpuResult.crashed = false; q.cpuResult.threads = 0;
        q.nGpu = nBe < 8 ? nBe : 8;
        int gpusUsed = 0;
        for (int k = 0; k < q.nGpu; k++)
        {
            GrQueueGpu& g = q.gpu[k];
            g.q = &q; g.backend = beUsed[k]; g.localMask = beMask[k];
            g.ver.assign(height, 0); g.rows = 0; g.bands = 0; g.result = GRC_ERROR;
            memset(&g.stats, 0, sizeof(g.stats));
            unsigned gm = 0u;
            for (int d = 0; d < gGpu.DeviceCount(); d++)
            {
                if (!GpuBridge::Selected(devMask, d)) continue;
                std::vector<int> b1; std::vector<unsigned> m1;
                gGpu.Split(1u << d, b1, m1);
                if (!b1.empty() && b1[0] == g.backend) { gm |= 1u << d; gpusUsed++; }
            }
            g.names = gGpu.Describe(gm);
        }
        // Each GPU needs a host thread to feed it: the CPU renders on the
        // cores left over, and stays out when there are none.
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        q.cpuThreads = (int)si.dwNumberOfProcessors - gpusUsed;
        const bool cpuJoins = gDevCpu && q.cpuThreads >= 1;
        if (gDevCpu && !cpuJoins)
            GrLog(_T("Work queue: CPU not used - its %d cores are all needed to drive %d GPUs"),
                  (int)si.dwNumberOfProcessors, gpusUsed);
        HANDLE th[9];
        int nth = 0;
        for (int k = 0; k < q.nGpu; k++)
        {
            th[nth] = (HANDLE)_beginthreadex(NULL, 0, GrQueueGpuThread, &q.gpu[k], 0, NULL);
            if (th[nth]) nth++;
        }
        if (cpuJoins)
        {
            th[nth] = (HANDLE)_beginthreadex(NULL, 0, GrQueueCpuThread, &q, 0, NULL);
            if (th[nth]) nth++;
        }
        std::vector<unsigned char> comb(height, 0);
        for (;;)
        {
            DWORD w = nth > 0 ? WaitForMultipleObjects((DWORD)nth, th, TRUE, 100) : WAIT_OBJECT_0;
            EnterCriticalSection(&q.lock);
            int rows = q.cpuRows;
            for (int y = 0; y < height; y++)
            {
                unsigned char v = q.cpuVer[y];
                for (int k = 0; k < q.nGpu && !v; k++) v = q.gpu[k].ver[y];
                comb[y] = v;
            }
            for (int k = 0; k < q.nGpu; k++) rows += q.gpu[k].rows;
            LeaveCriticalSection(&q.lock);
            if (!mon.Update(&rgba[0], &comb[0], rows < height ? rows : height))
                InterlockedExchange(&q.abort, 1);
            if (w != WAIT_TIMEOUT) break;
        }
        for (int i = 0; i < nth; i++) CloseHandle(th[i]);
        DeleteCriticalSection(&q.lock);
        const double perPixel = (double)rtSamplesPerPixel(scene, aa);
        pathsTaken = (double)q.cpuRows * width * perPixel;
        int failed = -1;
        bool gpuAborted = false, timedOut = false;
        for (int k = 0; k < q.nGpu; k++)
        {
            const GrQueueGpu& g = q.gpu[k];
            pathsTaken += g.stats.samplesTaken;
            GrLog(_T("Work queue: %s (%s) took %d bands of up to %d rows"), g.names.data(), gGpu.BackendLabel(g.backend),
                  (int)g.bands, br);
            if (g.result == GRC_ERROR && failed < 0) failed = k;
            if (g.result == GRC_ABORTED) gpuAborted = true;
            if (g.stats.timedOut) timedOut = true;
        }
        if (timedOut)
            GrLog(_T("Work queue: the GPUs stopped at the time limit (%.0f s)"), timeLimit);
        if (cpuJoins)
            GrLog(_T("Work queue: the CPU took %d of %d rows (%d thread%s)"), (int)q.rowsCpu, height, q.cpuResult.threads,
                  q.cpuResult.threads == 1 ? _T("") : _T("s"));
        if (q.cpuResult.crashed)
            lastError = _T("CPU part stopped: internal error in the tracer.");
        if (failed >= 0 && !q.abort)
        {
            // Fall back to the CPU for the whole image, as without the queue.
            lastError.printf(_T("GPU failed (%s), used CPU: "), gGpu.BackendLabel(q.gpu[failed].backend));
            lastError += q.gpu[failed].error;
            std::fill(rgba.begin(), rgba.end(), 0.0f);
            std::fill(aov.begin(), aov.end(), 0.0f);
            mon.Reset();
        }
        else
        {
            aborted = q.abort != 0 || gpuAborted || q.cpuResult.aborted;
            lastDevice = gGpu.Describe(devMask);
            if (cpuJoins)
            {
                TSTR c;
                c.printf(_T(" + CPU (%d thread%s)"), q.cpuResult.threads, q.cpuResult.threads == 1 ? _T("") : _T("s"));
                lastDevice += c;
            }
            if (wavefront) lastDevice += _T(" (wavefront)");
            lastDevice += _T(", work queue");
            done = true;
        }
    }
    else if (nBe == 1 && !done)
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: tracing on GPU"));
        TSTR err;
        GrcRenderStats gs;
        memset(&gs, 0, sizeof(gs));
        GrcOptions opt;
        memset(&opt, 0, sizeof(opt));
        opt.bucketMode = bucketsAlways ? 1 : 0;
        opt.aov = needAov ? &aov[0] : NULL;
        opt.timeLimit = timeLimit;
        opt.wavefront = wavefront ? 1 : 0;
        // Continue a stopped render: its state, if it was this same scene and view.
        GrcState state;
        memset(&state, 0, sizeof(state));
        const std::string pfile = GrProgressFile();
        const int perPixel = rtSamplesPerPixel(scene, aa);
        const bool keep = keepProgress && !keepExport && !RP.inMtlEdit && !bucketsAlways;
        if (keep)
        {
            const GrKey key = grSceneKey(scene, width, height, aa, noiseThresh, needAov);
            bool have = gProgress.key == key && gProgress.w == width && gProgress.h == height;
            if (!have) have = gProgress.Load(pfile.c_str(), key, width, height, needAov ? scene.numAov : 0);
            if (have)
            {
                state.loaded = 1;
                GrLog(_T("Continuing the stopped render of this scene, %.0f%% of it is done"), gProgress.Percent(perPixel));
            }
            else gProgress.Size(width, height, needAov ? scene.numAov : 0);
            gProgress.key = key;
            state.accum = &gProgress.accum[0]; state.lumSq = &gProgress.lumSq[0]; state.count = &gProgress.count[0];
            state.aov = needAov ? &gProgress.aov[0] : NULL;
            opt.state = &state;
        }
        int r = gGpu.RenderOn(beUsed[0], beMask[0], scene, width, height, aa, noiseThresh, opt, &rgba[0], GpuProgress, &mon, err, gs);
        if (keep)
        {
            if (state.saved && (r == GRC_ABORTED || gs.timedOut) && gProgress.Percent(perPixel) < 99.99)
            {
                bool ok = !pfile.empty() && gProgress.Save(pfile.c_str());
                GrLog(_T("%s at %.0f%%: render this scene again to continue%s"), gs.timedOut ? _T("Time limit") : _T("Stopped"),
                      gProgress.Percent(perPixel), ok ? _T(" (kept on disk too)") : _T(" (until Max closes)"));
            }
            else
            {
                if (r != GRC_ERROR && !state.saved) GrLog(_T("Continue later: not possible for this render (buckets)"));
                gProgress.Clear();
                if (r == GRC_OK) DeleteFileA(pfile.c_str());
            }
        }
        pathsTaken = gs.samplesTaken;
        if (gs.freeMB > 0.0)
        {
            if (gs.buckets > 0)
                lastMemInfo.printf(_T("GPU memory: scene %.0f MB, buckets %d x %d rows (%.0f MB), %.0f MB free"),
                                   gs.sceneMB, gs.buckets, gs.bandRows, gs.frameMB, gs.freeMB);
            else
                lastMemInfo.printf(_T("GPU memory: scene %.0f MB, frame %.0f MB, %.0f MB free"),
                                   gs.sceneMB, gs.frameMB, gs.freeMB);
            GrLog(_T("%s"), lastMemInfo.data());
        }
        if (gs.totalSamples > 0.0)
            GrLog(_T("Adaptive sampling: %.0f%% of the maximum samples taken (noise threshold %.3f, 8 x 8 tiles)%s"),
                  100.0 * gs.samplesTaken / gs.totalSamples, noiseThresh,
                  gs.timedOut ? _T(", stopped at the time limit") : _T(""));
        if (r == GRC_ERROR)
        {
            // Fall back to the CPU so the user still gets an image.
            lastError.printf(_T("GPU failed (%s), used CPU: "), gGpu.BackendLabel(beUsed[0]));
            lastError += err;
            std::fill(rgba.begin(), rgba.end(), 0.0f);
            std::fill(aov.begin(), aov.end(), 0.0f);
            mon.Reset();
        }
        else
        {
            aborted = (r == GRC_ABORTED);
            lastDevice = gGpu.Describe(devMask);
            if (wavefront) lastDevice += _T(" (wavefront)");
            done = true;
        }
    }
    if (!done)
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: tracing on CPU"));
        CpuRenderResult res = CpuRender(scene, width, height, aa, &rgba[0], &mon, needAov ? &aov[0] : NULL);
        aborted = res.aborted;
        lastDevice.printf(_T("CPU, %d threads"), res.threads);
        if (res.crashed)
            lastError = _T("Render stopped: internal error in the tracer.");
    }

    // Stopped by the user: if every pixel has had at least one pass, the
    // image is whole, only noisier, so it is still denoised, tone mapped
    // and written to the render elements; otherwise left as it is (the
    // denoiser would smear the unfinished parts).
    const bool whole = !aborted || mon.AllRowsSeen();
    if (aborted)
        GrLog(whole ? _T("Stopped: every pixel had at least one pass - finishing the image as it is")
                    : _T("Stopped before the first pass finished - image left as rendered"));
    if (denoise && denoiseAmt > 0.0f && whole)
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: denoising"));
        DWORD td = GetTickCount();
        try
        {
            DenoiseGuide guide;
            DenoiseComputeGuide(scene, width, height, guide);
            DWORD tg = GetTickCount();
            TSTR derr;
            bool onGpu = !forceCPU && gGpu.Denoise(&rgba[0], guide, denoiseAmt, derr);
            if (!onGpu)
            {
                if (derr.Length() > 0) GrLog(_T("GPU denoising unavailable (%s), using the CPU"), derr.data());
                DenoiseImage(&rgba[0], guide, denoiseAmt);
            }
            // The noisy path-traced render elements too (not glow or background).
            if (needAov)
            {
                std::vector<float> tmp((size_t)width * height * 4);
                std::vector<int> dn;
                const int std_[] = { RT_AOV_DIFFUSE, RT_AOV_SPECULAR, RT_AOV_REFLECT, RT_AOV_REFRACT, RT_AOV_LIGHTING, RT_AOV_AO };
                dn.assign(std_, std_ + 6);
                if (data.extra & RT_EXTRA_SHADOW) dn.push_back(RT_AOV_EXTRA);
                for (int g = 0; g < data.lightGroups; g++) dn.push_back(RT_AOV_GROUPS + g);
                for (size_t k = 0; k < dn.size(); k++)
                {
                    bool wanted = dn[k] >= RT_AOV_EXTRA;
                    const bool shadow = dn[k] == RT_AOV_EXTRA;      // (its y and z are the velocity)
                    for (size_t e = 0; e < elems.size(); e++) wanted = wanted || ElementAov(elems[e].kind) == dn[k];
                    if (!wanted) continue;
                    const size_t np = (size_t)width * height;
                    for (size_t p = 0; p < np; p++)
                    {
                        const float* a = &aov[(p * scene.numAov + dn[k]) * 3];
                        tmp[p * 4 + 0] = a[0]; tmp[p * 4 + 1] = a[shadow ? 0 : 1]; tmp[p * 4 + 2] = a[shadow ? 0 : 2]; tmp[p * 4 + 3] = 1.0f;
                    }
                    TSTR e2;
                    if (!(onGpu && gGpu.Denoise(&tmp[0], guide, denoiseAmt, e2)))
                        DenoiseImage(&tmp[0], guide, denoiseAmt);
                    for (size_t p = 0; p < np; p++)
                    {
                        float* a = &aov[(p * scene.numAov + dn[k]) * 3];
                        a[0] = tmp[p * 4 + 0];
                        if (!shadow) { a[1] = tmp[p * 4 + 1]; a[2] = tmp[p * 4 + 2]; }
                    }
                }
            }
            if (animation)
            {
                int reused = TemporalFilter(&rgba[0], guide, scene.cam, history);
                if (history.w == width && (reused > 0 || history.outside + history.badDepth + history.badNormal > 0))
                    GrLog(_T("Temporal filter: %d%% of pixels blended with the previous frame%s (not: %d outside, %d depth, %d normal)"),
                          (int)(100.0 * reused / ((double)width * height)), data.frameSeed ? _T(" (camera moving)") : _T(""),
                          history.outside, history.badDepth, history.badNormal);
            }
            std::vector<unsigned char> all(height, 1);
            mon.Reset();
            mon.Update(&rgba[0], &all[0], height);
            GrLog(_T("Denoised (strength %.2f): guide %.2fs, filter %.2fs on the %s"), denoiseAmt,
                  (tg - td) / 1000.0f, (GetTickCount() - tg) / 1000.0f, onGpu ? _T("GPU") : _T("CPU"));
        }
        catch (...)
        {
            GrLog(_T("Denoising failed; image left as rendered"));
        }
    }

    // Light mixer: keep the images, and show the mix set in the panel.
    if (in.lightMixer && whole && width == bmW && height == bmH)
    {
        const size_t np = (size_t)width * height;
        const int n = data.lightGroups;
        const bool same = gMixer.names == data.groupNames;
        gMixer.w = width; gMixer.h = height;
        gMixer.names = data.groupNames;
        gMixer.nodes.clear();
        for (int g = 0; g < n; g++) gMixer.nodes.push_back(static_cast<INode*>(data.groupNodes[g]));
        if (!same) for (int g = 0; g <= RT_MAX_GROUPS; g++) gMixer.mult[g] = 1.0f;
        gMixer.rgba = rgba;
        gMixer.lights.resize(np * n * 3);
        for (size_t p = 0; p < np; p++)
            for (int k = 0; k < n * 3; k++)
                gMixer.lights[p * n * 3 + k] = aov[(p * scene.numAov + RT_AOV_GROUPS) * 3 + k];
        GrLog(_T("Light mixer: %d light image(s) kept, %.0f MB%s"), n, (gMixer.lights.size() + gMixer.rgba.size()) * 4.0 / 1048576.0,
              gMixer.Changed() ? _T("; shown with the brightnesses set in the mixer") : _T(""));
        if (gMixer.Changed())
        {
            gMixer.Mix(rgba);
            std::vector<unsigned char> all(height, 1);
            mon.Reset();
            mon.Update(&rgba[0], &all[0], height);
        }
    }
    if (whole) FinishImage(rgba, width, height, t, tone, mon);

    if (!elems.empty() && whole)
        WriteElements(elems, scene, data, aov, rgba, width, height, aa, outX, outY, t);
    if (whole)
    {
        WriteGBuffer(tobm, scene, data, width, height, aa, outX, outY, t);
        if (!aborted) RunRenderEffects(this, RP, view, data.cam, tobm, t, prog);
    }

    lastTraceMs = GetTickCount() - t1;
    if (pathsTaken > 0.0 && lastTraceMs > 0)
        GrLog(_T("Speed: %.0f million paths in %.1fs = %.2f million paths/s"),
              pathsTaken / 1e6, lastTraceMs / 1000.0, pathsTaken / 1e6 / (lastTraceMs / 1000.0));
    GrLog(_T("Trace: %s, AA %d, depth %d, GI %s (bounces %d, paths %d), light samples %d, sky x%.2f, export %.2fs, trace %.2fs%s%s%s"),
          lastDevice.data(), aa, data.maxDepth, data.giEnabled ? _T("on") : _T("off"), data.giBounces,
          data.pathsPerSample, data.lightSamples, data.skyMult, lastExportMs / 1000.0f, lastTraceMs / 1000.0f, aborted ? _T(", aborted") : _T(""),
          lastError.Length() ? _T(", ") : _T(""), lastError.data());
    GrLogClose();

    if (!keepExport)
    {
        // Animation time report (a single frame writes it too: one line).
        DWORD ms = GetTickCount() - t0;
        int frame = t / GetTicksPerFrame();
        if (framesSinceOpen == 0)
            GrFrameNote(true, _T("frame  export_s  trace_s  total_s  objects_reused"));
        GrFrameNote(false, _T("%5d  %8.2f  %7.2f  %7.2f  %d"), frame, lastExportMs / 1000.0f, lastTraceMs / 1000.0f,
                    ms / 1000.0f, lastStats.cachedObjects);
        if (ms > animSlowMs) { animSlowMs = ms; animSlowFrame = frame; }
        framesSinceOpen++;
    }

    gLast.valid = true;
    gLast.stats = lastStats;
    gLast.exportMs = lastExportMs;
    gLast.traceMs = lastTraceMs;
    gLast.device = lastDevice;
    gLast.error = lastError;
    gLast.memInfo = lastMemInfo;

    tobm->RefreshWindow();
    if (activeDlg)
        activeDlg->UpdateInfo();

    return aborted ? 0 : 1;
}

void GPURenderer::Close(HWND hwnd, RendProgressCallback* prog)
{
    if (renderBegun && sceneNode)
    {
        GrRenderState(sceneNode, GetCOREInterface()->GetTime(), false);
        if (!RP.inMtlEdit) BroadcastNotification(NOTIFY_POST_RENDER);
    }
    renderBegun = false;
    sceneNode = NULL;
    viewNode  = NULL;
    if (framesSinceOpen > 1)
    {
        DWORD ms = GetTickCount() - animStartMs;
        GrFrameNote(false, _T("%d frames in %.1f s (%.2f s a frame); slowest frame %d (%.2f s)"),
                    framesSinceOpen, ms / 1000.0f, ms / 1000.0f / framesSinceOpen, animSlowFrame, animSlowMs / 1000.0f);
    }
    if (animCache)
    {
        GeomCacheClear();
        RtBvhCacheClear();
        animCache = false;
    }
    framesSinceOpen = 0;
}

//---------------------------------------------------------------------
// Class descriptor and DLL entry points
//---------------------------------------------------------------------
class GPURenderClassDesc : public ClassDesc
{
public:
    int           IsPublic()                 { return 1; }
    void*         Create(BOOL loading)       { return new GPURenderer; }
    const TCHAR*  ClassName()                { return GetString(IDS_CLASS_NAME); }
    SClass_ID     SuperClassID()             { return RENDERER_CLASS_ID; }
    Class_ID      ClassID()                  { return GPURENDER_CLASS_ID; }
    const TCHAR*  Category()                 { return _T(""); }
    void          ResetClassParams(BOOL)     {}
};

static GPURenderClassDesc gpuRenderDesc;

BOOL WINAPI DllMain(HINSTANCE hinstDLL, ULONG fdwReason, LPVOID)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        hInstance = hinstDLL;
        DisableThreadLibraryCalls(hInstance);
    }
    return TRUE;
}

__declspec(dllexport) const TCHAR* LibDescription() { return GetString(IDS_LIBDESCRIPTION); }
__declspec(dllexport) int          LibNumberClasses() { return 2; }
__declspec(dllexport) ClassDesc*   LibClassDesc(int i)
{
    switch (i)
    {
    case 0:  return &gpuRenderDesc;
    case 1:  return GetPbrMtlDesc();
    default: return NULL;
    }
}
__declspec(dllexport) ULONG        LibVersion() { return VERSION_3DSMAX; }
