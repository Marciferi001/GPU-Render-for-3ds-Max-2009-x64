/**********************************************************************
    export.cpp - 3ds Max scene -> RtSceneData

    Converts renderable geometry to world-space triangles with smoothing-
    group normals; Standard, GPU PBR and V-Ray materials to RtMaterial;
    texture maps to bitmaps, baked images or GPU procedural programs;
    Max, photometric and V-Ray lights (incl. IES profiles) to RtLight;
    and the environment and view. V-Ray objects are read by parameter
    name, so the V-Ray SDK is not needed.
 **********************************************************************/
#include <map>
#include <set>
#include <string>
#include <ctype.h>
#include <stdlib.h>
#include <stdarg.h>
#include <tchar.h>
#include "max.h"
#include "bmmlib.h"     // before anything that pulls in bitmap.h
#include "export.h"
#include "genlight.h"
#include "lslights.h"
#include "shadgen.h"
#include "stdmat.h"
#include "mapeval.h"
#include "pbrmtl.h"
#include "units.h"

//---------------------------------------------------------------------
// Diagnostic log
//---------------------------------------------------------------------
static FILE* gLog = NULL;

void GrLogOpen()
{
    GrLogClose();
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 32) return;
    _tcscat(path, _T("gpurender_log.txt"));
    gLog = _tfopen(path, _T("w"));
}

void GrLog(const TCHAR* fmt, ...)
{
    if (!gLog) return;
    va_list args;
    va_start(args, fmt);
    _vftprintf(gLog, fmt, args);
    va_end(args);
    _fputts(_T("\n"), gLog);
    fflush(gLog);
}

void GrLogClose()
{
    if (gLog) fclose(gLog);
    gLog = NULL;
}

static TSTR Describe(MtlBase* m)
{
    if (!m) return TSTR(_T("(none)"));
    TSTR cls;
    m->GetClassName(cls);
    TSTR s;
    s.printf(_T("\"%s\" (%s)"), m->GetName().data(), cls.data());
    return s;
}

static inline RtVec3 ToRt(const Point3& p) { return rtV(p.x, p.y, p.z); }
static inline RtVec3 ToRt(const Color& c)  { return rtV(c.r, c.g, c.b); }

//---------------------------------------------------------------------
// Parameters by name. V-Ray's SDK isn't needed: its materials, lights
// and maps keep their settings in ParamBlock2s, which we search by the
// parameters' internal (MAXScript) names.
//---------------------------------------------------------------------
static bool PbFindIn(IParamBlock2* b, const TCHAR* name, ParamID& id)
{
    if (!b) return false;
    ParamBlockDesc2* d = b->GetDesc();
    if (!d) return false;
    for (int j = 0; j < d->count; j++)
    {
        const ParamDef& pd = d->paramdefs[j];
        if (pd.int_name && _tcsicmp(pd.int_name, name) == 0) { id = pd.ID; return true; }
    }
    return false;
}

static bool PbFind(Animatable* a, const TCHAR* name, IParamBlock2*& pb, ParamID& id)
{
    if (!a) return false;
    for (int i = 0; i < a->NumParamBlocks(); i++)
        if (PbFindIn(a->GetParamBlock(i), name, id)) { pb = a->GetParamBlock(i); return true; }
    // Some plugins only expose their blocks as references.
    ReferenceMaker* rm = static_cast<ReferenceMaker*>(a);
    for (int i = 0; i < rm->NumRefs(); i++)
    {
        ReferenceTarget* r = rm->GetReference(i);
        if (r && r->SuperClassID() == PARAMETER_BLOCK2_CLASS_ID
            && PbFindIn(static_cast<IParamBlock2*>(r), name, id))
        {
            pb = static_cast<IParamBlock2*>(r);
            return true;
        }
    }
    return false;
}

float PbFloat(Animatable* a, const TCHAR* name, TimeValue t, float def)
{
    IParamBlock2* pb; ParamID id;
    if (!PbFind(a, name, pb, id)) return def;
    Interval iv = FOREVER;
    ParamType2 ty = pb->GetParameterType(id);
    if (ty == TYPE_INT || ty == TYPE_BOOL || ty == TYPE_RADIOBTN_INDEX)
    {
        int v = 0;
        return pb->GetValue(id, t, v, iv) ? (float)v : def;
    }
    float v = def;
    return pb->GetValue(id, t, v, iv) ? v : def;
}

int PbInt(Animatable* a, const TCHAR* name, TimeValue t, int def)
{
    IParamBlock2* pb; ParamID id;
    if (!PbFind(a, name, pb, id)) return def;
    Interval iv = FOREVER;
    ParamType2 ty = pb->GetParameterType(id);
    if (ty == TYPE_FLOAT || ty == TYPE_WORLD || ty == TYPE_PCNT_FRAC || ty == TYPE_ANGLE)
    {
        float v = 0.0f;
        return pb->GetValue(id, t, v, iv) ? (int)v : def;
    }
    int v = def;
    return pb->GetValue(id, t, v, iv) ? v : def;
}

// Percent parameters: stored either as a fraction or as 0..100.
static float PbPercent(Animatable* a, const TCHAR* name, TimeValue t, float defFrac)
{
    IParamBlock2* pb; ParamID id;
    if (!PbFind(a, name, pb, id)) return defFrac;
    Interval iv = FOREVER;
    float v = 0.0f;
    if (!pb->GetValue(id, t, v, iv)) return defFrac;
    return pb->GetParameterType(id) == TYPE_PCNT_FRAC ? v : v * 0.01f;
}

Color PbColor(Animatable* a, const TCHAR* name, TimeValue t, const Color& def)
{
    IParamBlock2* pb; ParamID id;
    if (!PbFind(a, name, pb, id)) return def;
    Interval iv = FOREVER;
    if (pb->GetParameterType(id) == TYPE_FRGBA)
    {
        AColor c;
        return pb->GetValue(id, t, c, iv) ? Color(c.r, c.g, c.b) : def;
    }
    Color c = def;
    return pb->GetValue(id, t, c, iv) ? c : def;
}

static Texmap* PbTexmap(Animatable* a, const TCHAR* name, TimeValue t)
{
    IParamBlock2* pb; ParamID id;
    if (!PbFind(a, name, pb, id)) return NULL;
    return pb->GetTexmap(id, t);
}

static Mtl* PbMtl(Animatable* a, const TCHAR* name, TimeValue t)
{
    IParamBlock2* pb; ParamID id;
    if (!PbFind(a, name, pb, id)) return NULL;
    return pb->GetMtl(id, t);
}

// Max map class IDs not in plugapi.h.
#ifndef WOOD_CLASS_ID
#define WOOD_CLASS_ID 0x0000214
#endif
#ifndef DENT_CLASS_ID
#define DENT_CLASS_ID 0x0000218
#endif

// V-Ray 1.50 class IDs (from the installed plugin).
static const Class_ID VRAYMTL_ID        (935280431, 1882483036);
static const Class_ID VRAYLIGHTMTL_ID   (2093950526, 1062943161);
static const Class_ID VRAY2SIDEDMTL_ID  (1617324138, 292756299);
static const Class_ID VRAYBLENDMTL_ID   (1033896987, 256077361);
static const Class_ID VRAYMTLWRAPPER_ID (1083512799, 979322038);
static const Class_ID VRAYOVERRIDEMTL_ID(366087787, 1424103403);
static const Class_ID VRAYLIGHT_ID      (1012233633, 1607860959);
static const Class_ID VRAYSUN_ID        (1932264323, 2107193206);
static const Class_ID VRAYIES_ID        (783232775, 2126794545);
static const Class_ID VRAYSHADOW_ID     (497999967, 1957877263);
static const Class_ID VRAYMAP_ID        (1015928476, 84607157);
static const Class_ID VRAYNORMALMAP_ID  (1912237649, 1912962095);

// Black-body colour (approximation), brightest channel = 1.
static Color KelvinColor(float k)
{
    float t = (k < 1000.0f ? 1000.0f : (k > 40000.0f ? 40000.0f : k)) / 100.0f;
    float r, g, b;
    if (t <= 66.0f)
    {
        r = 255.0f;
        g = 99.4708025861f * logf(t) - 161.1195681661f;
        b = t <= 19.0f ? 0.0f : 138.5177312231f * logf(t - 10.0f) - 305.0447927307f;
    }
    else
    {
        r = 329.698727446f * powf(t - 60.0f, -0.1332047592f);
        g = 288.1221695283f * powf(t - 60.0f, -0.0755148492f);
        b = 255.0f;
    }
    Color c(r < 0 ? 0 : r, g < 0 ? 0 : g, b < 0 ? 0 : b);
    float m = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
    return m > 0.0f ? c / m : Color(1, 1, 1);
}

// A V-Ray dome light's map lights the scene when there's no environment map.
static Texmap* gDomeMap = NULL;
static float   gDomeMult = 1.0f;

#ifndef VIEW_DEFAULT_WIDTH
#define VIEW_DEFAULT_WIDTH ((float)400.0)
#endif

//---------------------------------------------------------------------
// Camera
//---------------------------------------------------------------------
void MakeCamera(const ViewParams& vp, int width, int height, float pixelAspect, RtCamera& cam)
{
    float dw2 = 0.5f * float(width);
    float dh2 = 0.5f * float(height);
    if (pixelAspect <= 0.0f) pixelAspect = 1.0f;

    cam.cx = dw2;
    cam.cy = dh2;
    if (vp.projType == PROJ_PERSPECTIVE)
    {
        cam.ortho = 0;
        float fac = -(float)(1.0 / tan(0.5 * (double)vp.fov));
        cam.xscale = fac * dw2;
    }
    else
    {
        cam.ortho = 1;
        float zoom = vp.zoom > 0.0f ? vp.zoom : 1.0f;
        cam.xscale = float(width) / (VIEW_DEFAULT_WIDTH * zoom);
    }
    cam.yscale = -pixelAspect * cam.xscale;
    // Perspective: radians per pixel; parallel: world units per pixel.
    cam.pixelSpread = 1.0f / fabsf(cam.xscale);
    cam.winX0 = cam.winY0 = 0.0f;
    cam.winInv = 1.0f;

    Matrix3 c2w = Inverse(vp.affineTM);
    cam.row0  = ToRt(c2w.GetRow(0));
    cam.row1  = ToRt(c2w.GetRow(1));
    cam.row2  = ToRt(c2w.GetRow(2));
    cam.trans = ToRt(c2w.GetRow(3));
}

bool ViewFromCameraNode(INode* node, TimeValue t, int width, ViewParams& vp)
{
    if (!node) return false;
    const ObjectState& os = node->EvalWorldState(t);
    if (!os.obj || os.obj->SuperClassID() != CAMERA_CLASS_ID) return false;

    CameraObject* cam = static_cast<CameraObject*>(os.obj);
    Matrix3 tm = node->GetObjTMAfterWSM(t);
    for (int i = 0; i < 3; i++)
        tm.SetRow(i, Normalize(tm.GetRow(i)));     // remove scaling

    vp.affineTM = Inverse(tm);
    vp.prevAffineTM = vp.affineTM;
    vp.fov = cam->GetFOV(t);
    vp.hither = 0.0f;
    vp.yon = 1e30f;
    vp.distance = 1.0f;
    vp.nearRange = 0.0f;
    vp.farRange = 1e30f;
    if (cam->IsOrtho())
    {
        // Same framing as the perspective view at the target distance.
        float worldWidth = 2.0f * cam->GetTDist(t) * (float)tan(0.5 * (double)vp.fov);
        vp.projType = PROJ_PARALLEL;
        vp.zoom = worldWidth / VIEW_DEFAULT_WIDTH;
    }
    else
    {
        vp.projType = PROJ_PERSPECTIVE;
        vp.zoom = 1.0f;
    }
    return true;
}

//---------------------------------------------------------------------
// Materials
//---------------------------------------------------------------------
static void InitSlot(RtMapSlot& s)
{
    memset(&s, 0, sizeof(s));
    s.tex = -1;
    s.proc = -1;
    s.uvm[0] = 1.0f; s.uvm[3] = 1.0f;     // identity UV transform
}

static void InitMaterial(RtMaterial& m)
{
    memset(&m, 0, sizeof(m));
    m.opacity = 1.0f;
    m.ior = 1.5f;
    InitSlot(m.diffuseMap);
    InitSlot(m.opacityMap);
    InitSlot(m.specLevelMap);
    InitSlot(m.bumpMap);
    InitSlot(m.metalMap);
    InitSlot(m.roughMap);
    InitSlot(m.normalMap);
    InitSlot(m.emissionMap);
    InitSlot(m.reflMap);
    InitSlot(m.refrMap);
    InitSlot(m.refrGlossMap);
    m.fogColor = rtV(1.0f, 1.0f, 1.0f);
    m.reflGloss = m.refrGloss = 1.0f;
    m.reflIor = 1.6f;
    m.model = RT_MODEL_STANDARD;
    m.roughness = 0.5f;
    m.normalStrength = 1.0f;
    m.emissionStrength = 1.0f;
}

static unsigned int PackColor(const AColor& c)
{
    float v[4] = { c.r, c.g, c.b, c.a };
    unsigned int out = 0;
    for (int i = 0; i < 4; i++)
    {
        float x = v[i] < 0.0f ? 0.0f : (v[i] > 1.0f ? 1.0f : v[i]);
        out |= ((unsigned int)(x * 255.0f + 0.5f)) << (i * 8);
    }
    return out;
}

// Calls EvalColor, guarding against maps that need a full renderer
// (with /EHa, access violations are caught here too).
static bool SafeEvalColor(Texmap* tex, MapContext& sc, AColor& out)
{
    try
    {
        out = tex->EvalColor(sc);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

//---------------------------------------------------------------------
// Bake cache: evaluating maps through Max is slow (one EvalColor per
// texel), so baked images are kept between renders. Before reusing one
// we re-evaluate a grid of 8 x 8 texels; if any differs, the map has
// changed and is baked again. Keys are only compared, never dereferenced.
//---------------------------------------------------------------------
struct Baked2D  { int n; std::vector<unsigned int> img; };
struct BakedEnv { int w, h; bool screen; std::vector<float> img; };
static std::map<Texmap*, Baked2D>  g2DCache;
static std::map<Texmap*, BakedEnv> gEnvCache;

// The texel positions checked before reusing a cached image.
static void CheckPoints(int w, int h, std::vector<int>& xs, std::vector<int>& ys)
{
    xs.clear(); ys.clear();
    for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++)
        {
            xs.push_back((i * w) / 8 + w / 16);
            ys.push_back((j * h) / 8 + h / 16);
        }
}

enum SlotResult { SLOT_NONE = 0, SLOT_TEXTURE = 1, SLOT_3D = 2 };

// True if a map (or any map inside it) is positioned in 3D space
// (Object/World XYZ) rather than by UV coordinates. Those can't be baked
// into a UV image; we evaluate them at the vertices instead.
static bool Is3DMap(Texmap* tex, int depth = 0)
{
    if (!tex || depth > 16) return false;
    XYZGen* xyz = tex->GetTheXYZGen();
    if (xyz)
    {
        if (!xyz->IsStdXYZGen()) return true;
        int cs = static_cast<StdXYZGen*>(xyz)->GetCoordSystem();
        if (cs == XYZ_COORDS || cs == XYZ_WORLD_COORDS) return true;
    }
    if (tex->GetUVWSource() != UVWSRC_EXPLICIT) return true;
    for (int i = 0; i < tex->NumSubTexmaps(); i++)
        if (Is3DMap(tex->GetSubTexmap(i), depth + 1)) return true;
    return false;
}

// Maps that mean "trace a ray" in a reflection/refraction slot.
static bool IsRayMap(Texmap* tex)
{
    if (!tex) return false;
    if (tex->GetInterface(IID_RAYTRACE_MAP)) return true;
    Class_ID id = tex->ClassID();
    return id == Class_ID(ACUBIC_CLASS_ID, 0) || id == Class_ID(MIRROR_CLASS_ID, 0) || id == VRAYMAP_ID;
}

struct MaterialTable
{
    std::map<Mtl*, int>    byMtl;
    std::map<DWORD, int>   byWire;
    std::map<Texmap*, int> byTex;
    std::vector<int>       channel;        // per material: UV channel, -1 = none
    std::vector<Texmap*>   vertexMap;      // per material: 3D diffuse map, or NULL
    RtSceneData& data;
    std::vector<RtMaterial>& out;
    TimeValue t;
    Matrix3 worldToCam;
    int bakeSize;
    int failedMaps;

    MaterialTable(RtSceneData& d, TimeValue time, const Matrix3& w2c)
        : data(d), out(d.materials), t(time), worldToCam(w2c), bakeSize(1024), failedMaps(0), curIor(1.5f) {}

    // Statistics of 3D maps evaluated at vertices, for the log.
    std::vector<float> vmin, vmax;
    std::vector<int> vcount;
    void NoteVertexValue(int mat, float v)
    {
        if ((int)vcount.size() <= mat)
        {
            vmin.resize(mat + 1, 1e30f); vmax.resize(mat + 1, -1e30f); vcount.resize(mat + 1, 0);
        }
        if (v < vmin[mat]) vmin[mat] = v;
        if (v > vmax[mat]) vmax[mat] = v;
        vcount[mat]++;
    }

    int Add(const RtMaterial& m, int uvChannel, Texmap* vmap)
    {
        out.push_back(m);
        channel.push_back(uvChannel);
        vertexMap.push_back(vmap);
        return (int)out.size() - 1;
    }

    // Copies a Bitmap Texture's image (full resolution) into a texture.
    int TextureFromBitmapTex(Texmap* tex)
    {
        Bitmap* bm = static_cast<BitmapTex*>(tex)->GetBitmap(t);
        if (!bm) return -1;
        int w = bm->Width(), h = bm->Height();
        if (w <= 0 || h <= 0) return -1;

        std::vector<unsigned int> img((size_t)w * h);
        std::vector<BMM_Color_64> row(w);
        for (int y = 0; y < h; y++)
        {
            bm->GetPixels(0, y, w, &row[0]);
            unsigned int* dst = &img[(size_t)y * w];
            for (int x = 0; x < w; x++)
            {
                unsigned int r = row[x].r >> 8, g = row[x].g >> 8, b = row[x].b >> 8, a = row[x].a >> 8;
                dst[x] = r | (g << 8) | (b << 16) | (a << 24);
            }
        }
        int flags = tex->GetTextureTiling() & (U_WRAP | V_WRAP | U_MIRROR | V_MIRROR);
        return data.AddTexture(&img[0], w, h, flags);
    }

    // Evaluates any 2D map over UV [0,1] into a bakeSize x bakeSize
    // texture. The map's own tiling/offset is included in the image.
    static bool Eval2D(Texmap* tex, MapContext& sc, int x, int y, int n, unsigned int& out)
    {
        Point3 uvw((x + 0.5f) / n, 1.0f - (y + 0.5f) / n, 0.0f);
        sc.SetAllUVW(uvw);
        sc.SetPoint(uvw, Point3(0.0f, 0.0f, 1.0f), Point3(0.0f, 0.0f, -1.0f));
        sc.SetScreen(uvw.x, uvw.y, x, y);
        AColor c;
        if (!SafeEvalColor(tex, sc, c)) return false;
        out = PackColor(c);
        return true;
    }

    int Bake2D(Texmap* tex)
    {
        const int n = bakeSize;
        MapContext sc(t, worldToCam);
        sc.SetFilterSize(1.0f / n, 1e-3f);

        // Reuse the previous bake if the map still gives the same texels.
        std::map<Texmap*, Baked2D>::iterator it = g2DCache.find(tex);
        if (it != g2DCache.end() && it->second.n == n)
        {
            std::vector<int> xs, ys;
            CheckPoints(n, n, xs, ys);
            bool same = true;
            for (size_t i = 0; i < xs.size() && same; i++)
            {
                unsigned int v;
                same = Eval2D(tex, sc, xs[i], ys[i], n, v) && v == it->second.img[(size_t)ys[i] * n + xs[i]];
            }
            if (same)
            {
                GrLog(_T("    (reused cached bake)"));
                return data.AddTexture(&it->second.img[0], n, n, U_WRAP | V_WRAP);
            }
        }

        std::vector<unsigned int> img((size_t)n * n);
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                if (!Eval2D(tex, sc, x, y, n, img[(size_t)y * n + x])) { failedMaps++; return -1; }

        if (g2DCache.size() >= 32) g2DCache.clear();
        Baked2D& b = g2DCache[tex];
        b.n = n;
        b.img = img;
        return data.AddTexture(&img[0], n, n, U_WRAP | V_WRAP);
    }

    //-----------------------------------------------------------------
    // Procedural maps evaluated on the GPU. A map tree is compiled into
    // a program of RtProcOps; maps we can't run natively become baked
    // images inside it (2D) or make the whole tree fall back (3D).
    //-----------------------------------------------------------------
    struct ProcCompile
    {
        std::vector<RtProcOp> ops;
        int  channel;     // UV channel used, -1 = none yet
        bool approx;      // not checked against Max (noise, or needs the render context)
        TSTR note;        // why, for the log
        float unit;       // world length of one map unit, for bump
        TSTR why;         // reason when compiling fails
    };
    struct ProcEntry { int first, count; float unit; };
    std::map<Texmap*, ProcEntry> byProc;
    float curIor;     // IOR of the material being converted (Falloff Fresnel)
    std::set<Texmap*> procFailed;

    static void InitOp(RtProcOp& o)
    {
        memset(&o, 0, sizeof(o));
        o.a = o.b = o.c = o.tex = -1;
        o.m[0] = o.m[5] = o.m[10] = 1.0f;
        o.alpha = 1.0f;
    }

    // Measures a map's coordinate generator as an affine transform from
    // (x, y, z) - object/world point or UVW - to its map coordinates.
    bool ProbeCoords(Texmap* tex, bool xyz, float* m)
    {
        MapContext sc(t, worldToCam);
        Matrix3 ident(1);
        sc.SetObject(NULL, ident, Box3(Point3(-1, -1, -1), Point3(1, 1, 1)));
        sc.SetFilterSize(1e-4f, 1e-4f);
        const Point3 pts[5] = { Point3(0, 0, 0), Point3(1, 0, 0), Point3(0, 1, 0), Point3(0, 0, 1),
                                Point3(0.37f, 0.71f, 0.13f) };
        Point3 out[5];
        for (int i = 0; i < 5; i++)
        {
            sc.SetAllUVW(pts[i]);
            sc.SetPoint(pts[i], Point3(0, 0, 1), Point3(0, 0, -1));
            try
            {
                if (xyz)
                {
                    XYZGen* g = tex->GetTheXYZGen();
                    if (!g) return false;
                    Point3 p, dp;
                    g->GetXYZ(sc, p, dp);
                    out[i] = p;
                }
                else
                {
                    UVGen* g = tex->GetTheUVGen();
                    if (!g) return false;
                    Point2 uv, duv;
                    g->GetUV(sc, uv, duv);
                    out[i] = Point3(uv.x, uv.y, 0.0f);
                }
            }
            catch (...) { return false; }
        }
        for (int r = 0; r < 3; r++)
        {
            m[r * 4 + 0] = out[1][r] - out[0][r];
            m[r * 4 + 1] = out[2][r] - out[0][r];
            m[r * 4 + 2] = out[3][r] - out[0][r];
            m[r * 4 + 3] = out[0][r];
        }
        RtVec3 q = rtXform(m, rtV(pts[4].x, pts[4].y, pts[4].z));
        Point3 d = Point3(q.x, q.y, q.z) - out[4];
        return Length(d) <= 1e-3f * (1.0f + Length(out[4]));   // must be affine
    }

    bool UseChannel(ProcCompile& pc, int ch)
    {
        if (pc.channel < 0) pc.channel = ch;
        if (pc.channel != ch) { pc.why = _T("its maps use different UV channels"); return false; }
        return true;
    }

    // 2D maps (UVGen): explicit channel or planar from object/world XYZ.
    bool Coords2D(ProcCompile& pc, Texmap* tex, RtProcOp& o)
    {
        switch (tex->GetUVWSource())
        {
        case UVWSRC_EXPLICIT: o.coord = RT_PC_UV; if (!UseChannel(pc, tex->GetMapChannel())) return false; break;
        case UVWSRC_OBJXYZ:   o.coord = RT_PC_OBJECT; break;
        case UVWSRC_WORLDXYZ: o.coord = RT_PC_WORLD; break;
        default: pc.why = _T("unsupported UVW source"); return false;
        }
        if (!ProbeCoords(tex, false, o.m)) { pc.why = _T("non-linear coordinates (UV noise?)"); return false; }
        int tf = tex->GetTextureTiling();
        o.tile = ((tf & U_WRAP) ? 1 : 0) | ((tf & V_WRAP) ? 2 : 0) | ((tf & U_MIRROR) ? 4 : 0) | ((tf & V_MIRROR) ? 8 : 0);
        return true;
    }

    // 3D maps (XYZGen): object XYZ, world XYZ or a UVW channel.
    bool Coords3D(ProcCompile& pc, Texmap* tex, RtProcOp& o)
    {
        XYZGen* g = tex->GetTheXYZGen();
        if (!g || !g->IsStdXYZGen()) { pc.why = _T("no standard XYZ coordinates"); return false; }
        switch (static_cast<StdXYZGen*>(g)->GetCoordSystem())
        {
        case XYZ_COORDS:       o.coord = RT_PC_OBJECT; break;
        case XYZ_WORLD_COORDS: o.coord = RT_PC_WORLD; break;
        case UVW_COORDS:       o.coord = RT_PC_UV; if (!UseChannel(pc, tex->GetMapChannel())) return false; break;
        default: pc.why = _T("vertex colour coordinates"); return false;
        }
        if (!ProbeCoords(tex, true, o.m)) { pc.why = _T("non-linear coordinates"); return false; }
        return true;
    }

    void ConstOp(ProcCompile& pc, int reg, const Color& c)
    {
        RtProcOp o;
        InitOp(o);
        o.op = RT_OP_CONST;
        o.dst = reg;
        o.col = rtV(c.r, c.g, c.b);
        pc.ops.push_back(o);
    }

    // A colour input of a map: its sub-map if present and on, else its colour.
    bool Input(ProcCompile& pc, Texmap* owner, const TCHAR* colName, const TCHAR* mapName, const TCHAR* onName,
               int reg, int depth)
    {
        Texmap* sub = PbTexmap(owner, mapName, t);
        if (sub && PbInt(owner, onName, t, 1)) return Node(pc, sub, reg, depth + 1);
        ConstOp(pc, reg, PbColor(owner, colName, t, Color(0, 0, 0)));
        return true;
    }

    // Texture index of a Bitmap map (full resolution), cached.
    int BitmapIndex(Texmap* tex)
    {
        std::map<Texmap*, int>::iterator it = byTex.find(tex);
        if (it != byTex.end()) return it->second;
        PrepareTexmap(tex, t);
        int ti = TextureFromBitmapTex(tex);
        byTex[tex] = ti;
        return ti;
    }

    // Compiles one map; its result goes to register 'reg'. Inputs use
    // registers above it, so finished siblings are never overwritten.
    bool Node(ProcCompile& pc, Texmap* tex, int reg, int depth)
    {
        if (depth > 6 || reg + 4 > RT_PROC_REGS) { pc.why = _T("map tree too deep"); return false; }
        Class_ID id = tex->ClassID();
        TSTR cls;
        tex->GetClassName(cls);
        RtProcOp o;
        InitOp(o);
        o.dst = reg;

        if (id == Class_ID(BMTEX_CLASS_ID, 0))
        {
            if (tex->GetUVWSource() != UVWSRC_EXPLICIT || !UseChannel(pc, tex->GetMapChannel()))
            {
                if (pc.why.Length() == 0) pc.why = _T("bitmap with planar coordinates");
                return false;
            }
            o.op = RT_OP_BITMAP;
            o.tex = BitmapIndex(tex);
            if (o.tex < 0) { pc.why = _T("bitmap could not be loaded"); return false; }
            o.coord = RT_PC_UV;
            Matrix3 uvt;
            tex->GetUVTransform(uvt);
            o.m[0] = uvt.GetRow(0).x; o.m[1] = uvt.GetRow(1).x; o.m[2] = 0.0f; o.m[3] = uvt.GetRow(3).x;
            o.m[4] = uvt.GetRow(0).y; o.m[5] = uvt.GetRow(1).y; o.m[6] = 0.0f; o.m[7] = uvt.GetRow(3).y;
        }
        else if (id == Class_ID(CHECKER_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2Enabled"), reg + 2, depth)) return false;
            if (!Coords2D(pc, tex, o)) return false;
            o.op = RT_OP_CHECKER; o.a = reg + 1; o.b = reg + 2;
        }
        else if (id == Class_ID(NOISE_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2Enabled"), reg + 2, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            float size = PbFloat(tex, _T("size"), t, 25.0f);
            if (size < 1e-4f) size = 1e-4f;
            for (int k = 0; k < 12; k++) o.m[k] /= size;
            o.op = RT_OP_NOISE; o.a = reg + 1; o.b = reg + 2;
            o.flags = PbInt(tex, _T("type"), t, 0);
            o.p[0] = PbFloat(tex, _T("levels"), t, 3.0f);
            o.p[1] = PbFloat(tex, _T("phase"), t, 0.0f);
            o.p[2] = PbFloat(tex, _T("thresholdLow"), t, 0.0f);
            o.p[3] = PbFloat(tex, _T("thresholdHigh"), t, 1.0f);
            pc.approx = true;
            pc.note = _T("noise: same look as Max, not identical");
        }
        else if (id == Class_ID(GRADIENT_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2Enabled"), reg + 2, depth)) return false;
            if (!Input(pc, tex, _T("color3"), _T("map3"), _T("map3Enabled"), reg + 3, depth)) return false;
            if (!Coords2D(pc, tex, o)) return false;
            o.op = RT_OP_GRADIENT; o.a = reg + 1; o.b = reg + 2; o.c = reg + 3;
            o.flags = PbInt(tex, _T("gradientType"), t, 0);
            o.p[0] = PbFloat(tex, _T("color2Pos"), t, 0.5f);
            o.p[1] = PbFloat(tex, _T("noiseAmount"), t, 0.0f);
            float ns = PbFloat(tex, _T("noiseSize"), t, 1.0f);
            o.p[2] = ns > 1e-4f ? 1.0f / ns : 1.0f;
            o.p[3] = PbFloat(tex, _T("noisePhase"), t, 0.0f);
            o.p[4] = PbFloat(tex, _T("noiseLevels"), t, 4.0f);
            o.p[5] = PbInt(tex, _T("noiseType"), t, 0) == 1 ? 1.0f : 0.0f;
            if (o.p[1] != 0.0f) { pc.approx = true; pc.note = _T("gradient noise: same look as Max, not identical"); }
        }
        else if (id == Class_ID(MIX_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2Enabled"), reg + 2, depth)) return false;
            Texmap* mask = PbTexmap(tex, _T("mask"), t);
            if (mask && PbInt(tex, _T("maskEnabled"), t, 1))
            {
                if (!Node(pc, mask, reg + 3, depth + 1)) return false;
                o.c = reg + 3;
            }
            o.op = RT_OP_MIX; o.a = reg + 1; o.b = reg + 2;
            o.p[0] = PbFloat(tex, _T("mixAmount"), t, 0.0f);
            o.flags = PbInt(tex, _T("useCurve"), t, 0) ? 1 : 0;
            o.p[1] = PbFloat(tex, _T("lower"), t, 0.3f);
            o.p[2] = PbFloat(tex, _T("upper"), t, 0.7f);
        }
        else if (_tcsicmp(cls.data(), _T("Falloff")) == 0)
        {
            int type = PbInt(tex, _T("type"), t, 1), dir = PbInt(tex, _T("direction"), t, 0);
            if (type > 2 || dir != 0) { pc.why = _T("this Falloff type/direction is not supported yet"); return false; }
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1On"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2On"), reg + 2, depth)) return false;
            o.op = RT_OP_FALLOFF; o.a = reg + 1; o.b = reg + 2;
            o.flags = type;
            // Fresnel: the map's own IOR if overridden, else the material's.
            bool own = PbInt(tex, _T("mtlIOROverride"), t, 0) != 0;
            o.p[0] = own ? PbFloat(tex, _T("ior"), t, 1.6f) : curIor;
            if (type == 2)
            {
                // Max can't evaluate this outside a render (no material IOR there).
                pc.approx = true;
                pc.note.printf(_T("Fresnel, IOR %.2f%s"), o.p[0], own ? _T("") : _T(" from the material"));
            }
        }
        else if (id == Class_ID(MARBLE_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2Enabled"), reg + 2, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            float size = PbFloat(tex, _T("size"), t, 70.0f);
            if (size == 0.0f) size = 1e-4f;
            for (int k = 0; k < 12; k++) o.m[k] *= 500.0f / size;
            o.op = RT_OP_MARBLE; o.a = reg + 1; o.b = reg + 2;
            o.p[0] = PbFloat(tex, _T("width"), t, 0.025f);
            pc.approx = true;
            pc.note = _T("marble: same look as Max, not identical");
        }
        else if (id == Class_ID(WOOD_CLASS_ID, 0) || id == Class_ID(DENT_CLASS_ID, 0))
        {
            bool wood = (id == Class_ID(WOOD_CLASS_ID, 0)) != 0;
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2Enabled"), reg + 2, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            pc.approx = true;
            pc.note = wood ? _T("wood: same look as Max, not identical") : _T("dent: same look as Max, not identical");
            o.a = reg + 1; o.b = reg + 2;
            if (wood)
            {
                o.op = RT_OP_WOOD;
                float size = PbFloat(tex, _T("thickness"), t, 7.0f);
                o.p[0] = size == 0.0f ? 1e-4f : size;
                o.p[1] = PbFloat(tex, _T("radialNoise"), t, 1.0f);
                o.p[2] = PbFloat(tex, _T("axialNoise"), t, 1.0f);
            }
            else
            {
                o.op = RT_OP_DENT;
                float size = PbFloat(tex, _T("size"), t, 200.0f);
                if (size == 0.0f) size = 1e-4f;
                for (int k = 0; k < 12; k++) o.m[k] *= 50.0f / size;
                o.p[0] = PbFloat(tex, _T("strength"), t, 20.0f);
                o.flags = PbInt(tex, _T("iterations"), t, 2);
            }
        }
        else if (_tcsicmp(cls.data(), _T("Smoke")) == 0)
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1On"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2On"), reg + 2, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            float size = PbFloat(tex, _T("size"), t, 40.0f);
            if (size < 1e-4f) size = 1e-4f;
            for (int k = 0; k < 12; k++) o.m[k] /= size;
            o.op = RT_OP_SMOKE; o.a = reg + 1; o.b = reg + 2;
            o.flags = PbInt(tex, _T("iterations"), t, 5);
            o.p[0] = PbFloat(tex, _T("exponent"), t, 1.5f);
            o.p[1] = PbFloat(tex, _T("phase"), t, 0.0f);
            pc.approx = true;
            pc.note = _T("smoke: approximation of Max's");
        }
        else if (_tcsicmp(cls.data(), _T("Cellular")) == 0)
        {
            if (!Input(pc, tex, _T("cellColor"), _T("cellMap"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("divColor1"), _T("divMap1"), _T("map2Enabled"), reg + 2, depth)) return false;
            if (!Input(pc, tex, _T("divColor2"), _T("divMap2"), _T("map3Enabled"), reg + 3, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            float size = PbFloat(tex, _T("size"), t, 5.0f);
            if (size < 1e-4f) size = 1e-4f;
            for (int k = 0; k < 12; k++) o.m[k] /= size;
            o.op = RT_OP_CELLULAR; o.a = reg + 1; o.b = reg + 2; o.c = reg + 3;
            o.p[0] = PbFloat(tex, _T("spread"), t, 0.5f);
            o.p[1] = PbFloat(tex, _T("lowThresh"), t, 0.0f);
            o.p[2] = PbFloat(tex, _T("midThresh"), t, 0.5f);
            o.p[3] = PbFloat(tex, _T("highThresh"), t, 1.0f);
            o.p[4] = PbFloat(tex, _T("variation"), t, 0.0f) * 0.01f;
            o.flags = PbInt(tex, _T("type"), t, 0);      // 0 circular, 1 chips
            pc.approx = true;
            pc.note = _T("cellular: approximation of Max's");
        }
        else if (!Is3DMap(tex))
        {
            // Another 2D map: bake it into an image, used as a bitmap.
            if (!UseChannel(pc, tex->GetMapChannel())) return false;
            std::map<Texmap*, int>::iterator it = byTex.find(tex);
            int ti;
            if (it != byTex.end()) ti = it->second;
            else { PrepareTexmap(tex, t); ti = Bake2D(tex); byTex[tex] = ti; }
            if (ti < 0) { pc.why = TSTR(_T("could not bake ")) + cls; return false; }
            o.op = RT_OP_BITMAP; o.tex = ti; o.coord = RT_PC_UV;
        }
        else
        {
            pc.why = TSTR(_T("3D map type not supported on the GPU yet: ")) + cls;
            return false;
        }
        if (o.coord != RT_PC_UV && pc.unit <= 0.0f)
        {
            // World length of one map unit (for bump), from the transform's scale.
            float s = 0.0f;
            for (int r = 0; r < 3; r++)
                s += sqrtf(o.m[r * 4] * o.m[r * 4] + o.m[r * 4 + 1] * o.m[r * 4 + 1] + o.m[r * 4 + 2] * o.m[r * 4 + 2]);
            pc.unit = s > 0.0f ? 3.0f / s : 0.0f;
        }
        pc.ops.push_back(o);
        return true;
    }

    // Compares the compiled program (run on the CPU) with Max's own
    // evaluation at 64 points. Returns the number of points that differ.
    int ValidateProc(Texmap* tex, const ProcCompile& pc)
    {
        // A stand-in triangle: UVs = (x, y) of a unit triangle, no object transform.
        RtTri tri; memset(&tri, 0, sizeof(tri));
        tri.e1 = rtV(1, 0, 0); tri.e2 = rtV(0, 1, 0);
        RtTriUV tuv; memset(&tuv, 0, sizeof(tuv));
        tuv.u1 = 1.0f; tuv.v2 = 1.0f;
        RtTriShade sh; memset(&sh, 0, sizeof(sh));
        sh.object = -1;
        RtScene s = data.View();
        s.tris = &tri; s.uvs = &tuv; s.shade = &sh; s.numTris = 1;
        s.procOps = &pc.ops[0]; s.numProcOps = (int)pc.ops.size();
        s.objects = NULL; s.numObjects = 0;

        MapContext sc(t, worldToCam);
        Matrix3 ident(1);
        sc.SetObject(NULL, ident, Box3(Point3(-1, -1, -1), Point3(1, 1, 1)));
        sc.SetFilterSize(1e-4f, 1e-4f);
        int bad = 0;
        for (int i = 0; i < 64; i++)
        {
            float u = ((i % 8) + 0.31f) / 8.0f * 1.6f - 0.3f;
            float v = ((i / 8) + 0.67f) / 8.0f * 1.6f - 0.3f;
            Point3 p(u * 37.0f, v * 23.0f, (i % 5) * 7.0f - 11.0f);
            float ang = i * 0.37f;
            Point3 n = Normalize(Point3(sinf(ang) * 0.8f, cosf(ang * 1.3f) * 0.5f, 1.0f));
            Point3 vw = Normalize(Point3(0.2f * cosf(ang), -0.3f * sinf(ang), 1.0f));   // towards the viewer
            sc.SetAllUVW(Point3(u, v, 0.0f));
            sc.SetPoint(p, n, -vw);
            AColor mc;
            if (!SafeEvalColor(tex, sc, mc)) return 64;
            RtSurface sf;
            memset(&sf, 0, sizeof(sf));
            sf.u = u; sf.v = v; sf.invCos = 1.0f;
            sf.P = rtV(p.x, p.y, p.z); sf.N = rtV(n.x, n.y, n.z); sf.V = rtV(vw.x, vw.y, vw.z);
            RtVec3 c; float a;
            if (!rtEvalProc(s, 0, (int)pc.ops.size(), sf, c, a)) return 64;
            float d = fabsf(c.x - mc.r) + fabsf(c.y - mc.g) + fabsf(c.z - mc.b);
            if (d > 0.15f)
            {
                if (bad < 6)
                    GrLog(_T("      check uv %.2f %.2f, N.V %.3f: Max %.3f %.3f %.3f, GPU %.3f %.3f %.3f"),
                          u, v, DotProd(n, vw), mc.r, mc.g, mc.b, c.x, c.y, c.z);
                bad++;
            }
        }
        return bad;
    }

    // Turns a map into a GPU procedural slot. False: use the old path.
    bool ProcSlot(Texmap* tex, float amount, RtMapSlot& slot, int& uvChannel)
    {
        if (procFailed.count(tex)) return false;
        std::map<Texmap*, ProcEntry>::iterator it = byProc.find(tex);
        if (it == byProc.end())
        {
            ProcCompile pc;
            pc.channel = uvChannel;
            pc.approx = false;
            pc.unit = 0.0f;
            PrepareTexmap(tex, t);
            if (!Node(pc, tex, 0, 0))
            {
                GrLog(_T("    map %s: not on the GPU (%s)"), Describe(tex).data(), pc.why.data());
                procFailed.insert(tex);
                return false;
            }
            if (!pc.approx)
            {
                int bad = ValidateProc(tex, pc);
                if (bad > 6)
                {
                    GrLog(_T("    map %s: GPU version differs from Max at %d of 64 test points, using the old path"),
                          Describe(tex).data(), bad);
                    procFailed.insert(tex);
                    return false;
                }
            }
            ProcEntry e;
            e.first = (int)data.procOps.size();
            e.count = (int)pc.ops.size();
            e.unit = pc.unit;
            data.procOps.insert(data.procOps.end(), pc.ops.begin(), pc.ops.end());
            byProc[tex] = e;
            if (uvChannel < 0) uvChannel = pc.channel;
            if (pc.approx)
                GrLog(_T("    map %s: on the GPU, %d ops (%s)"), Describe(tex).data(), e.count, pc.note.data());
            else
                GrLog(_T("    map %s: on the GPU, %d ops, matches Max"), Describe(tex).data(), e.count);
            it = byProc.find(tex);
        }
        else if (uvChannel < 0)
        {
            // Reuse; the channel was checked when compiled.
        }
        slot.tex = -1;
        slot.proc = it->second.first;
        slot.procLen = it->second.count;
        slot.procUnit = it->second.unit;
        slot.amount = amount;
        return true;
    }

    // Turns a map into a texture slot. 3D maps (object/world XYZ) can't
    // be baked into UV space; they return SLOT_3D.
    SlotResult Slot(Texmap* tex, float amount, RtMapSlot& slot, int& uvChannel)
    {
        if (!tex) return SLOT_NONE;
        // Procedural maps run on the GPU when every map in the tree can.
        if (tex->ClassID() != Class_ID(BMTEX_CLASS_ID, 0) && ProcSlot(tex, amount, slot, uvChannel))
            return SLOT_TEXTURE;
        if (Is3DMap(tex))
        {
            GrLog(_T("    map %s: 3D map, evaluated at vertices"), Describe(tex).data());
            return SLOT_3D;
        }

        std::map<Texmap*, int>::iterator it = byTex.find(tex);
        int ti;
        if (it != byTex.end())
            ti = it->second;
        else
        {
            PrepareTexmap(tex, t);
            bool isBitmap = (tex->ClassID() == Class_ID(BMTEX_CLASS_ID, 0)) != 0;
            ti = isBitmap ? TextureFromBitmapTex(tex) : Bake2D(tex);
            byTex[tex] = ti;
            if (ti >= 0)
                GrLog(_T("    map %s: %s %dx%d, %d mips"), Describe(tex).data(),
                      isBitmap ? _T("bitmap") : _T("baked"),
                      data.textures[ti].width, data.textures[ti].height, data.textures[ti].levels);
            else
                GrLog(_T("    map %s: FAILED (no image / could not evaluate)"), Describe(tex).data());
        }
        if (ti < 0) return SLOT_NONE;

        slot.tex = ti;
        slot.amount = amount;
        if (tex->ClassID() == Class_ID(BMTEX_CLASS_ID, 0))
        {
            // Bitmaps keep full resolution; apply the map's UV transform here.
            Matrix3 uvt;
            tex->GetUVTransform(uvt);
            slot.uvm[0] = uvt.GetRow(0).x; slot.uvm[1] = uvt.GetRow(0).y;
            slot.uvm[2] = uvt.GetRow(1).x; slot.uvm[3] = uvt.GetRow(1).y;
            slot.uvm[4] = uvt.GetRow(3).x; slot.uvm[5] = uvt.GetRow(3).y;
        }
        if (uvChannel < 0)
            uvChannel = tex->GetMapChannel();
        return SLOT_TEXTURE;
    }

    int FromWireColor(DWORD wire)
    {
        std::map<DWORD, int>::iterator it = byWire.find(wire);
        if (it != byWire.end()) return it->second;
        RtMaterial m;
        InitMaterial(m);
        m.diffuse = rtV(GetRValue(wire) / 255.0f, GetGValue(wire) / 255.0f, GetBValue(wire) / 255.0f);
        int id = Add(m, -1, NULL);
        byWire[wire] = id;
        return id;
    }

    int FromMtl(Mtl* mtl)
    {
        std::map<Mtl*, int>::iterator it = byMtl.find(mtl);
        if (it != byMtl.end()) return it->second;

        Interval valid = FOREVER;
        mtl->Update(t, valid);

        RtMaterial m;
        InitMaterial(m);
        Color diffuse = mtl->GetDiffuse();
        float shin = mtl->GetShininess();        // glossiness, 0..1
        Color si = mtl->GetSelfIllumColor();
        if (si.r + si.g + si.b <= 0.0f)
            si = diffuse * mtl->GetSelfIllum();

        m.diffuse   = ToRt(diffuse);
        m.specular  = ToRt(mtl->GetSpecular());
        m.specLevel = mtl->GetShinStr();
        m.selfIllum = ToRt(si);
        m.specExp   = powf(2.0f, 1.0f + 10.0f * shin);
        m.opacity   = 1.0f - mtl->GetXParency();

        int uvChannel = -1;
        Texmap* vmap = NULL;
        GrLog(_T("  material %s"), Describe(mtl).data());
        curIor = 1.5f;
        if (mtl->ClassID() == Class_ID(DMTL_CLASS_ID, 0))
            curIor = static_cast<StdMat2*>(mtl)->GetIOR(t);
        else if (mtl->ClassID() == VRAYMTL_ID)
            curIor = PbFloat(mtl, _T("refraction_ior"), t, 1.6f);
        else if (mtl->ClassID() == GPUPBR_CLASS_ID && mtl->GetParamBlock(0))
            curIor = PbFloat(mtl, _T("ior"), t, 1.5f);

        if (mtl->ClassID() == GPUPBR_CLASS_ID && mtl->GetParamBlock(0))
        {
            // GPU PBR Material: read its parameter block directly.
            IParamBlock2* pb = mtl->GetParamBlock(0);
            Interval iv = FOREVER;
            Color base, emit;
            float metal = 0.0f, rough = 0.5f, nstr = 1.0f, estr = 1.0f, op = 1.0f, trans = 0.0f, ior = 1.5f;
            BOOL flip = FALSE;
            pb->GetValue(pbr_base_color, t, base, iv);
            pb->GetValue(pbr_metallic, t, metal, iv);
            pb->GetValue(pbr_roughness, t, rough, iv);
            pb->GetValue(pbr_normal_strength, t, nstr, iv);
            pb->GetValue(pbr_normal_flipgreen, t, flip, iv);
            pb->GetValue(pbr_emission_color, t, emit, iv);
            pb->GetValue(pbr_emission_strength, t, estr, iv);
            pb->GetValue(pbr_opacity, t, op, iv);
            pb->GetValue(pbr_transmission, t, trans, iv);
            pb->GetValue(pbr_ior, t, ior, iv);

            m.model = RT_MODEL_PBR;
            m.diffuse = ToRt(base);
            m.specular = rtV(0.0f, 0.0f, 0.0f);
            m.specLevel = 0.0f;
            m.specExp = 0.0f;
            m.metallic = metal;
            m.roughness = rough;
            m.normalStrength = nstr;
            m.flipGreen = flip ? 1 : 0;
            m.selfIllum = ToRt(emit) * estr;
            m.emissionStrength = estr;
            m.opacity = op;
            m.transmission = trans;
            m.ior = ior;

            Texmap* tx;
            if ((tx = pb->GetTexmap(pbr_base_map, t)) != NULL)
            {
                if (Slot(tx, 1.0f, m.diffuseMap, uvChannel) == SLOT_3D)
                {
                    PrepareTexmap(tx, t);
                    vmap = tx;
                    m.vertexDiffuseAmt = 1.0f;
                }
            }
            if ((tx = pb->GetTexmap(pbr_metallic_map, t)) != NULL)  Slot(tx, 1.0f, m.metalMap, uvChannel);
            if ((tx = pb->GetTexmap(pbr_roughness_map, t)) != NULL) Slot(tx, 1.0f, m.roughMap, uvChannel);
            if ((tx = pb->GetTexmap(pbr_normal_map, t)) != NULL)    Slot(tx, 1.0f, m.normalMap, uvChannel);
            if ((tx = pb->GetTexmap(pbr_emission_map, t)) != NULL)  Slot(tx, 1.0f, m.emissionMap, uvChannel);
            if ((tx = pb->GetTexmap(pbr_opacity_map, t)) != NULL)   Slot(tx, 1.0f, m.opacityMap, uvChannel);

            GrLog(_T("    PBR: metallic %.2f, roughness %.2f, transmission %.2f, emission x%.2f, normal map %s"),
                  metal, rough, trans, estr, rtSlotOn(m.normalMap) ? _T("yes") : _T("no"));
        }
        else if (mtl->ClassID() == VRAYBLENDMTL_ID)
        {
            if (!FromBlend(mtl, m, uvChannel))
            {
                // No usable layers: behave like the base material.
                Mtl* base = PbMtl(mtl, _T("baseMtl"), t);
                int id = base ? FromMtl(base) : FromWireColor(0x808080);
                byMtl[mtl] = id;
                return id;
            }
        }
        else if (mtl->ClassID() == VRAYMTL_ID)
            FromVRayMtl(mtl, m, uvChannel, vmap);
        else if (mtl->ClassID() == VRAYLIGHTMTL_ID)
        {
            Color c = PbColor(mtl, _T("color"), t, Color(1, 1, 1));
            float mult = PbFloat(mtl, _T("multiplier"), t, 1.0f);
            m.diffuse = rtV(0.0f, 0.0f, 0.0f);
            m.specLevel = 0.0f;
            m.selfIllum = ToRt(c) * mult;
            m.emissionStrength = mult;
            Texmap* tx = PbTexmap(mtl, _T("texmap"), t);
            if (tx && PbInt(mtl, _T("texmap_on"), t, 1)) Slot(tx, 1.0f, m.emissionMap, uvChannel);
            tx = PbTexmap(mtl, _T("opacity_texmap"), t);
            if (tx && PbInt(mtl, _T("opacity_texmap_on"), t, 1)) Slot(tx, 1.0f, m.opacityMap, uvChannel);
            GrLog(_T("    V-Ray light material: colour x multiplier %.2f %.2f %.2f%s"),
                  m.selfIllum.x, m.selfIllum.y, m.selfIllum.z, rtSlotOn(m.emissionMap) ? _T(", texture") : _T(""));
        }
        else if (mtl->ClassID() == Class_ID(DMTL_CLASS_ID, 0))
        {
            StdMat2* sm = static_cast<StdMat2*>(mtl);
            Texmap* tex; float amt;

            if (GetSlot(sm, ID_DI, tex, amt))
            {
                if (Slot(tex, amt, m.diffuseMap, uvChannel) == SLOT_3D)
                {
                    PrepareTexmap(tex, t);
                    vmap = tex;
                    m.vertexDiffuseAmt = amt;
                }
            }
            if (GetSlot(sm, ID_OP, tex, amt))
                Slot(tex, amt, m.opacityMap, uvChannel);
            if (GetSlot(sm, ID_SS, tex, amt))
                Slot(tex, amt, m.specLevelMap, uvChannel);
            // Ray-traced reflection/refraction: Raytrace, Reflect/Refract
            // and Flat Mirror maps.
            if (GetSlot(sm, ID_RL, tex, amt) && IsRayMap(tex))
                m.reflectAmt = amt;
            if (GetSlot(sm, ID_RR, tex, amt) && IsRayMap(tex))
            {
                m.refractAmt = amt;
                m.ior = sm->GetIOR(t);
            }
            if (GetSlot(sm, ID_BU, tex, amt) && !NormalBump(tex, amt, m, uvChannel))
            {
                if (Slot(tex, 1.0f, m.bumpMap, uvChannel) == SLOT_TEXTURE)
                    m.bumpAmount = amt;
            }
        }

        GrLog(_T("    opacity %.2f, reflect %.2f, refract %.2f (IOR %.2f), bump %.2f, UV channel %d"),
              m.opacity, m.reflectAmt, m.refractAmt, m.ior, m.bumpAmount, uvChannel);
        int id = Add(m, uvChannel, vmap);
        byMtl[mtl] = id;
        return id;
    }

    // A bump slot holding a normal map (Max's Normal Bump or VRayNormalMap):
    // fills the normal map slot and returns true.
    bool NormalBump(Texmap* tex, float amt, RtMaterial& m, int& uvChannel)
    {
        if (!tex) return false;
        TSTR cls;
        tex->GetClassName(cls);
        bool maxNb = _tcsicmp(cls.data(), _T("Normal Bump")) == 0;
        if (!maxNb && tex->ClassID() != VRAYNORMALMAP_ID) return false;
        Texmap* nm = PbTexmap(tex, _T("normal_map"), t);
        float mult = maxNb ? PbFloat(tex, _T("mult_spin"), t, 1.0f) : 1.0f;
        if (maxNb && PbInt(tex, _T("map1on"), t, 1) == 0) nm = NULL;
        if (nm && Slot(nm, 1.0f, m.normalMap, uvChannel) == SLOT_TEXTURE)
        {
            m.normalStrength = mult * amt;
            m.flipGreen = (maxNb && PbInt(tex, _T("flipgreen"), t, 0)) ? 1 : 0;
            GrLog(_T("    normal map via %s: strength %.2f%s"), Describe(tex).data(), m.normalStrength,
                  m.flipGreen ? _T(", green flipped") : _T(""));
        }
        else
            GrLog(_T("    %s: no usable normal map"), Describe(tex).data());
        return true;
    }

    // A V-Ray map slot: the map if present and enabled, with its amount.
    Texmap* VRaySlot(Mtl* mtl, const TCHAR* base, float& amount)
    {
        TCHAR on[64], mul[64];
        _stprintf(on, _T("%s_on"), base);
        _stprintf(mul, _T("%s_multiplier"), base);
        Texmap* tx = PbTexmap(mtl, base, t);
        if (!tx || !PbInt(mtl, on, t, 1)) return NULL;
        amount = PbPercent(mtl, mul, t, 1.0f);
        return tx;
    }

    // VRayMtl: reflection layer (coloured, optional Fresnel) over
    // refraction over diffuse, mapped to the GPU's V-Ray model.
    void FromVRayMtl(Mtl* mtl, RtMaterial& m, int& uvChannel, Texmap*& vmap)
    {
        m.model = RT_MODEL_VRAY;
        m.diffuse    = ToRt(PbColor(mtl, _T("diffuse"), t, Color(0.5f, 0.5f, 0.5f)));
        m.reflColor  = ToRt(PbColor(mtl, _T("reflection"), t, Color(0, 0, 0)));
        m.refrColor  = ToRt(PbColor(mtl, _T("refraction"), t, Color(0, 0, 0)));
        m.reflGloss  = PbFloat(mtl, _T("reflection_glossiness"), t, 1.0f);
        m.refrGloss  = PbFloat(mtl, _T("refraction_glossiness"), t, 1.0f);
        m.fresnel    = PbInt(mtl, _T("reflection_fresnel"), t, 0);
        m.ior        = PbFloat(mtl, _T("refraction_ior"), t, 1.6f);
        m.reflIor    = PbInt(mtl, _T("reflection_lockIOR"), t, 1) ? m.ior : PbFloat(mtl, _T("reflection_ior"), t, 1.6f);
        m.specular   = rtV(0.0f, 0.0f, 0.0f);
        m.specLevel  = 0.0f;
        m.specExp    = 0.0f;
        m.selfIllum  = rtV(0.0f, 0.0f, 0.0f);
        m.opacity    = 1.0f;

        // Refraction fog: approximated as a tint per pass into the object.
        Color fog = PbColor(mtl, _T("refraction_fogColor"), t, Color(1, 1, 1));
        float fogMult = PbFloat(mtl, _T("refraction_fogMult"), t, 1.0f);
        m.fogColor = rtV(powf(fog.r, fogMult), powf(fog.g, fogMult), powf(fog.b, fogMult));

        float amt;
        Texmap* tx;
        if ((tx = VRaySlot(mtl, _T("texmap_diffuse"), amt)) != NULL)
        {
            if (Slot(tx, amt, m.diffuseMap, uvChannel) == SLOT_3D)
            {
                PrepareTexmap(tx, t);
                vmap = tx;
                m.vertexDiffuseAmt = amt;
            }
        }
        if ((tx = VRaySlot(mtl, _T("texmap_reflection"), amt)) != NULL)            Slot(tx, amt, m.reflMap, uvChannel);
        if ((tx = VRaySlot(mtl, _T("texmap_refraction"), amt)) != NULL)            Slot(tx, amt, m.refrMap, uvChannel);
        if ((tx = VRaySlot(mtl, _T("texmap_reflectionGlossiness"), amt)) != NULL)  Slot(tx, amt, m.roughMap, uvChannel);
        if ((tx = VRaySlot(mtl, _T("texmap_refractionGlossiness"), amt)) != NULL)  Slot(tx, amt, m.refrGlossMap, uvChannel);
        if ((tx = VRaySlot(mtl, _T("texmap_opacity"), amt)) != NULL)               Slot(tx, amt, m.opacityMap, uvChannel);
        if ((tx = VRaySlot(mtl, _T("texmap_bump"), amt)) != NULL && !NormalBump(tx, amt, m, uvChannel))
        {
            if (Slot(tx, 1.0f, m.bumpMap, uvChannel) == SLOT_TEXTURE)
                m.bumpAmount = amt;
        }

        // Shadows through glass only if "Affect shadows" is on, as in V-Ray.
        float tr = rtSlotOn(m.refrMap) ? 1.0f : rtMax3(m.refrColor);
        m.transmission = PbInt(mtl, _T("refraction_affectShadows"), t, 0) ? tr : 0.0f;
        m.metallic = 0.0f;

        GrLog(_T("    VRayMtl: diffuse %.2f %.2f %.2f, reflect %.2f %.2f %.2f gloss %.2f%s, refract %.2f %.2f %.2f gloss %.2f IOR %.2f%s"),
              m.diffuse.x, m.diffuse.y, m.diffuse.z, m.reflColor.x, m.reflColor.y, m.reflColor.z, m.reflGloss,
              m.fresnel ? _T(" Fresnel") : _T(""), m.refrColor.x, m.refrColor.y, m.refrColor.z, m.refrGloss, m.ior,
              m.transmission > 0.0f ? _T(", affects shadows") : _T(""));
        if (PbInt(mtl, _T("translucency_on"), t, 0))
            GrLog(_T("    (translucency is not supported yet, ignored)"));
    }

    // A layer of a blend: wrappers and multi-materials resolved, nested
    // blends reduced to their base.
    int BlendLayer(Mtl* sub)
    {
        for (int d = 0; sub && d < 8; d++)
        {
            if (sub->IsMultiMtl()) { sub = sub->NumSubMtls() > 0 ? sub->GetSubMtl(0) : NULL; continue; }
            if (sub->ClassID() == VRAYBLENDMTL_ID) { sub = PbMtl(sub, _T("baseMtl"), t); continue; }
            Mtl* inner = UnwrapVRay(sub);
            if (inner == sub) break;
            sub = inner;
        }
        return sub ? FromMtl(sub) : -1;
    }

    // VRayBlendMtl: base + up to 4 coats, one picked per sample.
    bool FromBlend(Mtl* mtl, RtMaterial& m, int& uvChannel)
    {
        Mtl* base = PbMtl(mtl, _T("baseMtl"), t);
        if (!base) return false;
        float keepIor = curIor;
        int baseId = BlendLayer(base);
        if (baseId < 0) return false;
        m.model = RT_MODEL_BLEND;
        m.blendSub[0] = baseId;
        m.blendCount = 0;
        uvChannel = channel[baseId];

        IParamBlock2* pb; ParamID idCoat, idBlend, idMap, idMul;
        bool hasCoat = PbFind(mtl, _T("coatMtl"), pb, idCoat);
        IParamBlock2* pbB = NULL; IParamBlock2* pbM = NULL; IParamBlock2* pbU = NULL;
        bool hasBlend = PbFind(mtl, _T("Blend"), pbB, idBlend);
        bool hasMap = PbFind(mtl, _T("texmap_blend"), pbM, idMap);
        bool hasMul = PbFind(mtl, _T("texmap_blend_multiplier"), pbU, idMul);
        int n = hasCoat ? pb->Count(idCoat) : 0;
        int used = 0;
        for (int i = 0; i < n; i++)
        {
            Mtl* coat = pb->GetMtl(idCoat, t, i);
            if (!coat) continue;
            if (used >= 4) { GrLog(_T("    (VRayBlendMtl: only 4 coats supported, coat %d ignored)"), i + 1); continue; }
            int cid = BlendLayer(coat);
            if (cid < 0) continue;
            Interval iv = FOREVER;
            Color bc(0.5f, 0.5f, 0.5f);
            if (hasBlend)
            {
                if (pbB->GetParameterType(idBlend) == TYPE_FRGBA_TAB)
                {
                    AColor ac; if (pbB->GetValue(idBlend, t, ac, iv, i)) bc = Color(ac.r, ac.g, ac.b);
                }
                else pbB->GetValue(idBlend, t, bc, iv, i);
            }
            m.blendSub[used + 1] = cid;
            m.blendW[used] = ToRt(bc);
            InitSlot(m.blendMap[used]);
            Texmap* bt = hasMap ? pbM->GetTexmap(idMap, t, i) : NULL;
            if (bt)
            {
                float mul = 100.0f;
                if (hasMul) pbU->GetValue(idMul, t, mul, iv, i);
                Slot(bt, mul * 0.01f, m.blendMap[used], uvChannel);
            }
            used++;
        }
        m.blendCount = used;
        curIor = keepIor;
        if (PbInt(mtl, _T("additiveMode"), t, 0))
            GrLog(_T("    (VRayBlendMtl additive mode rendered as normal blending)"));
        GrLog(_T("    VRayBlendMtl: base + %d coat(s), one layer picked per sample"), used);
        return true;
    }

    // V-Ray wrapper materials: render their base / front material.
    Mtl* UnwrapVRay(Mtl* mtl)
    {
        Class_ID id = mtl->ClassID();
        if (id == VRAYMTLWRAPPER_ID || id == VRAYOVERRIDEMTL_ID) return PbMtl(mtl, _T("baseMtl"), t);
        if (id == VRAY2SIDEDMTL_ID) return PbMtl(mtl, _T("frontMtl"), t);
        return mtl;
    }

    // An enabled map in a Standard material slot.
    bool GetSlot(StdMat2* sm, int stdID, Texmap*& tex, float& amt)
    {
        int ch = (int)sm->StdIDToChannel(stdID);
        if (ch < 0 || ch >= sm->NumSubTexmaps()) return false;
        tex = sm->GetSubTexmap(ch);
        if (!tex || !sm->MapEnabled(ch)) return false;
        amt = sm->GetTexmapAmt(ch, t);
        return true;
    }

    // Material for one face. Multi/Sub-Object picks by material ID
    // (modulo the number of sub-materials).
    int ForFace(Mtl* mtl, int matID, DWORD wire)
    {
        int depth = 0;
        while (mtl && depth++ < 8)
        {
            if (mtl->IsMultiMtl())
            {
                int n = mtl->NumSubMtls();
                mtl = n > 0 ? mtl->GetSubMtl(matID % n) : NULL;
                continue;
            }
            Mtl* inner = UnwrapVRay(mtl);
            if (inner == mtl) break;
            mtl = inner;
        }
        return mtl ? FromMtl(mtl) : FromWireColor(wire);
    }
};

//---------------------------------------------------------------------
// Geometry
//---------------------------------------------------------------------
static void ExportMesh(INode* node, Mesh& mesh, const Matrix3& tm, Mtl* mtl, DWORD wire,
                       MaterialTable& mats, RtSceneData& out, const Point3& camPosWorld)
{
    const int nv = mesh.getNumVerts();
    const int nf = mesh.getNumFaces();
    if (nv == 0 || nf == 0) return;

    std::vector<RtVec3> wv(nv);
    for (int i = 0; i < nv; i++)
        wv[i] = ToRt(mesh.verts[i] * tm);

    // World -> object transform, for object-space procedural maps.
    // (Max matrices are row-vector: p' = p * M.)
    int objIndex = (int)out.objects.size();
    {
        Matrix3 w2o = Inverse(tm);
        RtObject ob;
        for (int r = 0; r < 3; r++)
        {
            for (int c = 0; c < 3; c++) ob.w2o[r * 4 + c] = w2o.GetRow(c)[r];
            ob.w2o[r * 4 + 3] = w2o.GetRow(3)[r];
        }
        out.objects.push_back(ob);
    }

    // Unnormalised face normals (area weighted) and vertex -> face lists.
    std::vector<RtVec3> fn(nf);
    std::vector<int> vcount(nv + 1, 0);
    for (int f = 0; f < nf; f++)
    {
        Face& fc = mesh.faces[f];
        fn[f] = rtCross(wv[fc.v[1]] - wv[fc.v[0]], wv[fc.v[2]] - wv[fc.v[0]]);
        for (int k = 0; k < 3; k++) vcount[fc.v[k] + 1]++;
    }
    for (int i = 0; i < nv; i++) vcount[i + 1] += vcount[i];
    std::vector<int> vfaces(vcount[nv]);
    std::vector<int> fill(vcount.begin(), vcount.end() - 1);
    for (int f = 0; f < nf; f++)
        for (int k = 0; k < 3; k++)
            vfaces[fill[mesh.faces[f].v[k]]++] = f;

    // For 3D maps evaluated at the vertices.
    MapContext* sc = NULL;

    for (int f = 0; f < nf; f++)
    {
        Face& fc = mesh.faces[f];
        RtVec3 p0 = wv[fc.v[0]], p1 = wv[fc.v[1]], p2 = wv[fc.v[2]];
        RtVec3 e1 = p1 - p0, e2 = p2 - p0;
        if (rtLength(rtCross(e1, e2)) <= 0.0f) continue;   // degenerate

        RtTri tri;
        tri.v0 = p0; tri.e1 = e1; tri.e2 = e2;
        tri.material = mats.ForFace(mtl, fc.getMatID(), wire);

        // Texture coordinates from the material's map channel.
        RtTriUV uv;
        memset(&uv, 0, sizeof(uv));
        int ch = mats.channel[tri.material];
        if (ch >= 0 && mesh.mapSupport(ch) && mesh.mapFaces(ch) && mesh.mapVerts(ch))
        {
            const TVFace& tf = mesh.mapFaces(ch)[f];
            const UVVert* mv = mesh.mapVerts(ch);
            uv.u0 = mv[tf.t[0]].x; uv.v0 = mv[tf.t[0]].y;
            uv.u1 = mv[tf.t[1]].x; uv.v1 = mv[tf.t[1]].y;
            uv.u2 = mv[tf.t[2]].x; uv.v2 = mv[tf.t[2]].y;
        }

        RtVec3 n[3];
        DWORD sg = fc.smGroup;
        for (int k = 0; k < 3; k++)
        {
            if (sg == 0)
            {
                n[k] = fn[f];
            }
            else
            {
                int v = fc.v[k];
                RtVec3 sum = rtV(0.0f, 0.0f, 0.0f);
                for (int j = vcount[v]; j < vcount[v + 1]; j++)
                {
                    int g = vfaces[j];
                    if (g == f || (mesh.faces[g].smGroup & sg))
                        sum = sum + fn[g];
                }
                n[k] = sum;
            }
            n[k] = rtNormalize(n[k]);
        }
        RtTriShade sh;
        sh.n0 = n[0]; sh.n1 = n[1]; sh.n2 = n[2];
        sh.object = objIndex;

        // 3D procedural diffuse map: evaluate at the three corners.
        Texmap* vmap = mats.vertexMap[tri.material];
        if (vmap)
        {
            if (!sc)
            {
                sc = new MapContext(mats.t, mats.worldToCam);
                sc->SetObject(node, tm, mesh.getBoundingBox());
            }
            RtTriColor tc;
            RtVec3* outc[3] = { &tc.c0, &tc.c1, &tc.c2 };
            for (int k = 0; k < 3; k++)
            {
                Point3 pw = mesh.verts[fc.v[k]] * tm;
                for (int mc = 0; mc < mesh.getNumMaps() && mc < MapContext::kMaxChannels; mc++)
                {
                    if (!mesh.mapSupport(mc) || !mesh.mapFaces(mc)) continue;
                    sc->SetUVW(mc, mesh.mapVerts(mc)[mesh.mapFaces(mc)[f].t[k]]);
                }
                sc->SetPoint(pw, Point3(n[k].x, n[k].y, n[k].z), Normalize(pw - camPosWorld));
                AColor c(0.0f, 0.0f, 0.0f, 1.0f);
                if (!SafeEvalColor(vmap, *sc, c))
                {
                    mats.failedMaps++;
                    mats.vertexMap[tri.material] = NULL;
                    vmap = NULL;
                    break;
                }
                *outc[k] = rtV(c.r, c.g, c.b);
                float lum = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b;
                mats.NoteVertexValue(tri.material, lum);
            }
            if (vmap)
            {
                size_t idx = out.tris.size();
                if (out.colors.size() < idx)
                {
                    RtTriColor zero;
                    memset(&zero, 0, sizeof(zero));
                    out.colors.resize(idx, zero);
                }
                out.colors.push_back(tc);
            }
        }

        out.tris.push_back(tri);
        out.shade.push_back(sh);
        out.uvs.push_back(uv);
    }
    delete sc;
}

//---------------------------------------------------------------------
// Lights
//---------------------------------------------------------------------
static bool IsStandardLight(Object* obj)
{
    Class_ID id = obj->ClassID();
    return id == Class_ID(OMNI_LIGHT_CLASS_ID, 0) || id == Class_ID(SPOT_LIGHT_CLASS_ID, 0)
        || id == Class_ID(FSPOT_LIGHT_CLASS_ID, 0) || id == Class_ID(DIR_LIGHT_CLASS_ID, 0)
        || id == Class_ID(TDIR_LIGHT_CLASS_ID, 0);
}

// Returns false if the light contributes nothing (off, or ambient-only,
// in which case its colour is added to 'ambient').
static bool ConvertLight(const LightState& ls, const Matrix3& tm, RtLight& L, RtVec3& ambient)
{
    if (!ls.on) return false;
    RtVec3 color = ToRt(ls.color) * ls.intens;
    if (ls.type == AMBIENT_LGT || ls.ambientOnly)
    {
        ambient = ambient + color;
        return false;
    }

    memset(&L, 0, sizeof(L));
    L.color = color;
    L.pos = ToRt(tm.GetTrans());
    L.dir = rtNormalize(-ToRt(tm.GetRow(2)));
    L.overshoot = ls.overshoot ? 1 : 0;
    L.shadows = ls.shadow ? 1 : 0;
    L.useFarAtten = ls.useAtten ? 1 : 0;
    L.farStart = ls.attenStart;
    L.farEnd = ls.attenEnd;

    switch (ls.type)
    {
    case SPOT_LGT:
        L.type = RT_LIGHT_SPOT;
        L.hot  = cosf(0.5f * DegToRad(ls.hotsize));
        L.fall = cosf(0.5f * DegToRad(ls.fallsize));
        break;
    case DIRECT_LGT:
        L.type = RT_LIGHT_DIRECT;
        L.hot  = ls.hotsize;      // beam radius in world units
        L.fall = ls.fallsize;
        break;
    default:
        L.type = RT_LIGHT_OMNI;
        break;
    }
    return true;
}

// Soft shadows: photometric light shapes, or the Area Shadows settings
// of a standard light.
static void SetLightShape(Object* obj, const Matrix3& tm, TimeValue t, RtLight& L)
{
    L.shape = RT_SHAPE_POINT;
    L.ax = L.ay = rtV(0.0f, 0.0f, 0.0f);
    L.radius = 0.0f;
    RtVec3 X = rtNormalize(ToRt(tm.GetRow(0)));
    RtVec3 Y = rtNormalize(ToRt(tm.GetRow(1)));

    if (obj->IsSubClassOf(LIGHTSCAPE_LIGHT_CLASS))
    {
        LightscapeLight* ll = static_cast<LightscapeLight*>(obj);
        switch (ll->Type())
        {
        case LightscapeLight::TARGET_LINEAR_TYPE:
        case LightscapeLight::LINEAR_TYPE:
        case LightscapeLight::TARGET_CYLINDER_TYPE:
        case LightscapeLight::CYLINDER_TYPE:
            L.shape = RT_SHAPE_LINE;
            L.ax = X * (0.5f * ll->GetLength(t));
            break;
        case LightscapeLight::TARGET_AREA_TYPE:
        case LightscapeLight::AREA_TYPE:
            L.shape = RT_SHAPE_RECT;
            L.ax = X * (0.5f * ll->GetLength(t));
            L.ay = Y * (0.5f * ll->GetWidth(t));
            break;
        case LightscapeLight::TARGET_DISC_TYPE:
        case LightscapeLight::DISC_TYPE:
            L.shape = RT_SHAPE_DISC;
            L.radius = ll->GetRadius(t);
            L.ax = X; L.ay = Y;
            break;
        case LightscapeLight::TARGET_SPHERE_TYPE:
        case LightscapeLight::SPHERE_TYPE:
            L.shape = RT_SHAPE_SPHERE;
            L.radius = ll->GetRadius(t);
            break;
        default:
            break;
        }
        return;
    }

    if (IsStandardLight(obj))
    {
        ShadowType* st = static_cast<GenLight*>(obj)->GetShadowGenerator();
        if (st && st->ClassID() == VRAYSHADOW_ID)
        {
            // VRayShadow: area shadows from a box or sphere.
            if (PbInt(st, _T("areaShadow"), t, 0))
            {
                float u = PbFloat(st, _T("usize"), t, 10.0f), v = PbFloat(st, _T("vsize"), t, 10.0f);
                if (PbInt(st, _T("areaShadowType"), t, 0) == 1)
                {
                    L.shape = RT_SHAPE_SPHERE;
                    L.radius = 0.5f * u;
                }
                else
                {
                    L.shape = RT_SHAPE_RECT;
                    L.ax = X * (0.5f * u);
                    L.ay = Y * (0.5f * v);
                }
            }
            return;
        }
        IAreaShadowType* ast = st ? st->GetAreaShadowType() : NULL;
        if (ast)
        {
            float len = ast->GetLength(t), wid = ast->GetWidth(t);
            if (len > 0.0f || wid > 0.0f)
            {
                L.shape = RT_SHAPE_RECT;
                L.ax = X * (0.5f * len);
                L.ay = Y * (0.5f * wid);
            }
        }
    }
}

//---------------------------------------------------------------------
// IES photometric files (LM-63): resampled to a table of candela over
// vertical 0..180 deg (2 deg steps) and horizontal 0..360 deg (5 deg
// steps), or one column when the light is rotationally symmetric.
//---------------------------------------------------------------------
static const int kIesNV = 91, kIesNH = 73;

// Linear interpolation in a sorted angle list; outside the range: -1.
static int IesBracket(const std::vector<float>& a, float x, float& t)
{
    int n = (int)a.size();
    if (n == 1) { t = 0.0f; return fabsf(x - a[0]) < 1e-3f ? 0 : -1; }
    if (x < a[0] - 1e-3f || x > a[n - 1] + 1e-3f) return -1;
    int i = 0;
    while (i < n - 2 && a[i + 1] < x) i++;
    float d = a[i + 1] - a[i];
    t = d > 0.0f ? (x - a[i]) / d : 0.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return i;
}

// Reads a number with '.' as the decimal point whatever the C locale
// (Max may run with one that uses ','). Returns the end, or p if none.
static const char* IesNumber(const char* p, double& v)
{
    const char* s = p;
    double sign = 1.0;
    if (*s == '+' || *s == '-') { if (*s == '-') sign = -1.0; s++; }
    double x = 0.0;
    bool any = false;
    while (isdigit((unsigned char)*s)) { x = x * 10.0 + (*s - '0'); s++; any = true; }
    if (*s == '.')
    {
        s++;
        double f = 0.1;
        while (isdigit((unsigned char)*s)) { x += (*s - '0') * f; f *= 0.1; s++; any = true; }
    }
    if (!any) return p;
    if (*s == 'e' || *s == 'E')
    {
        const char* e = s + 1;
        int es = 1, ev = 0;
        if (*e == '+' || *e == '-') { if (*e == '-') es = -1; e++; }
        if (isdigit((unsigned char)*e))
        {
            while (isdigit((unsigned char)*e)) { ev = ev * 10 + (*e - '0'); e++; }
            x *= pow(10.0, (double)(es * ev));
            s = e;
        }
    }
    v = sign * x;
    return s;
}

// Loads an IES file. Returns false if it can't be read. 'table' gets
// nh x kIesNV candela values, 'flux' the lumens they add up to.
static bool LoadIes(const TCHAR* path, std::vector<float>& table, int& nh, float& flux, TSTR& info)
{
    FILE* f = _tfopen(path, _T("rb"));
    if (!f) { info = _T("file not found"); return false; }
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);

    size_t tilt = text.find("TILT=");
    if (tilt == std::string::npos) { info = _T("no TILT line"); return false; }
    size_t eol = text.find('\n', tilt);
    if (eol == std::string::npos) { info = _T("truncated"); return false; }
    std::string tiltVal = text.substr(tilt + 5, eol - tilt - 5);
    std::vector<double> num;
    {
        // Every number after the TILT line (separators: spaces, commas, newlines).
        const char* p = text.c_str() + eol + 1;
        while (*p)
        {
            while (*p && !(isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.')) p++;
            if (!*p) break;
            double v;
            const char* end = IesNumber(p, v);
            if (end == p) { p++; continue; }
            num.push_back(v);
            p = end;
        }
    }
    size_t k = 0;
    if (tiltVal.find("INCLUDE") != std::string::npos)
    {
        // lamp-to-luminaire geometry, N pairs of angle/factor
        if (num.size() < 2) { info = _T("bad TILT data"); return false; }
        int tn = (int)num[1];
        k = 2 + 2 * (size_t)tn;
    }
    if (num.size() < k + 13) { info = _T("too short"); return false; }
    double mult = num[k + 2];      // lamps and rated lumens are not needed: power is scaled below
    int nv = (int)num[k + 3], nhf = (int)num[k + 4];
    k += 13;   // 10 header values + ballast factor, future use, input watts
    if (nv < 1 || nhf < 1 || num.size() < k + nv + nhf + (size_t)nv * nhf) { info = _T("bad sizes"); return false; }
    std::vector<float> va(nv), ha(nhf);
    for (int i = 0; i < nv; i++) va[i] = (float)num[k++];
    for (int i = 0; i < nhf; i++) ha[i] = (float)num[k++];
    std::vector<float> cd((size_t)nv * nhf);
    for (size_t i = 0; i < cd.size(); i++) cd[i] = (float)(num[k++] * mult);

    float hmax = ha[nhf - 1];
    bool symmetric = nhf == 1 || hmax < 1e-3f;
    nh = symmetric ? 1 : kIesNH;
    table.assign((size_t)nh * kIesNV, 0.0f);
    for (int h = 0; h < nh; h++)
    {
        float phi = symmetric ? 0.0f : h * 5.0f;
        // Fold into the range the file covers (quadrant / bilateral symmetry).
        float pf = phi;
        if (!symmetric)
        {
            if (hmax <= 90.0f + 1e-3f)
            {
                pf = fmodf(phi, 360.0f);
                if (pf > 180.0f) pf = 360.0f - pf;
                if (pf > 90.0f) pf = 180.0f - pf;
            }
            else if (hmax <= 180.0f + 1e-3f && pf > 180.0f)
                pf = 360.0f - pf;
        }
        float th;
        int hi = IesBracket(ha, pf, th);
        if (hi < 0) { hi = 0; th = 0.0f; }
        int hi2 = (nhf > 1) ? hi + 1 : hi;
        for (int v = 0; v < kIesNV; v++)
        {
            float theta = v * 2.0f;
            float tv;
            int vi = IesBracket(va, theta, tv);
            if (vi < 0) continue;
            int vi2 = nv > 1 ? vi + 1 : vi;
            float a = cd[(size_t)hi * nv + vi] * (1.0f - tv) + cd[(size_t)hi * nv + vi2] * tv;
            float b = cd[(size_t)hi2 * nv + vi] * (1.0f - tv) + cd[(size_t)hi2 * nv + vi2] * tv;
            table[(size_t)h * kIesNV + v] = a * (1.0f - th) + b * th;
        }
    }
    // Lumens = integral of candela over the sphere.
    const float kD = 3.14159265f / 180.0f;
    double sum = 0.0;
    for (int h = 0; h < nh; h++)
        for (int v = 0; v < kIesNV; v++)
        {
            double sinT = sin(v * 2.0 * kD);
            double dOmega = sinT * (2.0 * kD) * (symmetric ? 2.0 * 3.14159265 : 5.0 * kD);
            if (!symmetric && (h == 0 || h == nh - 1)) dOmega *= 0.5;   // 0 and 360 are the same
            sum += table[(size_t)h * kIesNV + v] * dOmega;
        }
    flux = (float)sum;
    info.printf(_T("%d x %d angles, %.0f lm"), nv, nhf, flux);
    return flux > 0.0f;
}

//---------------------------------------------------------------------
// Scene walk
//---------------------------------------------------------------------
struct Walker
{
    const ExportInput& in;
    RtSceneData& out;
    ExportStats& stats;
    MaterialTable mats;

    Walker(const ExportInput& i, RtSceneData& o, ExportStats& s)
        : in(i), out(o), stats(s), mats(o, i.t, i.view->affineTM)
    {
        camPos = Inverse(i.view->affineTM).GetTrans();
    }

    Point3 camPos;

    void AddLight(INode* node, const RtLight& L, const TCHAR* what)
    {
        GrLog(_T("light \"%s\": %s, colour %.3f %.3f %.3f, shadows %s"), node->GetName(), what,
              L.color.x, L.color.y, L.color.z, L.shadows ? _T("on") : _T("off"));
        out.lights.push_back(L);
        stats.lights++;
    }

    // V-Ray lights, read by parameter name. Returns true if the node was
    // a V-Ray light (whether or not it produced a light).
    bool VRayLightNode(INode* node, Object* obj)
    {
        const TimeValue t = in.t;
        const float kPi = 3.14159265358979f;
        Class_ID id = obj->ClassID();
        Matrix3 tm = node->GetObjTMAfterWSM(t);
        float mPerUnit = (float)GetMasterScale(UNITS_METERS);

        if (id == VRAYLIGHT_ID)
        {
            if (!PbInt(obj, _T("on"), t, 1)) return true;
            if (PbInt(obj, _T("skylightPortal"), t, 0))
            {
                GrLog(_T("light \"%s\": V-Ray skylight portal, skipped"), node->GetName());
                return true;
            }
            int type = PbInt(obj, _T("type"), t, 0);
            Color col = PbInt(obj, _T("color_mode"), t, 0) == 1
                      ? KelvinColor(PbFloat(obj, _T("color_temperature"), t, 6500.0f))
                      : PbColor(obj, _T("color"), t, Color(1, 1, 1));
            float mult = PbFloat(obj, _T("multiplier"), t, 1.0f);
            int units = PbInt(obj, _T("normalizeColor"), t, 0);

            if (type == 1)
            {
                // Dome: lights the scene like a sky.
                out.skyColor = ToRt(col) * mult;
                out.hasSkylight = true;
                Texmap* tx = PbTexmap(obj, _T("texmap"), t);
                if (tx && PbInt(obj, _T("texmap_on"), t, 1))
                {
                    gDomeMap = tx;
                    gDomeMult = mult;
                }
                else if (!PbInt(obj, _T("invisible"), t, 0))
                {
                    // A plain-colour dome is also what the camera and
                    // reflections see where there is nothing else.
                    out.background = out.skyColor;
                }
                GrLog(_T("light \"%s\": V-Ray dome, colour %.2f %.2f %.2f%s (used as the sky)"), node->GetName(),
                      out.skyColor.x, out.skyColor.y, out.skyColor.z, gDomeMap ? _T(", with map") : _T(""));
                return true;
            }

            RtLight L;
            memset(&L, 0, sizeof(L));
            L.type = RT_LIGHT_OMNI;
            L.pos = ToRt(tm.GetTrans());
            L.dir = rtNormalize(-ToRt(tm.GetRow(2)));
            L.overshoot = 1;
            L.shadows = PbInt(obj, _T("castShadows"), t, 1) ? 1 : 0;
            float s0 = PbFloat(obj, _T("size0"), t, 10.0f), s1 = PbFloat(obj, _T("size1"), t, 10.0f);
            float emitArea;          // emitting surface, for power units
            const TCHAR* what;
            if (type == 2)
            {
                L.shape = RT_SHAPE_SPHERE;
                L.radius = s0 * Length(tm.GetRow(0));
                L.areaEmit = RT_EMIT_SPHERE;
                L.area = kPi * L.radius * L.radius;
                emitArea = 4.0f * L.area;
                what = _T("V-Ray sphere light");
            }
            else
            {
                if (type != 0)
                    GrLog(_T("  (V-Ray mesh lights are not supported yet; using a %.0f x %.0f plane)"), 2 * s0, 2 * s1);
                L.shape = RT_SHAPE_RECT;
                L.ax = ToRt(tm.GetRow(0)) * s0;
                L.ay = ToRt(tm.GetRow(1)) * s1;
                L.area = 4.0f * rtLength(rtCross(L.ax, L.ay));
                L.ln = L.dir;
                bool two = PbInt(obj, _T("DoubleSided"), t, 0) != 0;
                L.areaEmit = two ? RT_EMIT_TWOSIDED : RT_EMIT_ONESIDED;
                emitArea = two ? 2.0f * L.area : L.area;
                what = two ? _T("V-Ray plane light (two-sided)") : _T("V-Ray plane light");
            }
            // Radiance from the intensity units (image units = radiance).
            float am2 = emitArea * mPerUnit * mPerUnit;
            float k = 1.0f;
            switch (units)
            {
            case 1: k = 1.0f / (683.0f * kPi * am2); break;     // luminous power (lm)
            case 2: k = 1.0f / 683.0f; break;                    // luminance (cd/m2)
            case 3: k = 1.0f / (kPi * am2); break;               // radiant power (W)
            default: break;                                      // image, radiance
            }
            L.color = ToRt(col) * (mult * k);
            AddLight(node, L, what);
            return true;
        }

        if (id == VRAYSUN_ID)
        {
            if (!PbInt(obj, _T("enabled"), t, 1)) return true;
            Point3 pos = tm.GetTrans();
            INode* tgt = node->GetTarget();
            Point3 dir = tgt ? Normalize(tgt->GetNodeTM(t).GetTrans() - pos) : -Normalize(tm.GetRow(2));
            float elev = asinf(-dir.z);
            if (elev <= 0.0f)
            {
                GrLog(_T("light \"%s\": V-Ray sun below the horizon, no light"), node->GetName());
                return true;
            }
            // Direct sun through the atmosphere: about 128000 lux outside
            // it, reddened and dimmed by the air mass and turbidity.
            float turb = PbFloat(obj, _T("turbidity"), t, 3.0f);
            float mult = PbFloat(obj, _T("intensity_multiplier"), t, 1.0f);
            float deg = elev * 180.0f / kPi;
            float am = 1.0f / (sinf(elev) + 0.50572f * powf(deg + 6.07995f, -1.6364f));
            float f = turb / 3.0f;
            RtVec3 tr = rtV(expf(-0.035f * f * am), expf(-0.075f * f * am), expf(-0.16f * f * am));
            RtLight L;
            memset(&L, 0, sizeof(L));
            L.type = RT_LIGHT_DIRECT;
            L.pos = ToRt(pos);
            L.dir = ToRt(dir);
            L.overshoot = 1;
            L.shadows = 1;
            L.color = tr * (128000.0f / (683.0f * kPi) * mult);
            GrLog(_T("  (sun elevation %.1f degrees, turbidity %.1f)"), deg, turb);
            AddLight(node, L, _T("V-Ray sun"));
            return true;
        }

        if (id == VRAYIES_ID)
        {
            if (!PbInt(obj, _T("enabled"), t, 1)) return true;
            Color col = PbInt(obj, _T("color_mode"), t, 0) == 1
                      ? KelvinColor(PbFloat(obj, _T("color_temperature"), t, 6500.0f))
                      : PbColor(obj, _T("color"), t, Color(1, 1, 1));
            float power = PbFloat(obj, _T("power"), t, 1700.0f);    // lumens
            RtLight L;
            memset(&L, 0, sizeof(L));
            L.type = RT_LIGHT_OMNI;
            L.pos = ToRt(tm.GetTrans());
            L.dir = rtNormalize(-ToRt(tm.GetRow(2)));
            L.overshoot = 1;
            L.shadows = PbInt(obj, _T("cast_shadows"), t, 1) ? 1 : 0;
            L.decay = 2;
            L.decayRadius = 1.0f / mPerUnit;     // inverse square, from 1 m
            L.ax = rtNormalize(ToRt(tm.GetRow(0)));

            // The profile, scaled so its total is the light's power.
            IParamBlock2* pb; ParamID fid;
            MCHAR* fn = NULL;
            Interval iv = FOREVER;
            std::vector<float> table;
            int nh = 0;
            float flux = 0.0f;
            TSTR info;
            if (PbFind(obj, _T("ies_file"), pb, fid) && pb->GetValue(fid, t, fn, iv) && fn && fn[0]
                && LoadIes(fn, table, nh, flux, info))
            {
                float scale = power / flux;
                L.iesOffset = (int)out.iesData.size();
                L.iesNV = kIesNV;
                L.iesNH = nh;
                for (size_t i = 0; i < table.size(); i++) out.iesData.push_back(table[i] * scale);
                L.color = ToRt(col) * (1.0f / (683.0f * kPi));
                GrLog(_T("  IES profile %s: %s"), fn, info.data());
                AddLight(node, L, _T("V-Ray IES"));
            }
            else
            {
                if (fn && fn[0]) GrLog(_T("  IES file %s: %s, using a uniform light"), fn, info.data());
                // Uniform: I = P / 4pi candela.
                L.color = ToRt(col) * (power / (4.0f * kPi * 683.0f * kPi));
                AddLight(node, L, _T("V-Ray IES (uniform)"));
            }
            return true;
        }
        return false;
    }

    void Visit(INode* node)
    {
        if (!node->IsRootNode())
            VisitNode(node);
        for (int i = 0; i < node->NumberOfChildren(); i++)
            Visit(node->GetChildNode(i));
    }

    void VisitNode(INode* node)
    {
        const TimeValue t = in.t;
        ObjectState os = node->EvalWorldState(t);
        if (!os.obj) return;

        switch (os.obj->SuperClassID())
        {
        case LIGHT_CLASS_ID:
        {
            if (VRayLightNode(node, os.obj)) return;
            LightObject* lo = static_cast<LightObject*>(os.obj);
            LightState ls;
            Interval valid = FOREVER;
            if (lo->EvalLightState(t, valid, &ls) != REF_SUCCEED) return;

            // Max's Skylight: becomes the sky colour for global illumination.
            TSTR cls;
            os.obj->GetClassName(cls);
            if (_tcsicmp(cls.data(), _T("Skylight")) == 0)
            {
                if (ls.on)
                {
                    out.skyColor = ToRt(ls.color) * ls.intens;
                    out.hasSkylight = true;
                    GrLog(_T("skylight \"%s\": colour x multiplier %.2f %.2f %.2f (used for GI)"),
                          node->GetName(), out.skyColor.x, out.skyColor.y, out.skyColor.z);
                }
                return;
            }

            RtLight L;
            if (!ConvertLight(ls, node->GetObjTMAfterWSM(t), L, out.ambient)) return;
            if (IsStandardLight(os.obj))
            {
                GenLight* gl = static_cast<GenLight*>(os.obj);
                L.decay = gl->GetDecayType();
                L.decayRadius = gl->GetDecayRadius(t);
            }
            SetLightShape(os.obj, node->GetObjTMAfterWSM(t), t, L);
            static const TCHAR* shapes[] = { _T("point"), _T("rectangle"), _T("disc"), _T("sphere"), _T("line") };
            static const TCHAR* types[] = { _T("omni"), _T("spot"), _T("direct") };
            GrLog(_T("light \"%s\": %s, %s, colour x multiplier %.2f %.2f %.2f, shadows %s"),
                  node->GetName(), types[L.type], shapes[L.shape], L.color.x, L.color.y, L.color.z,
                  L.shadows ? _T("on") : _T("off"));
            out.lights.push_back(L);
            stats.lights++;
            break;
        }
        case GEOMOBJECT_CLASS_ID:
        {
            const RendParams& rp = *in.rp;
            if (node->IsNodeHidden(TRUE) && !rp.rendHidden) return;
            if (!os.obj->IsRenderable() || !node->Renderable()) return;
            if (!node->GetPrimaryVisibility()) return;
            if (node->GetVisibility(t) <= 0.0f) return;
            if (rp.rendType == RENDTYPE_SELECT && !node->Selected()) return;

            GeomObject* go = static_cast<GeomObject*>(os.obj);
            if (!go->CanConvertToType(triObjectClassID)) return;
            TriObject* tri = static_cast<TriObject*>(go->ConvertToType(t, triObjectClassID));
            if (!tri) return;

            size_t before = out.tris.size();
            ExportMesh(node, tri->GetMesh(), node->GetObjTMAfterWSM(t), node->GetMtl(),
                       node->GetWireColor(), mats, out, camPos);
            if (tri != os.obj)
                tri->DeleteMe();

            GrLog(_T("object \"%s\": %d tris, material %s"), node->GetName(),
                  (int)(out.tris.size() - before), Describe(node->GetMtl()).data());
            if (out.tris.size() > before)
            {
                stats.objects++;
                stats.faces += (int)(out.tris.size() - before);
            }
            break;
        }
        default:
            break;
        }
    }
};

//---------------------------------------------------------------------
// Environment
//---------------------------------------------------------------------

// Bakes the environment map: screen-mapped maps at render resolution,
// everything else into a lat-long image matching rtDirToLatLong().
static void BakeEnvironment(const ExportInput& in, RtSceneData& out, ExportStats& stats)
{
    Texmap* env = in.rp->envMap;
    float envMult = 1.0f;
    if (!env && gDomeMap)
    {
        env = gDomeMap;
        envMult = gDomeMult;
        GrLog(_T("No environment map: using the V-Ray dome light's map"));
    }
    if (!env) return;
    PrepareTexmap(env, in.t);

    bool screen = false;
    UVGen* g = env->GetTheUVGen();
    if (g && g->IsStdUVGen())
        screen = static_cast<StdUVGen*>(g)->GetCoordMapping(0) == UVMAP_SCREEN_ENV;

    Matrix3 w2c = in.view->affineTM;
    MapContext sc(in.t, w2c);
    Point3 camPos = Inverse(w2c).GetTrans();
    const float kPi = 3.14159265358979f;

    int w, h;
    if (screen)
    {
        w = in.width;
        h = in.height;
    }
    else
    {
        // Enough resolution that one texel is about one screen pixel.
        float spread = out.cam.ortho ? 0.0f : out.cam.pixelSpread;
        w = spread > 0.0f ? (int)(2.0f * kPi / spread) : 2048;
        w = w < 1024 ? 1024 : (w > 4096 ? 4096 : w);
        h = w / 2;
    }
    sc.SetFilterSize(1.0f / w, 1e-3f);

    // Evaluates one texel of the environment image.
    struct EnvEval
    {
        static bool Texel(Texmap* env, MapContext& sc, const RtCamera& cam, const Point3& camPos,
                          bool screen, int x, int y, int w, int h, float* p)
        {
            const float kPi = 3.14159265358979f;
            float u = (x + 0.5f) / w, v = 1.0f - (y + 0.5f) / h;
            RtVec3 d;
            if (screen)
            {
                RtVec3 o;
                rtCameraRay(cam, x + 0.5f, y + 0.5f, o, d);
            }
            else
            {
                float phi = (u - 0.5f) * 2.0f * kPi, lat = (v - 0.5f) * kPi;
                d = rtV(cosf(lat) * cosf(phi), cosf(lat) * sinf(phi), sinf(lat));
            }
            Point3 dw(d.x, d.y, d.z);
            sc.SetScreen(u, v, x, y);
            sc.SetAllUVW(Point3(u, v, 0.0f));
            sc.SetPoint(camPos + dw * 1000.0f, -dw, dw);
            AColor c;
            if (!SafeEvalColor(env, sc, c)) return false;
            p[0] = c.r > 0.0f ? c.r : 0.0f;
            p[1] = c.g > 0.0f ? c.g : 0.0f;
            p[2] = c.b > 0.0f ? c.b : 0.0f;
            return true;
        }
    };

    // Stored as float RGB, so HDR environments keep their full range
    // (needed for lighting the scene with them).
    std::vector<float>& img = out.envTexels;
    bool reused = false;
    std::map<Texmap*, BakedEnv>::iterator it = gEnvCache.find(env);
    if (it != gEnvCache.end() && it->second.w == w && it->second.h == h && it->second.screen == screen)
    {
        std::vector<int> xs, ys;
        CheckPoints(w, h, xs, ys);
        bool same = true;
        for (size_t i = 0; i < xs.size() && same; i++)
        {
            float p[3];
            const float* q = &it->second.img[((size_t)ys[i] * w + xs[i]) * 3];
            same = EnvEval::Texel(env, sc, out.cam, camPos, screen, xs[i], ys[i], w, h, p);
            for (int k = 0; k < 3 && same; k++)
                same = fabsf(p[k] - q[k]) <= 1e-4f * (1.0f + fabsf(q[k]));
        }
        if (same)
        {
            img = it->second.img;
            reused = true;
        }
    }

    if (!reused)
    {
        img.assign((size_t)w * h * 3, 0.0f);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (!EnvEval::Texel(env, sc, out.cam, camPos, screen, x, y, w, h, &img[((size_t)y * w + x) * 3]))
                {
                    stats.failedMaps++;
                    img.clear();
                    return;
                }
        if (gEnvCache.size() >= 4) gEnvCache.clear();
        BakedEnv& b = gEnvCache[env];
        b.w = w; b.h = h; b.screen = screen;
        b.img = img;
    }
    out.envW = w;
    out.envH = h;
    out.envMode = screen ? RT_ENV_SCREEN : RT_ENV_LATLONG;
    if (envMult != 1.0f)
        for (size_t i = 0; i < img.size(); i++) img[i] *= envMult;
    out.BuildSkyCdf();
    stats.envMap = true;

    float peak = 0.0f;
    for (size_t i = 0; i < img.size(); i++) if (img[i] > peak) peak = img[i];
    GrLog(_T("Environment %s: %s %d x %d, brightest value %.2f%s"), Describe(env).data(),
          screen ? _T("screen") : _T("spherical"), w, h, peak, peak > 1.0f ? _T(" (HDR)") : _T(""));
    if (reused)
        GrLog(_T("  (reused cached environment)"));
}

void ExportScene(const ExportInput& in, RtSceneData& out, ExportStats& stats)
{
    out = RtSceneData();
    stats = ExportStats();
    gDomeMap = NULL;
    gDomeMult = 1.0f;
    GrLog(_T("Export: frame %d, %d x %d, %s view"), in.t / GetTicksPerFrame(), in.width, in.height,
          in.view->projType == PROJ_PERSPECTIVE ? _T("perspective") : _T("parallel"));

    out.ambient    = ToRt(in.frp->ambient);
    out.background = ToRt(in.frp->background);

    Walker w(in, out, stats);
    if (in.root)
        w.Visit(in.root);

    // No scene lights: use Max's default lights, as the scanline does.
    if (out.lights.empty() && !out.hasSkylight && in.defLights && in.numDefLights > 0)
    {
        for (int i = 0; i < in.numDefLights; i++)
        {
            RtLight L;
            // Default lights may carry uninitialised fields; set what we read.
            LightState ls = in.defLights[i].ls;
            ls.on = TRUE;
            ls.ambientOnly = FALSE;
            ls.useAtten = FALSE;
            ls.overshoot = TRUE;
            ls.shadow = FALSE;
            if (ls.type != DIRECT_LGT && ls.type != AMBIENT_LGT) ls.type = OMNI_LGT;
            if (ConvertLight(ls, in.defLights[i].tm, L, out.ambient))
            {
                L.shadows = 0;
                out.lights.push_back(L);
            }
        }
        stats.defaultLights = true;
    }

    if (!out.hasSkylight)
        out.skyColor = out.background;

    if (!out.colors.empty())
    {
        RtTriColor zero;
        memset(&zero, 0, sizeof(zero));
        out.colors.resize(out.tris.size(), zero);
    }

    MakeCamera(*in.view, in.width, in.height, in.pixelAspect, out.cam);
    BakeEnvironment(in, out, stats);

    stats.materials = (int)out.materials.size();
    stats.textures = (int)out.textures.size();
    stats.failedMaps += w.mats.failedMaps;
    for (size_t i = 0; i < w.mats.vcount.size(); i++)
        if (w.mats.vcount[i] > 0)
            GrLog(_T("  material %d: 3D map at %d vertices, brightness %.3f .. %.3f"),
                  (int)i, w.mats.vcount[i], w.mats.vmin[i], w.mats.vmax[i]);
    GrLog(_T("Totals: %d objects, %d tris, %d lights, %d materials, %d textures (%d texels), env %s, %d failed maps"),
          stats.objects, stats.faces, (int)out.lights.size(), stats.materials, stats.textures,
          (int)out.texels.size(), stats.envMap ? _T("yes") : _T("no"), stats.failedMaps);
    out.BuildBVH();
    GrLog(_T("BVH: %d nodes"), (int)out.nodes.size());
    out.BuildEmitters();
    if (!out.emitTris.empty())
        GrLog(_T("Glowing triangles sampled as lights (with GI): %d"), (int)out.emitTris.size());
}
