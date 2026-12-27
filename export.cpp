/**********************************************************************
    export.cpp - 3ds Max scene -> RtSceneData

    Converts renderable geometry to world-space triangles with smoothing-
    group normals; Standard and GPU PBR materials to RtMaterial;
    texture maps to bitmaps, baked images or GPU procedural programs;
    standard and photometric lights (incl. IES web files) to RtLight;
    and the environment and view. Other renderers' materials, lights and
    maps (e.g. V-Ray) are not supported: they render grey or are skipped,
    with a warning in the log and in Check scene.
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
#include "shaders.h"
#include "mapeval.h"
#include "pbrmtl.h"
#include "units.h"
#include "sfx.h"
#include "IParticleObjectExt.h"
#include "volumes.h"
#include "progress.h"
#include "exportenv.h"

//---------------------------------------------------------------------
// Diagnostic log
//---------------------------------------------------------------------
static FILE* gLog = NULL;
static TSTR gWarn;
static int gWarnCount = 0;

const TSTR& GrWarnings(int& count) { count = gWarnCount; return gWarn; }

// Lines worth showing in a scene check.
static bool IsWarning(const TCHAR* line)
{
    while (*line == _T(' ')) line++;
    if (_tcsncmp(line, _T("Totals:"), 7) == 0) return false;     // the summary line
    static const TCHAR* keys[] = { _T("not supported"), _T("ignored"), _T("skipped"), _T("SKIPPED"),
                                   _T("not on the GPU"), _T("failed"), _T("missing"), _T("unsupported") };
    const int nk = (int)(sizeof(keys) / sizeof(keys[0]));
    for (int i = 0; i < nk; i++)
        if (_tcsstr(line, keys[i])) return true;
    return false;
}

void GrLogOpen()
{
    GrLogClose();
    gWarn = _T("");
    gWarnCount = 0;
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 32) return;
    _tcscat(path, _T("gpurender_log.txt"));
    gLog = _tfopen(path, _T("w"));
}

void GrLog(const TCHAR* fmt, ...)
{
    if (!gLog) return;
    TCHAR line[1024];
    va_list args;
    va_start(args, fmt);
    _vsntprintf(line, 1023, fmt, args);
    va_end(args);
    line[1023] = 0;
    _fputts(line, gLog);
    _fputts(_T("\n"), gLog);
    fflush(gLog);
    if (IsWarning(line))
    {
        if (gWarnCount < 30)
        {
            const TCHAR* p = line;
            while (*p == _T(' ')) p++;
            gWarn += p;
            gWarn += _T("\n");
        }
        gWarnCount++;
    }
}

void GrLogClose()
{
    if (gLog) fclose(gLog);
    gLog = NULL;
}

TSTR Describe(MtlBase* m)
{
    if (!m) return TSTR(_T("(none)"));
    TSTR cls;
    m->GetClassName(cls);
    TSTR s;
    s.printf(_T("\"%s\" (%s)"), m->GetName().data(), cls.data());
    return s;
}


//---------------------------------------------------------------------
// Parameters by name: Max's own maps and camera effects keep their
// settings in ParamBlock2s, which we search by the parameters' internal
// (MAXScript) names.
//---------------------------------------------------------------------
// Names compare ignoring case, spaces, underscores and hyphens
// ("f_Stop" = "fStop" = "f-stop").
static bool PbNameEq(const TCHAR* a, const TCHAR* b)
{
    for (;;)
    {
        while (*a == _T(' ') || *a == _T('_') || *a == _T('-') || *a == _T('.')) a++;
        while (*b == _T(' ') || *b == _T('_') || *b == _T('-') || *b == _T('.')) b++;
        if (!*a || !*b) return *a == *b;
        if (_totlower(*a) != _totlower(*b)) return false;
        a++; b++;
    }
}

static bool PbFindIn(IParamBlock2* b, const TCHAR* name, ParamID& id)
{
    if (!b) return false;
    ParamBlockDesc2* d = b->GetDesc();
    if (!d) return false;
    for (int j = 0; j < d->count; j++)
    {
        const ParamDef& pd = d->paramdefs[j];
        if (pd.int_name && PbNameEq(pd.int_name, name)) { id = pd.ID; return true; }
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

// Variable-size (Tab) parameters, e.g. Composite's layers.
static int PbTabCount(Animatable* a, const TCHAR* name, IParamBlock2*& pb, ParamID& id)
{
    if (!PbFind(a, name, pb, id)) return 0;
    return pb->Count(id);
}

// The parameters of older plug-ins (the Raytrace material): an IParamBlock,
// whose names are those of its animation tracks.
struct OldParams
{
    IParamBlock* pb;
    std::vector<TSTR> names;
    OldParams(Animatable* a) : pb(NULL)
    {
        Animatable* s = a && a->NumSubs() > 0 ? a->SubAnim(0) : NULL;
        if (!s || s->SuperClassID() != PARAMETER_BLOCK_CLASS_ID) return;
        pb = static_cast<IParamBlock*>(static_cast<ReferenceTarget*>(s));
        names.resize(pb->NumParams());
        for (int i = 0; i < s->NumSubs(); i++)
        {
            int p = pb->AnimNumToParamNum(i);
            if (p >= 0 && p < (int)names.size()) names[p] = s->SubAnimName(i);
        }
    }
    int Find(const TCHAR* n) const
    {
        for (size_t i = 0; i < names.size(); i++)
            if (names[i].Length() > 0 && PbNameEq(names[i].data(), n)) return (int)i;
        return -1;
    }
    Color Col(const TCHAR* n, TimeValue t, const Color& def) const
    {
        int i = Find(n);
        if (i < 0) return def;
        Interval iv = FOREVER;
        Color c = def;
        if (pb->GetParameterType(i) == TYPE_RGBA) { pb->GetValue(i, t, c, iv); return c; }
        if (pb->GetParameterType(i) == TYPE_POINT3) { Point3 p; pb->GetValue(i, t, p, iv); return Color(p.x, p.y, p.z); }
        return def;
    }
    float Num(const TCHAR* n, TimeValue t, float def) const
    {
        int i = Find(n);
        if (i < 0) return def;
        Interval iv = FOREVER;
        float v = def;
        if (pb->GetParameterType(i) == TYPE_FLOAT) { pb->GetValue(i, t, v, iv); return v; }
        int k = 0;
        if (pb->GetParameterType(i) == TYPE_INT || pb->GetParameterType(i) == TYPE_BOOL) { pb->GetValue(i, t, k, iv); return (float)k; }
        return def;
    }
};

// The Output rollout object of a map (Output map's own, or any map's).
static StdTexoutGen* FindTexout(Texmap* tex)
{
    for (int i = 0; i < tex->NumRefs(); i++)
    {
        ReferenceTarget* r = tex->GetReference(i);
        if (r && r->SuperClassID() == TEXOUTPUT_CLASS_ID && r->ClassID() == Class_ID(STDTEXOUT_CLASS_ID, 0))
            return static_cast<StdTexoutGen*>(r);
    }
    return NULL;
}

// The MS C runtime's rand() (Max's Waves map seeds it with srand).
struct MsRand
{
    unsigned int state;
    explicit MsRand(unsigned int seed) : state(seed) {}
    int Next() { state = state * 214013u + 2531011u; return (int)((state >> 16) & 0x7FFF); }
    float Frand() { return (float)Next() / 16384.0f - 1.0f; }
};

// Max map class IDs not in plugapi.h.
#ifndef WOOD_CLASS_ID
#define WOOD_CLASS_ID 0x0000214
#endif
#ifndef DENT_CLASS_ID
#define DENT_CLASS_ID 0x0000218
#endif

// Objects from other renderers (V-Ray etc.): recognised by class name.
bool IsVRay(Animatable* a)
{
    if (!a) return false;
    TSTR cls;
    a->GetClassName(cls);
    return _tcsnicmp(cls.data(), _T("VRay"), 4) == 0 || _tcsnicmp(cls.data(), _T("V-Ray"), 5) == 0
        || _tcsnicmp(cls.data(), _T("V_Ray"), 5) == 0;
}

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
    cam.lensRadius = 0.0f; cam.focusDist = 0.0f;     // pinhole unless a camera sets DOF
    cam.clipNear = cam.clipFar = 0.0f;
    cam.pano = 0; cam.eyeDist = 0.0f; cam.fullW = float(width); cam.fullH = float(height);
    cam.blades = 0;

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
    // The camera's Environment Ranges (Max's Fog uses them).
    vp.nearRange = cam->GetEnvRange(t, ENV_NEAR_RANGE);
    vp.farRange = cam->GetEnvRange(t, ENV_FAR_RANGE);
    if (cam->IsOrtho())
    {
        // Same framing as the perspective view at the target distance.
        // (GetTDist is 0 for cameras with a target.)
        float dist = cam->GetTDist(t), d = 0.0f;
        TCHAR cmd[128];
        _stprintf(cmd, _T("at time %df (maxOps.getNodeByHandle %u).targetDistance"), t / GetTicksPerFrame(), (unsigned)node->GetHandle());
        if (dist <= 0.0f && MxsNumber(cmd, d) && d > 0.0f) dist = d;
        if (dist <= 0.0f && node->GetTarget()) dist = Length(node->GetTarget()->GetNodeTM(t).GetTrans() - tm.GetTrans());
        float worldWidth = 2.0f * dist * (float)tan(0.5 * (double)vp.fov);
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
    InitSlot(m.translMap);
    InitSlot(m.mixMap);
    m.mixA = m.mixB = -1;
    m.absorb = rtV(1.0f, 1.0f, 1.0f);
    m.translucent = rtV(0.0f, 0.0f, 0.0f);
    m.translMix = 0.0f;
    m.model = RT_MODEL_STANDARD;
    m.roughness = 0.5f;
    m.normalStrength = 1.0f;
    m.emissionStrength = 1.0f;
}


// Calls EvalColor, guarding against maps that need a full renderer
// (with /EHa, access violations are caught here too).
bool SafeEvalColor(Texmap* tex, MapContext& sc, AColor& out)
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
static std::map<Texmap*, Baked2D>  g2DCache;

// The texel positions checked before reusing a cached image.
void CheckPoints(int w, int h, std::vector<int>& xs, std::vector<int>& ys)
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

// A map (or one inside it) of the 3D kind, whatever its coordinates.
static bool HasXYZ(Texmap* tex, int depth = 0)
{
    if (!tex || depth > 16) return false;
    if (tex->GetTheXYZGen()) return true;
    for (int i = 0; i < tex->NumSubTexmaps(); i++)
        if (HasXYZ(tex->GetSubTexmap(i), depth + 1)) return true;
    return false;
}

// Maps that mean "trace a ray" in a reflection/refraction slot.
static bool IsRayMap(Texmap* tex)
{
    if (!tex) return false;
    if (tex->GetInterface(IID_RAYTRACE_MAP)) return true;
    Class_ID id = tex->ClassID();
    return id == Class_ID(ACUBIC_CLASS_ID, 0) || id == Class_ID(MIRROR_CLASS_ID, 0);
}

// A surface's light in cd/m2, in Max's render units (as kPhotometricScale for
// photometric lights: 1500 cd/m2 = pi).
static const float kEmitScale = 3.14159265f / 1500.0f;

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
    bool force2Side, forceWire;            // Render Setup: Force 2-Sided, Force Wireframe
    float forceWireSize;
    std::vector<unsigned char> geomFlags;  // per material: MG_*, for ExportMesh
    enum { MG_FACETED = 1, MG_FACEMAP = 2 };

    MaterialTable(RtSceneData& d, TimeValue time, const Matrix3& w2c)
        : data(d), out(d.materials), t(time), worldToCam(w2c), bakeSize(1024), failedMaps(0),
          mixDepth(0), force2Side(false), forceWire(false), forceWireSize(1.0f), curIor(1.5f) {}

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
        if (forceWire && !m.mixKind && !(m.flags & RT_MF_WIRE))
        {
            RtMaterial& w = out.back();
            w.flags = (w.flags | RT_MF_WIRE | RT_MF_VARY) & ~RT_MF_WIREUNITS;
            w.wireSize = forceWireSize;
        }
        geomFlags.push_back(0);
        data.matGbuf.push_back(0);
        channel.push_back(uvChannel);
        vertexMap.push_back(vmap);
        return (int)out.size() - 1;
    }

    // Copies a Bitmap Texture's image (full resolution) into a texture.
    // A Bitmap map's Alpha Source is None (parameter: 0 image alpha,
    // 1 RGB intensity, 2 none).
    bool BitmapOpaque(Texmap* tex)
    {
        return PbInt(tex, _T("alphaSource"), t, 0) == 2;
    }

    int TextureFromBitmapTex(Texmap* tex)
    {
        Bitmap* bm = static_cast<BitmapTex*>(tex)->GetBitmap(t);
        if (!bm) return -1;
        int w = bm->Width(), h = bm->Height();
        if (w <= 0 || h <= 0) return -1;

        // The map's settings, applied per texel as Max's Bitmap map applies
        // them per sample: Alpha Source (0 image, 1 RGB intensity, 2 none),
        // RGB Channel Output Alpha as RGB, the Output rollout, Premultiplied
        // Alpha off (colour times alpha). Mono Channel Output Alpha: flag.
        int alphaSrc = PbInt(tex, _T("alphaSource"), t, 0);
        bool rgbFromAlpha = PbInt(tex, _T("rgbOutput"), t, 0) == 1;
        bool premult = PbInt(tex, _T("preMultAlpha"), t, 1) != 0;
        StdTexoutGen* to = FindTexout(tex);
        // Cropping / Placement: only that part of the image, over the whole
        // map; or the image made smaller and put there, with nothing around it.
        int cx = 0, cy = 0, cw = w, chh = h;
        bool place = false;
        if (PbInt(tex, _T("apply"), t, 0))
        {
            float u0 = rtClamp01(PbFloat(tex, _T("clipu"), t, 0.0f)), v0 = rtClamp01(PbFloat(tex, _T("clipv"), t, 0.0f));
            float uw = rtClamp01(PbFloat(tex, _T("clipw"), t, 1.0f)), vh = rtClamp01(PbFloat(tex, _T("cliph"), t, 1.0f));
            cx = (int)(u0 * w + 0.5f); cy = (int)(v0 * h + 0.5f);
            if (cx > w - 1) cx = w - 1;
            if (cy > h - 1) cy = h - 1;
            cw = (int)(uw * w + 0.5f); chh = (int)(vh * h + 0.5f);
            if (cw > w - cx) cw = w - cx;
            if (chh > h - cy) chh = h - cy;
            if (cw < 1) cw = 1;
            if (chh < 1) chh = 1;
            place = PbInt(tex, _T("cropPlace"), t, 0) == 1;
            GrLog(_T("    map %s: %s %d x %d pixels at %d, %d"), Describe(tex).data(), place ? _T("placed in") : _T("cropped to"), cw, chh, cx, cy);
        }
        std::vector<unsigned int> img((size_t)w * h);
        std::vector<BMM_Color_64> row(w);
        for (int y = 0; y < h; y++)
        {
            bm->GetPixels(0, y, w, &row[0]);
            unsigned int* dst = &img[(size_t)y * w];
            for (int x = 0; x < w; x++)
            {
                const float k = 1.0f / 65535.0f;
                AColor c(row[x].r * k, row[x].g * k, row[x].b * k, row[x].a * k);
                if (alphaSrc == 2) c.a = 1.0f;
                else if (alphaSrc == 1) c.a = (c.r + c.g + c.b) / 3.0f;
                if (rgbFromAlpha)
                {
                    float a = to ? to->Filter(c.a) : c.a;
                    c = AColor(a, a, a, a);
                }
                else
                {
                    if (to) c = to->Filter(c);
                    if (!premult) { c.r *= c.a; c.g *= c.a; c.b *= c.a; }
                }
                dst[x] = PackColor(c);
            }
        }
        int flags = tex->GetTextureTiling() & (U_WRAP | V_WRAP | U_MIRROR | V_MIRROR);
        if (PbInt(tex, _T("monoOutput"), t, 0) == 1) flags |= RT_TEX_MONO_ALPHA;
        if (place)
        {
            // Shrunk with a box filter over each new pixel.
            std::vector<unsigned int> p((size_t)w * h, 0u);
            for (int y = 0; y < chh; y++)
                for (int x = 0; x < cw; x++)
                {
                    int xa = (int)((double)x * w / cw), xb = (int)((double)(x + 1) * w / cw), ya = (int)((double)y * h / chh), yb = (int)((double)(y + 1) * h / chh);
                    if (xb <= xa) xb = xa + 1;
                    if (yb <= ya) yb = ya + 1;
                    unsigned int s[4] = { 0, 0, 0, 0 }, n = 0;
                    for (int j = ya; j < yb && j < h; j++)
                        for (int i = xa; i < xb && i < w; i++, n++)
                            for (int c = 0; c < 4; c++) s[c] += (img[(size_t)j * w + i] >> (c * 8)) & 255u;
                    unsigned int o = 0;
                    for (int c = 0; c < 4 && n; c++) o |= ((s[c] + n / 2) / n) << (c * 8);
                    p[(size_t)(cy + y) * w + cx + x] = o;
                }
            img.swap(p);
        }
        else if (cw < w || chh < h)
        {
            std::vector<unsigned int> p((size_t)cw * chh);
            for (int y = 0; y < chh; y++) memcpy(&p[(size_t)y * cw], &img[(size_t)(cy + y) * w + cx], cw * sizeof(unsigned int));
            img.swap(p);
            w = cw; h = chh;
        }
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
    // Tiles on the GPU. Max's own map is sampled to find its rows of tiles
    // (exact edges, by bisection) and each tile's colour, so fade and colour
    // variance, holes and random shift match Max tile for tile, and the
    // mortar stays sharp at any distance. Checked against Max at random
    // points; anything else (maps inside, a rotated pattern) is baked as
    // before. Row/column edits and presets come out of the sampling;
    // Edge Roughness (slight in Max 2009) is left out: edges stay straight.
    //-----------------------------------------------------------------
    bool TilesEval(Texmap* tex, MapContext& sc, float u, float v, AColor& c)
    {
        Point3 uvw(u, v, 0.0f);
        sc.SetAllUVW(uvw);
        sc.SetPoint(uvw, Point3(0.0f, 0.0f, 1.0f), Point3(0.0f, 0.0f, -1.0f));
        // Screen position as the bake gives it: Max's colour variance depends
        // on how the map is evaluated, and the bake matches Scanline.
        sc.SetScreen(u, v, (int)(u * bakeSize), (int)((1.0f - v) * bakeSize));
        return SafeEvalColor(tex, sc, c);
    }
    static bool TilesSame(const AColor& a, const AColor& b)
    {
        return fabsf(a.r - b.r) < 0.003f && fabsf(a.g - b.g) < 0.003f && fabsf(a.b - b.b) < 0.003f;
    }
    // Colour of the laid-out map at (u, v) in [0,1)^2 (as RT_OP_TILES does).
    static AColor TilesLookup(const std::vector<float>& S, int nb, const AColor& mortar, float u, float v)
    {
        int band = -1;
        for (int b = 0; b < nb; b++) if (v >= S[b * 4]) band = b;
        if (band < 0 || v > S[band * 4 + 1]) return mortar;
        int first = (int)S[band * 4 + 2], cnt = (int)S[band * 4 + 3], tile = -1;
        for (int k = 0; k < cnt; k++) if (u >= S[nb * 4 + (first + k) * 5]) tile = k;
        if (tile < 0) return mortar;
        const float* p = &S[nb * 4 + (first + tile) * 5];
        return u <= p[1] ? AColor(p[2], p[3], p[4], 1.0f) : mortar;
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

    // RT_OP_CURVE with the table y: RT_CURVE_N colours for 0..1 and the one for 2.
    void CurveOp(RtProcOp& o, const std::vector<AColor>& y, int reg, std::vector<RtProcOp>& extra)
    {
        o.op = RT_OP_CURVE;
        int k = 0;
        for (int ch = 0; ch < 3; ch++)
            for (int j = 0; j <= RT_CURVE_N; j++, k++)
            {
                float v = ch == 0 ? y[j].r : (ch == 1 ? y[j].g : y[j].b);
                if (j == RT_CURVE_N) { const AColor& w = y[j - 1]; v -= ch == 0 ? w.r : (ch == 1 ? w.g : w.b); }   // slope beyond 1
                if (k % 18 == 0) { RtProcOp d; InitOp(d); d.op = RT_OP_DATA; d.dst = reg; extra.push_back(d); }
                RtProcOp& d = extra.back();
                if (k % 18 < 12) d.m[k % 18] = v; else d.p[k % 18 - 12] = v;
            }
    }

    // What a Color Correction map's lightness settings do to greys, from Max: a copy
    // of the map without its input map, hue, saturation and tint, asked for each grey.
    bool LightnessTable(Texmap* tex, std::vector<AColor>& y)
    {
        IParamBlock2* pb; ParamID id;
        theHold.Suspend();
        RemapDir* remap = NewRemapDir();
        Texmap* c = static_cast<Texmap*>(remap->CloneRef(tex));
        bool ok = c != NULL;
        if (ok)
        {
            remap->Backpatch();
            static const TCHAR* zero[] = { _T("hueShift"), _T("saturation"), _T("tintStrength") };
            for (int k = 0; k < 3; k++) if (PbFind(c, zero[k], pb, id)) pb->SetValue(id, t, 0.0f);
            if (PbFind(c, _T("rewireMode"), pb, id)) pb->SetValue(id, t, 0);
            if (PbFind(c, _T("map"), pb, id)) pb->SetValue(id, t, (Texmap*)NULL);
            MapContext sc(t, Matrix3(1));
            for (int k = 0; k <= RT_CURVE_N && ok; k++)
            {
                float x = k < RT_CURVE_N ? k / (float)(RT_CURVE_N - 1) : 2.0f;
                AColor grey4(x, x, x, 1.0f);
                Color grey(x, x, x);
                ok = PbFind(c, _T("color"), pb, id)
                     && (pb->GetParameterType(id) == TYPE_FRGBA ? pb->SetValue(id, t, grey4) : pb->SetValue(id, t, grey));
                AColor v;
                if (ok) { PrepareTexmap(c, t); ok = SafeEvalColor(c, sc, v); }
                y.push_back(v);
            }
            c->MaybeAutoDelete();
        }
        remap->DeleteThis();
        theHold.Resume();
        return ok;
    }

    bool TilesLayout(ProcCompile& pc, Texmap* tex, RtProcOp& o, int reg, std::vector<RtProcOp>& extra)
    {
        for (int i = 0; i < tex->NumSubTexmaps(); i++)
            if (tex->GetSubTexmap(i)) { GrLog(_T("    Tiles: maps inside the tiles or mortar - baked")); return false; }
        if (!UseChannel(pc, tex->GetMapChannel())) return false;
        PrepareTexmap(tex, t);
        // Each tile's colour, from a pass in the bake's order and settings
        // (Eval2D). Memory only.
        const int n = bakeSize;
        std::vector<unsigned int> img((size_t)n * n);
        {
            MapContext sb(t, worldToCam);
            sb.SetFilterSize(1.0f / n, 1e-3f);
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++)
                    if (!Eval2D(tex, sb, x, y, n, img[(size_t)y * n + x])) return false;
        }
        MapContext sc(t, worldToCam);
        sc.SetFilterSize(1e-6f, 1e-6f);
        // Tile colours with the bake's filter size (see TilesEval).
        MapContext scc(t, worldToCam);
        scc.SetFilterSize(1.0f / bakeSize, 1e-3f);
        AColor mortar, c;
        // The mortar runs along v = 0 (Max centres the joints on the edges).
        if (!TilesEval(tex, sc, 0.5f, 0.0f, mortar)) return false;
        const int K = 16, N = 2048;
        float us[K];
        for (int k = 0; k < K; k++) us[k] = (k + 0.37f) / K;
        // Rows: v where all K samples are mortar separate the rows of tiles.
        std::vector<char> full(N);
        for (int j = 0; j < N; j++)
        {
            float v = (j + 0.5f) / N;
            bool m = true;
            for (int k = 0; k < K && m; k++) { if (!TilesEval(tex, sc, us[k], v, c)) return false; m = TilesSame(c, mortar); }
            full[j] = m ? 1 : 0;
        }
        std::vector<float> bands, tiles;   // [v0 v1 first count], [u0 u1 r g b]
        for (int j = 0; j < N; )
        {
            if (full[j]) { j++; continue; }
            int ja = j;
            while (j < N && !full[j]) j++;
            int jb = j - 1;
            float e[2];
            for (int side = 0; side < 2; side++)
            {
                if ((side == 0 && ja == 0) || (side == 1 && jb == N - 1)) { e[side] = side ? 1.0f : 0.0f; continue; }
                // Bisect between the last sample in the row and the mortar line beyond it.
                float in = side ? (jb + 0.5f) / N : (ja + 0.5f) / N;
                float outv = side ? (jb + 1.5f) / N : (ja - 0.5f) / N;
                for (int it = 0; it < 24; it++)
                {
                    float mid = 0.5f * (in + outv);
                    bool m = true;
                    for (int k = 0; k < K && m; k++) { TilesEval(tex, sc, us[k], mid, c); m = TilesSame(c, mortar); }
                    if (m) outv = mid; else in = mid;
                }
                e[side] = in;
            }
            float v0 = e[0], v1 = e[1], vm = 0.5f * (v0 + v1);
            int first = (int)tiles.size() / 5;
            // Tiles along the middle of the row.
            std::vector<char> mu(N);
            for (int i = 0; i < N; i++) { TilesEval(tex, sc, (i + 0.5f) / N, vm, c); mu[i] = TilesSame(c, mortar) ? 1 : 0; }
            for (int i = 0; i < N; )
            {
                if (mu[i]) { i++; continue; }
                int ia = i;
                while (i < N && !mu[i]) i++;
                int ib = i - 1;
                float ue[2];
                for (int side = 0; side < 2; side++)
                {
                    if ((side == 0 && ia == 0) || (side == 1 && ib == N - 1)) { ue[side] = side ? 1.0f : 0.0f; continue; }
                    float in = side ? (ib + 0.5f) / N : (ia + 0.5f) / N;
                    float outv = side ? (ib + 1.5f) / N : (ia - 0.5f) / N;
                    for (int it = 0; it < 24; it++)
                    {
                        float mid = 0.5f * (in + outv);
                        TilesEval(tex, sc, mid, vm, c);
                        if (TilesSame(c, mortar)) outv = mid; else in = mid;
                    }
                    ue[side] = in;
                }
                float um = 0.5f * (ue[0] + ue[1]);
                AColor tc, c2;
                TilesEval(tex, scc, um, vm, tc);
                // One colour per tile (else the pattern is not plain tiles).
                float du = 0.25f * (ue[1] - ue[0]), dv = 0.25f * (v1 - v0);
                for (int q = 0; q < 4; q++)
                {
                    TilesEval(tex, scc, um + ((q & 1) ? du : -du), vm + ((q & 2) ? dv : -dv), c2);
                    if (!TilesSame(c2, tc)) { GrLog(_T("    Tiles: colour changes within a tile - baked")); return false; }
                }
                float rec[5] = { ue[0], ue[1], tc.r, tc.g, tc.b };
                tiles.insert(tiles.end(), rec, rec + 5);
                if (tiles.size() / 5 > 8192) { GrLog(_T("    Tiles: more than 8192 tiles - baked")); return false; }
            }
            float brec[4] = { v0, v1, (float)first, (float)(tiles.size() / 5 - first) };
            bands.insert(bands.end(), brec, brec + 4);
        }
        int nb = (int)bands.size() / 4;
        if (nb == 0 || tiles.empty()) { GrLog(_T("    Tiles: no rows of tiles found - baked")); return false; }
        std::vector<float> S(bands);
        S.insert(S.end(), tiles.begin(), tiles.end());
        for (int b = 0; b < nb; b++)
        {
            float vm = 0.5f * (S[b * 4] + S[b * 4 + 1]);
            int first = (int)S[b * 4 + 2], cnt = (int)S[b * 4 + 3];
            int ty = (int)((1.0f - vm) * n); ty = ty < 0 ? 0 : (ty >= n ? n - 1 : ty);
            for (int j = 0; j < cnt; j++)
            {
                float* p = &S[nb * 4 + (first + j) * 5];
                int tx = (int)(0.5f * (p[0] + p[1]) * n); tx = tx < 0 ? 0 : (tx >= n ? n - 1 : tx);
                unsigned int px = img[(size_t)ty * n + tx];
                p[2] = (px & 255) / 255.0f; p[3] = ((px >> 8) & 255) / 255.0f; p[4] = ((px >> 16) & 255) / 255.0f;
            }
        }
        // Strong fade / colour variance: Scanline renders those tiles differently
        // from the colours Max's map returns when sampled (measured: Fade 0.3
        // came out about twice as strong; Fade 0.05 matches), and only the bake
        // reproduces Scanline. Tiles varying by more than 12% are baked.
        {
            float lo = 1e30f, hi = 0.0f;
            for (size_t k = 0; k < tiles.size() / 5; k++)
            {
                const float* p = &S[nb * 4 + k * 5];
                float l = 0.2126f * p[2] + 0.7152f * p[3] + 0.0722f * p[4];
                if (TilesSame(AColor(p[2], p[3], p[4], 1.0f), mortar)) continue;   // holes
                lo = rtMinf(lo, l); hi = rtMaxf(hi, l);
            }
            if (hi > 0.0f && (hi - lo) > 0.12f * hi)
            {
                GrLog(_T("    Tiles: strong fade or colour variance (tiles vary by %.0f%%) - baked, as Scanline shades it"), 100.0f * (hi - lo) / hi);
                return false;
            }
        }
        // Check the layout against that pass at random texels (away from edges,
        // where Max's filter blends).
        int bad = 0;
        unsigned int seed = 12345u;
        const int NC = 4096;
        for (int k = 0; k < NC; k++)
        {
            seed = seed * 1664525u + 1013904223u; int x = (int)((seed >> 8) % (unsigned int)n);
            seed = seed * 1664525u + 1013904223u; int y = (int)((seed >> 8) % (unsigned int)n);
            float u = (x + 0.5f) / n, v = 1.0f - (y + 0.5f) / n;
            AColor here = TilesLookup(S, nb, mortar, u, v);
            float e = 3.0f / n;
            if (!TilesSame(here, TilesLookup(S, nb, mortar, u + e, v)) || !TilesSame(here, TilesLookup(S, nb, mortar, u - e, v)) ||
                !TilesSame(here, TilesLookup(S, nb, mortar, u, v + e)) || !TilesSame(here, TilesLookup(S, nb, mortar, u, v - e)))
                continue;
            unsigned int px = img[(size_t)y * n + x];
            float d = rtMaxf(fabsf((px & 255) / 255.0f - here.r), rtMaxf(fabsf(((px >> 8) & 255) / 255.0f - here.g), fabsf(((px >> 16) & 255) / 255.0f - here.b)));
            if (d > 1.5f / 255.0f) bad++;
        }
        if (bad > NC / 500)
        {
            GrLog(_T("    Tiles: layout does not match Max at %d of %d points (not plain rows of tiles?) - baked"), bad, NC);
            return false;
        }
        ConstOp(pc, reg + 1, Color(mortar.r, mortar.g, mortar.b));
        o.op = RT_OP_TILES; o.a = reg + 1; o.coord = RT_PC_UV; o.tile = 1 | 2;
        o.flags = nb;
        for (size_t k = 0; k < S.size(); k++)
        {
            if (k % 18 == 0) { RtProcOp d; InitOp(d); d.op = RT_OP_DATA; d.dst = reg; extra.push_back(d); }
            RtProcOp& d = extra.back();
            int j = (int)(k % 18);
            if (j < 12) d.m[j] = S[k]; else d.p[j - 12] = S[k];
        }
        GrLog(_T("    Tiles on the GPU: %d rows, %d tiles, layout read from Max (matches at %d of %d test points)"),
              nb, (int)tiles.size() / 5, NC - bad, NC);
        return true;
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
        std::vector<RtProcOp> extra;     // data ops that follow this op (Waves)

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
            // Alpha Source None: opaque (the texture is already made so).
            o.flags = BitmapOpaque(tex) ? 2 : 1;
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
        else if (id == Class_ID(OUTPUT_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            // No input map: Max outputs white.
            if (!PbTexmap(tex, _T("map1"), t) || !PbInt(tex, _T("map1Enabled"), t, 1))
                pc.ops.back().col = rtV(1.0f, 1.0f, 1.0f);
            StdTexoutGen* to = FindTexout(tex);
            if (!to) { pc.why = _T("Output map without its Output settings"); return false; }
            o.p[2] = to->GetOutAmt(t);
            if (to->GetFlag(TEXOUT_COLOR_MAP))
            {
                // A colour map curve: the whole rollout as a table, from Max itself.
                std::vector<AColor> y;
                for (int k = 0; k <= RT_CURVE_N; k++)
                {
                    float x = k < RT_CURVE_N ? k / (float)(RT_CURVE_N - 1) : 2.0f;
                    y.push_back(to->Filter(AColor(x, x, x, 1.0f)));
                }
                CurveOp(o, y, reg, extra);
                o.a = reg + 1;
                o.flags = to->GetAlphaFromRGB() ? 4 : 0;
            }
            else
            {
            o.op = RT_OP_OUTPUT; o.a = reg + 1;
            o.flags = (to->GetInvert() ? 1 : 0) | (to->GetClamp() ? 2 : 0) | (to->GetAlphaFromRGB() ? 4 : 0);
            o.p[0] = to->GetRGBAmt(t);
            o.p[1] = to->GetRGBOff(t);
            }
        }
        else if (id == Class_ID(TINT_CLASS_ID, 0))
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1Enabled"), reg + 1, depth)) return false;
            if (!PbTexmap(tex, _T("map1"), t) || !PbInt(tex, _T("map1Enabled"), t, 1))
                pc.ops.back().col = rtV(1.0f, 1.0f, 1.0f);
            Color R = PbColor(tex, _T("red"), t, Color(1, 0, 0)), G = PbColor(tex, _T("green"), t, Color(0, 1, 0));
            Color B = PbColor(tex, _T("blue"), t, Color(0, 0, 1));
            o.op = RT_OP_TINT; o.a = reg + 1;
            o.p[0] = R.r; o.p[1] = R.g; o.p[2] = R.b; o.p[3] = G.r; o.p[4] = G.g; o.p[5] = G.b;
            o.col = rtV(B.r, B.g, B.b);
        }
        else if (_tcsicmp(cls.data(), _T("Color Correction")) == 0)
        {
            const bool advanced = PbInt(tex, _T("lightnessMode"), t, 0) != 0;
            Texmap* sub = PbTexmap(tex, _T("map"), t);
            if (sub) { if (!Node(pc, sub, reg + 1, depth + 1)) return false; }
            else ConstOp(pc, reg + 1, PbColor(tex, _T("color"), t, Color(0.5f, 0.5f, 0.5f)));
            int mode = PbInt(tex, _T("rewireMode"), t, 0);
            int rr = 0, rg = 1, rb = 2, ra = 3;
            if (mode == 1) { rr = rg = rb = 8; }
            else if (mode == 2) { rr = 4; rg = 5; rb = 6; }
            else if (mode == 3)
            {
                rr = PbInt(tex, _T("rewireR"), t, 0); rg = PbInt(tex, _T("rewireG"), t, 1);
                rb = PbInt(tex, _T("rewireB"), t, 2); ra = PbInt(tex, _T("rewireA"), t, 3);
            }
            o.op = RT_OP_CCORRECT; o.a = reg + 1;
            o.flags = (rr & 15) | ((rg & 15) << 4) | ((rb & 15) << 8) | ((ra & 15) << 12);
            o.p[0] = PbFloat(tex, _T("hueShift"), t, 0.0f);
            o.p[1] = PbFloat(tex, _T("saturation"), t, 0.0f) / 100.0f;
            Color tint = PbColor(tex, _T("tint"), t, Color(1, 1, 1));
            o.p[2] = rtCcHue(rtV(tint.r, tint.g, tint.b));
            o.p[3] = PbFloat(tex, _T("tintStrength"), t, 0.0f) / 100.0f;
            if (!advanced)
            {
                o.p[4] = PbFloat(tex, _T("brightness"), t, 0.0f) / 100.0f;
                o.p[5] = PbFloat(tex, _T("contrast"), t, 0.0f) / 100.0f;
            }
            else
            {
                // Advanced lightness (gain, gamma, pivot, lift): first the hue and
                // saturation part as above, then a table of what Max does to greys.
                std::vector<AColor> y;
                if (!LightnessTable(tex, y)) { pc.why = _T("Color Correction's Advanced lightness could not be read"); return false; }
                o.dst = reg;
                pc.ops.push_back(o);
                InitOp(o);
                o.dst = reg;
                CurveOp(o, y, reg, extra);
                o.a = reg; o.p[2] = 1.0f;
            }
        }
        else if (id == Class_ID(COMPOSITE_CLASS_ID, 0))
        {
            // Layers bottom to top, each blended over the result so far
            // (register reg), then premultiplied as Max does.
            IParamBlock2 *pbM, *pbK, *pbV, *pbKV, *pbB, *pbO;
            ParamID idM, idK, idV, idKV, idB, idO;
            int n = PbTabCount(tex, _T("mapList"), pbM, idM);
            int nk = PbTabCount(tex, _T("mask"), pbK, idK);
            int nv = PbTabCount(tex, _T("mapEnabled"), pbV, idV);
            int nkv = PbTabCount(tex, _T("maskEnabled"), pbKV, idKV);
            int nb = PbTabCount(tex, _T("blendMode"), pbB, idB);
            int no = PbTabCount(tex, _T("opacity"), pbO, idO);
            RtProcOp clr; InitOp(clr); clr.op = RT_OP_CONST; clr.dst = reg; clr.col = rtV(0, 0, 0); clr.alpha = 0.0f;
            pc.ops.push_back(clr);
            for (int i = 0; i < n; i++)
            {
                Texmap* m = pbM->GetTexmap(idM, t, i);
                bool vis = i < nv ? pbV->GetInt(idV, t, i) != 0 : true;
                float op = i < no ? pbO->GetFloat(idO, t, i) : 100.0f;
                op = op < 0.0f ? 0.0f : (op > 100.0f ? 100.0f : op);
                if (!m || !vis || op <= 0.0f) continue;
                if (!Node(pc, m, reg + 1, depth + 1)) return false;
                RtProcOp L; InitOp(L);
                L.op = RT_OP_COMPLAYER; L.dst = reg; L.a = reg; L.b = reg + 1;
                Texmap* mk = i < nk ? pbK->GetTexmap(idK, t, i) : NULL;
                bool mkOn = i < nkv ? pbKV->GetInt(idKV, t, i) != 0 : true;
                if (mk && mkOn)
                {
                    if (!Node(pc, mk, reg + 2, depth + 1)) return false;
                    L.c = reg + 2;
                }
                L.flags = i < nb ? pbB->GetInt(idB, t, i) : 0;
                L.p[0] = op / 100.0f;
                pc.ops.push_back(L);
            }
            o.op = RT_OP_PREMUL; o.a = reg;
        }
        else if (_tcsicmp(cls.data(), _T("Speckle")) == 0 || _tcsicmp(cls.data(), _T("Stucco")) == 0)
        {
            bool speckle = _tcsicmp(cls.data(), _T("Speckle")) == 0;
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1On"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2On"), reg + 2, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            float size = PbFloat(tex, _T("size"), t, speckle ? 60.0f : 20.0f);
            if (size == 0.0f) size = 0.0001f;
            float k = speckle ? 10.0f / size : 1.0f / size;
            for (int j = 0; j < 12; j++) o.m[j] *= k;
            o.a = reg + 1; o.b = reg + 2;
            if (speckle) o.op = RT_OP_SPECKLE;
            else
            {
                o.op = RT_OP_STUCCO;
                o.p[0] = PbFloat(tex, _T("threshold"), t, 0.5f);
                o.p[1] = PbFloat(tex, _T("thickness"), t, 0.15f);
            }
            pc.approx = true;
            pc.note = speckle ? _T("speckle: same look as Max, not identical") : _T("stucco: same look as Max, not identical");
        }
        else if (_tcsicmp(cls.data(), _T("Waves")) == 0)
        {
            if (!Input(pc, tex, _T("color1"), _T("map1"), _T("map1On"), reg + 1, depth)) return false;
            if (!Input(pc, tex, _T("color2"), _T("map2"), _T("map2On"), reg + 2, depth)) return false;
            if (!Coords3D(pc, tex, o)) return false;
            int count = PbInt(tex, _T("numWaveSets"), t, 3);
            if (count < 0) count = 0;
            if (count > 60) { pc.why = _T("more than 60 wave sets"); return false; }
            float size = PbFloat(tex, _T("waveRadius"), t, 800.0f);
            float minp = PbFloat(tex, _T("waveLenMin"), t, 5.0f), maxp = PbFloat(tex, _T("waveLenMax"), t, 50.0f);
            int type = PbInt(tex, _T("distribution"), t, 0);
            MsRand rng((unsigned int)PbInt(tex, _T("randomSeed"), t, 30159));
            o.op = RT_OP_WAVES; o.a = reg + 1; o.b = reg + 2;
            o.flags = count;
            o.p[0] = PbFloat(tex, _T("amplitude"), t, 1.0f);
            o.p[1] = PbFloat(tex, _T("phase"), t, 0.0f);
            o.p[2] = maxp;
            // The wave centres and periods, exactly as Max's ReInit makes them.
            for (int i = 0; i < count; i++)
            {
                if (i % 3 == 0) { RtProcOp d; InitOp(d); d.op = RT_OP_DATA; d.dst = reg; extra.push_back(d); }
                float c0 = rng.Frand();
                float c1 = (type == 0) ? rng.Frand() : 0.0f;
                float c2 = rng.Frand();
                float dd = size / sqrtf(c0 * c0 + c1 * c1 + c2 * c2);
                float period = ((float)rng.Next() / 32768.0f) * (maxp - minp) + minp;
                float rate = sqrtf(maxp / period);
                float vals[5] = { c0 * dd, c1 * dd, c2 * dd, period, rate };
                RtProcOp& d = extra.back();
                for (int j = 0; j < 5; j++)
                {
                    int k = (i % 3) * 5 + j;
                    if (k < 12) d.m[k] = vals[j]; else d.p[k - 12] = vals[j];
                }
            }
        }
        else if (_tcsstr(cls.data(), _T("Occlusion")) != NULL)
        {
            // mental ray's Ambient/Reflective Occlusion map: traced by GPU Render.
            if (PbInt(tex, _T("reflective"), t, 0)) { pc.why = _T("reflective occlusion is not supported"); return false; }
            ConstOp(pc, reg + 1, PbColor(tex, _T("dark"), t, Color(0, 0, 0)));
            ConstOp(pc, reg + 2, PbColor(tex, _T("bright"), t, Color(1, 1, 1)));
            o.op = RT_OP_AO; o.a = reg + 1; o.b = reg + 2;
            int smp = PbInt(tex, _T("samples"), t, 16);
            o.flags = smp < 1 ? 1 : (smp > 8 ? 8 : smp);
            o.p[0] = PbFloat(tex, _T("max_distance"), t, 0.0f);
            o.p[1] = rtClamp01(PbFloat(tex, _T("spread"), t, 0.8f));
            pc.approx = true;
            pc.note.printf(_T("ambient occlusion, %d rays per point, distance %.1f"), o.flags, o.p[0]);
        }
        else if (_tcsicmp(cls.data(), _T("Tiles")) == 0 && TilesLayout(pc, tex, o, reg, extra))
        {
            // laid out above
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
        if ((o.coord != RT_PC_UV || tex->GetTheXYZGen()) && pc.unit == 0.0f)
        {
            // World length of one map unit (for bump), from the transform's scale.
            float s = 0.0f;
            for (int r = 0; r < 3; r++)
                s += sqrtf(o.m[r * 4] * o.m[r * 4] + o.m[r * 4 + 1] * o.m[r * 4 + 1] + o.m[r * 4 + 2] * o.m[r * 4 + 2]);
            pc.unit = s > 0.0f ? 3.0f / s : 0.0f;
            if (o.coord == RT_PC_UV) pc.unit = -pc.unit;        // in UV units
        }
        pc.ops.push_back(o);
        pc.ops.insert(pc.ops.end(), extra.begin(), extra.end());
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
        sh.object = -1; sh.tag = -1;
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
            sf.object = -1; sf.inst = -1; sf.e1 = tri.e1; sf.e2 = tri.e2;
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
        if (IsVRay(tex))
        {
            GrLog(_T("    map %s: V-Ray map, not supported - skipped"), Describe(tex).data());
            return SLOT_NONE;
        }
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
        if (!force2Side) m.flags |= RT_MF_ONESIDED;
        int id = Add(m, -1, NULL);
        byWire[wire] = id;
        return id;
    }

    // --- Materials made of other materials ---
    int mixDepth;
    // One more layer: sub covers base by m's amount (m: mix settings only).
    int AddMix(Mtl* mtl, RtMaterial mix, int base, int sub)
    {
        const RtMaterial a = out[base], b = out[sub];
        RtMaterial m = a;                      // what simple code sees: the first material
        m.mixKind = mix.mixKind; m.mixA = base; m.mixB = sub;
        m.mixAmt = mix.mixAmt; m.mixLo = mix.mixLo; m.mixHi = mix.mixHi; m.mixMap = mix.mixMap;
        // (Glow is found by hitting it, not sampled: which part glows isn't known here.)
        m.selfIllum = rtV(0.0f, 0.0f, 0.0f); m.selfIllumAmt = 0.0f; InitSlot(m.emissionMap);
        m.flags = mix.flags & (RT_MF_MIXCURVE | RT_MF_MIXLOCAL);
        if ((a.flags & b.flags) & RT_MF_ONESIDED && mix.mixKind != RT_MIX_DOUBLE) m.flags |= RT_MF_ONESIDED;
        if (!rtIsOpaque(a) || !rtIsOpaque(b) || a.opacFall > 0.0f || b.opacFall > 0.0f) m.flags |= RT_MF_VARY;
        m.opacFall = 0.0f;
        int cs = mix.priority;                 // the mask's channel + 1 (borrowed field)
        m.priority = a.priority > b.priority ? a.priority : b.priority;
        int ch = channel[base] >= 0 ? channel[base] : (channel[sub] >= 0 ? channel[sub] : cs - 1);
        if ((channel[sub] >= 0 && channel[sub] != ch) || (cs > 0 && cs - 1 != ch))
            GrLog(_T("    %s: its materials use different map channels - only channel %d is supported"), Describe(mtl).data(), ch);
        Texmap* vm = vertexMap[base] ? vertexMap[base] : vertexMap[sub];
        if (vertexMap[base] && vertexMap[sub] && vertexMap[base] != vertexMap[sub])
            GrLog(_T("    %s: two different maps evaluated per vertex are not supported - the first is used"), Describe(mtl).data());
        int id = Add(m, ch, vm);
        geomFlags[id] = geomFlags[base];
        return id;
    }
    // The material for a slot of a mix (NULL: black).
    int SubMtl(Mtl* sub) { return sub ? ForFace(sub, 0, 0) : FromWireColor(0); }

    // Blend, Double Sided, Top/Bottom, Composite, Shellac. -1: not one of them.
    int FromMix(Mtl* mtl)
    {
        const Class_ID c = mtl->ClassID();
        TSTR cls;
        mtl->GetClassName(cls);
        const bool blend = c == Class_ID(MIXMAT_CLASS_ID, 0), dbl = c == Class_ID(DOUBLESIDED_CLASS_ID, 0), top = c == Class_ID(CMTL_CLASS_ID, 0);
        const bool shellac = _tcsicmp(cls.data(), _T("Shellac")) == 0, comp = c == Class_ID(1641811159, 325323510);
        if (!blend && !dbl && !top && !shellac && !comp) return -1;
        if (mixDepth >= 4)
        {
            GrLog(_T("    %s: more than 4 materials inside each other are not supported - rendered black"), Describe(mtl).data());
            return FromWireColor(0);
        }
        mixDepth++;
        RtMaterial mix;
        InitMaterial(mix);
        int id = -1;
        GrLog(_T("  material %s"), Describe(mtl).data());
        if (comp)
        {
            IParamBlock2 *pm, *pe, *pt, *pa; ParamID im, ie, it, ia;
            int n = PbTabCount(mtl, _T("materialList"), pm, im);
            int ne = PbTabCount(mtl, _T("mapEnables"), pe, ie), nt = PbTabCount(mtl, _T("mixType"), pt, it), na = PbTabCount(mtl, _T("amount"), pa, ia);
            Interval iv = FOREVER;
            for (int i = 0; i < n; i++)
            {
                Mtl* s = NULL;
                int on = 1, type = 2; float amt = 100.0f;
                pm->GetValue(im, t, s, iv, i);
                if (i > 0)
                {
                    if (i - 1 < ne) pe->GetValue(ie, t, on, iv, i - 1);
                    if (i - 1 < nt) pt->GetValue(it, t, type, iv, i - 1);
                    if (i - 1 < na) pa->GetValue(ia, t, amt, iv, i - 1);
                }
                if (!s || !on) continue;
                int sub = SubMtl(s);
                if (id < 0) { id = sub; continue; }
                if (type == 1) GrLog(_T("    %s: Subtractive Opacity is not supported - mixed in instead"), Describe(mtl).data());
                mix.mixKind = RT_MIX_BLEND; mix.mixAmt = rtClamp01(amt * 0.01f);
                id = AddMix(mtl, mix, id, sub);
            }
            if (id < 0) id = FromWireColor(0);
        }
        else
        {
            Mtl *a = mtl->GetSubMtl(0), *b = mtl->GetSubMtl(1);
            bool onA = shellac || PbInt(mtl, _T("map1Enabled"), t, 1) != 0, onB = shellac || PbInt(mtl, _T("map2Enabled"), t, 1) != 0;
            if (blend)
            {
                mix.mixKind = RT_MIX_BLEND;
                mix.mixAmt = PbPercent(mtl, _T("mixAmount"), t, 0.0f);
                Texmap* mask = mtl->GetSubTexmap(0);
                if (mask && PbInt(mtl, _T("maskEnabled"), t, 1))
                {
                    int ch = -1;
                    if (Slot(mask, 1.0f, mix.mixMap, ch) == SLOT_3D)
                    {
                        InitSlot(mix.mixMap);
                        GrLog(_T("    mask %s: 3D maps that the GPU can't evaluate are not supported here - ignored"), Describe(mask).data());
                    }
                    mix.priority = ch + 1;
                    if (PbInt(mtl, _T("useCurve"), t, 0))
                    {
                        mix.flags |= RT_MF_MIXCURVE;
                        mix.mixLo = PbFloat(mtl, _T("lower"), t, 0.25f);
                        mix.mixHi = rtMaxf(PbFloat(mtl, _T("upper"), t, 0.75f), mix.mixLo + 1e-4f);
                    }
                }
            }
            else if (dbl) { mix.mixKind = RT_MIX_DOUBLE; mix.mixAmt = PbPercent(mtl, _T("translucency"), t, 0.0f); }
            else if (top)
            {
                mix.mixKind = RT_MIX_TOPBOTTOM;
                mix.mixLo = 2.0f * PbPercent(mtl, _T("position"), t, 0.5f) - 1.0f;
                mix.mixHi = PbPercent(mtl, _T("blend"), t, 0.0f);
                if (PbInt(mtl, _T("coordinates"), t, 0) == 1) mix.flags |= RT_MF_MIXLOCAL;
            }
            else { mix.mixKind = RT_MIX_ADD; mix.mixAmt = PbPercent(mtl, _T("shellacColorBlend"), t, 0.0f); }
            int ia = SubMtl(onA ? a : NULL), ib = SubMtl(onB ? b : NULL);
            if (blend && !onA && a) id = ib;
            else if (blend && !onB) id = ia;
            else id = AddMix(mtl, mix, ia, ib);
            GrLog(_T("    %s of two materials, amount %.2f%s"), cls.data(), mix.mixAmt, rtSlotOn(mix.mixMap) ? _T(" (from the mask)") : _T(""));
        }
        mixDepth--;
        return id;
    }

    // Matte/Shadow: shows the background, and the shadows that fall on it.
    int FromMatte(Mtl* mtl)
    {
        RtMaterial m;
        InitMaterial(m);
        m.flags = RT_MF_MATTE;
        if (PbInt(mtl, _T("receiveShadows"), t, 1)) m.flags |= RT_MF_MATTESHADOW;
        if (PbInt(mtl, _T("affectAlpha"), t, 1)) m.flags |= RT_MF_MATTEALPHA;
        if (PbInt(mtl, _T("opaqueAlpha"), t, 0)) m.flags |= RT_MF_OPAQUEALPHA;
        m.matteBright = rtClamp01(PbFloat(mtl, _T("shadowBrightness"), t, 0.0f));
        m.diffuse = ToRt(PbColor(mtl, _T("color"), t, Color(0.0f, 0.0f, 0.0f)));
        if (!force2Side) m.flags |= RT_MF_ONESIDED;
        GrLog(_T("  material %s: matte%s"), Describe(mtl).data(), (m.flags & RT_MF_MATTESHADOW) ? _T(", receives shadows") : _T(""));
        if (mtl->GetSubTexmap(0)) GrLog(_T("    %s: its reflection map is not supported - ignored"), Describe(mtl).data());
        return Add(m, -1, NULL);
    }

    // An enabled map of a material whose parameters have names: name and name_on / Enable.
    Texmap* NamedMap(Mtl* mtl, const TCHAR* name, const TCHAR* on)
    {
        return PbInt(mtl, on, t, 1) ? PbTexmap(mtl, name, t) : NULL;
    }
    void ColorSlot(Texmap* tx, RtMaterial& m, int& uvChannel, Texmap*& vmap)
    {
        if (tx && Slot(tx, 1.0f, m.diffuseMap, uvChannel) == SLOT_3D)
        {
            PrepareTexmap(tx, t);
            vmap = tx;
            m.vertexDiffuseAmt = 1.0f;
        }
    }
    void BumpSlot(Texmap* tx, float amt, RtMaterial& m, int& uvChannel)
    {
        if (tx && !NormalBump(tx, amt, m, uvChannel) && Slot(tx, 1.0f, m.bumpMap, uvChannel) == SLOT_TEXTURE)
        {
            m.bumpAmount = amt;
            if (m.bumpMap.proc >= 0 && !HasXYZ(tx)) m.flags |= RT_MF_BUMP2D;
        }
    }

    // What only this material has (RtScene::matExtra).
    static RtMatExtra NewExtra()
    {
        RtMatExtra x;
        memset(&x, 0, sizeof(x));
        InitSlot(x.reflColMap); InitSlot(x.reflGlossMap); InitSlot(x.refrColMap); InitSlot(x.refrGlossMap); InitSlot(x.addMap);
        x.filmIor = 1.33f; x.flakeAlpha = 0.01f; x.flakeSize = 1.0f;
        x.edgeBias = x.litBias = x.diffBias = 1.0f;
        return x;
    }
    void SetExtra(RtMaterial& m, const RtMatExtra& x) { data.matExtra.push_back(x); m.extra = (int)data.matExtra.size(); }

    // The first of these colours that has a map (mental ray: name + "_shader",
    // switched by name + "_connected") gives the material its colour.
    bool MrColorMap(Mtl* mtl, const TCHAR* const* names, int n, RtMaterial& m, int& uvChannel, Texmap*& vmap)
    {
        for (int i = 0; i < n; i++)
        {
            TSTR s(names[i]), c(names[i]);
            s += _T("_shader"); c += _T("_connected");
            IParamBlock2* pb; ParamID id;
            if (!PbFind(mtl, s.data(), pb, id) || !PbInt(mtl, c.data(), t, 1)) continue;
            Texmap* tx = pb->GetParameterType(id) == TYPE_TEXMAP ? pb->GetTexmap(id, t) : NULL;
            if (!tx) continue;
            GrLog(_T("    colour from the map in %s"), names[i]);
            ColorSlot(tx, m, uvChannel, vmap);
            return true;
        }
        return false;
    }

    // Ink 'n Paint, and mental ray's car paint and subsurface materials.
    // False: not one of them.
    bool FromToonOrMr(Mtl* mtl, RtMaterial& m, int& uvChannel, Texmap*& vmap)
    {
        const Class_ID c = mtl->ClassID();
        if (c == Class_ID(27793050, 1295605925))                   // Ink 'n Paint
        {
            RtMatExtra x = NewExtra();
            x.flags = RT_X_INK;
            m.selfIllum = rtV(0.0f, 0.0f, 0.0f); m.selfIllumAmt = 0.0f; m.specLevel = 0.0f;
            m.diffuse = ToRt(PbColor(mtl, _T("paint_color"), t, Color(0.31f, 0.65f, 0.82f)));
            m.opacity = PbInt(mtl, _T("paint_on"), t, 1) ? 1.0f : 0.0f;
            if (m.opacity < 1.0f) m.flags |= RT_MF_VARY;
            x.paintLevels = PbInt(mtl, _T("paint_levels"), t, 2);
            x.shadeAmt = PbPercent(mtl, _T("shade_amt"), t, 0.7f);
            x.shadeCol = ToRt(PbColor(mtl, _T("shade_color"), t, Color(0.16f, 0.31f, 0.39f)));
            if (!PbInt(mtl, _T("shade_amt_on"), t, 1)) x.flags |= RT_X_SHADECOL;
            if (PbInt(mtl, _T("spec_on"), t, 0)) x.flags |= RT_X_INKSPEC;
            x.inkSpecCol = ToRt(PbColor(mtl, _T("spec_color"), t, Color(1.0f, 1.0f, 1.0f)));
            x.inkSpecExp = powf(2.0f, 1.0f + 10.0f * PbPercent(mtl, _T("spec_gloss"), t, 0.5f));
            if (PbInt(mtl, _T("ink_on"), t, 1))
            {
                // One width: Max varies it with the light when asked to.
                float w0 = PbFloat(mtl, _T("min_ink_width"), t, 2.0f), w1 = PbFloat(mtl, _T("max_ink_width"), t, 4.0f);
                bool vary = PbInt(mtl, _T("ink_auto_vary_on"), t, 0) != 0;
                x.inkWidth = rtMaxf(vary ? 0.75f * w0 + 0.25f * w1 : w0, 0.5f);
                x.inkCol = ToRt(PbColor(mtl, PbInt(mtl, _T("out_ink_on"), t, 1) ? _T("color1") : _T("smgroup_edge_ink_color"), t, Color(0.0f, 0.0f, 0.0f)));
                x.flags |= RT_X_INKLINES;
            }
            if (PbInt(mtl, _T("paint_map_on"), t, 0)) ColorSlot(PbTexmap(mtl, _T("paint_map"), t), m, uvChannel, vmap);
            if (PbInt(mtl, _T("bump_map_on"), t, 0)) BumpSlot(PbTexmap(mtl, _T("bump_map"), t), PbPercent(mtl, _T("bump_map_amt"), t, 0.3f), m, uvChannel);
            const TCHAR* skip[] = { _T("spec_map"), _T("shade_color_map"), _T("width_map"), _T("out_ink_map"), _T("matid_map"), _T("smgroup_edge_map") };
            for (int k = 0; k < 6; k++)
                if (PbTexmap(mtl, skip[k], t)) GrLog(_T("    %s: map in %s is not supported - ignored"), Describe(mtl).data(), skip[k]);
            GrLog(_T("    Ink 'n Paint: %d paint levels, ink %.1f pixels wide"), x.paintLevels, x.inkWidth);
            SetExtra(m, x);
            return true;
        }
        if (c.PartA() != 2004030991) return false;                 // (made of mental ray shaders)
        const ULONG b = c.PartB();
        if (b == (ULONG)1427207310)                                // Car Paint
        {
            RtMatExtra x = NewExtra();
            float dw = PbFloat(mtl, _T("diffuse_weight"), t, 1.0f), fw = PbFloat(mtl, _T("flake_weight"), t, 1.0f);
            m.model = RT_MODEL_PBR;
            m.selfIllum = rtV(0.0f, 0.0f, 0.0f); m.selfIllumAmt = 0.0f; m.opacity = 1.0f;
            m.diffuse = ToRt(PbColor(mtl, _T("base_color"), t, Color(0.8f, 0.1f, 0.0f))) * dw;
            m.roughness = 0.0f;
            const TCHAR* cn[1] = { _T("base_color") };
            MrColorMap(mtl, cn, 1, m, uvChannel, vmap);
            x.flags = RT_X_CAR;
            x.edgeCol = ToRt(PbColor(mtl, _T("edge_color"), t, Color(0.0f, 0.0f, 0.0f))) * dw;
            x.litCol = ToRt(PbColor(mtl, _T("lit_color"), t, Color(0.6f, 0.0f, 0.2f))) * dw;
            x.edgeBias = rtMaxf(PbFloat(mtl, _T("edge_color_bias"), t, 1.0f), 0.01f);
            x.litBias = rtMaxf(PbFloat(mtl, _T("lit_color_bias"), t, 8.0f), 0.01f);
            x.diffBias = rtMaxf(PbFloat(mtl, _T("diffuse_bias"), t, 1.5f), 0.01f);
            x.spec1Col = ToRt(PbColor(mtl, _T("spec"), t, Color(1.0f, 1.0f, 1.0f))) * PbFloat(mtl, _T("spec_weight"), t, 0.2f);
            x.spec2Col = ToRt(PbColor(mtl, _T("spec_sec"), t, Color(1.0f, 1.0f, 1.0f))) * PbFloat(mtl, _T("spec_sec_weight"), t, 0.3f);
            x.spec1Exp = PbFloat(mtl, _T("spec_exp"), t, 60.0f); x.spec2Exp = PbFloat(mtl, _T("spec_sec_exp"), t, 25.0f);
            // Flakes glint in the lights (and mirror their surroundings when Reflect is set).
            float fe = rtMaxf(PbFloat(mtl, _T("flake_exp"), t, 45.0f), 1.0f);
            x.flakes = fw > 0.0f ? rtClamp01(PbFloat(mtl, _T("flake_density"), t, 0.5f)) : 0.0f;
            x.flakeSize = rtMaxf(PbFloat(mtl, _T("flake_scale"), t, 0.12f), 1e-4f);
            x.flakeTilt = 0.35f * PbFloat(mtl, _T("flake_strength"), t, 0.8f);
            x.flakeAlpha = sqrtf(2.0f / (fe + 2.0f));
            // (a power lobe's strength as the same lobe spread by its width)
            x.flakeCol = ToRt(PbColor(mtl, _T("flake_color"), t, Color(1.0f, 1.0f, 1.0f))) * (fw * 4.0f * x.flakeAlpha * x.flakeAlpha);
            if (PbFloat(mtl, _T("flake_reflect"), t, 0.0f) > 0.0f) x.flags |= RT_X_FLAKEENV;
            m.reflCol = ToRt(PbColor(mtl, _T("reflection_color"), t, Color(1.0f, 1.0f, 1.0f)));
            m.refl0 = PbFloat(mtl, _T("reflection_base_weight"), t, 0.2f);
            m.refl90 = rtMaxf(m.refl0 + (PbFloat(mtl, _T("reflection_edge_weight"), t, 1.0f) - m.refl0) * 0.75f, 1e-4f);
            GrLog(_T("    car paint: flakes %.2f, %.3g units; reflectivity %.2f to %.2f"), x.flakes, x.flakeSize, m.refl0, m.refl90);
            SetExtra(m, x);
            return true;
        }
        const bool fast = b == (ULONG)-1422106089, skin = b == (ULONG)-1775007863 || b == (ULONG)-1775015108, phys = b == (ULONG)1313706113;
        if (fast || skin || phys)                                  // SSS Fast, SSS Fast Skin, SSS Physical
        {
            // As GPU PBR with subsurface scattering: the layers' colours laid over each
            // other (their Screen compositing), and their average radius.
            m.model = RT_MODEL_PBR;
            m.selfIllum = rtV(0.0f, 0.0f, 0.0f); m.selfIllumAmt = 0.0f; m.opacity = 1.0f;
            RtVec3 rest = rtV(1.0f, 1.0f, 1.0f);
            float r = 0.0f, rw = 0.0f, scale = PbFloat(mtl, _T("scale_conversion"), t, 1.0f);
            if (phys)
            {
                IParamBlock2* pb; ParamID id;
                Point3 ab(0.1f, 0.1f, 0.1f), sc(1.0f, 1.0f, 1.0f);
                Interval iv = FOREVER;
                if (PbFind(mtl, _T("absorption_coeff"), pb, id)) pb->GetValue(id, t, ab, iv);
                if (PbFind(mtl, _T("scattering_coeff"), pb, id)) pb->GetValue(id, t, sc, iv);
                float g = PbFloat(mtl, _T("scattering_anisotropy"), t, 0.8f), k[3];
                for (int i = 0; i < 3; i++)
                {
                    // The colour a thick piece has (diffusion theory).
                    float s1 = sc[i] * (1.0f - g), a1 = s1 / rtMaxf(s1 + ab[i], 1e-6f);
                    k[i] = 0.5f * a1 * (1.0f + expf(-4.0f / 3.0f * sqrtf(3.0f * (1.0f - a1)))) * expf(-sqrtf(3.0f * (1.0f - a1)));
                }
                m.diffuse = ToRt(PbColor(mtl, _T("transmission"), t, Color(0.8f, 0.8f, 0.8f)) * Color(k[0], k[1], k[2]) + PbColor(mtl, _T("material"), t, Color(0.1f, 0.1f, 0.1f)));
                r = 1.0f / rtMaxf((ab.x + ab.y + ab.z + (sc.x + sc.y + sc.z) * (1.0f - g)) / 3.0f * rtMaxf(scale, 1e-6f), 1e-6f);
                rw = 1.0f;
            }
            else
            {
                const TCHAR* n[4] = { _T("diffuse"), _T("front_sss"), _T("mid_sss"), _T("back_sss") };
                for (int i = 0; i < 4; i++)
                {
                    TSTR a(n[i]), w(n[i]), d(n[i]);
                    a += _T("_color"); w += _T("_weight"); d += _T("_radius");
                    Color cc = PbColor(mtl, a.data(), t, Color(0.0f, 0.0f, 0.0f));
                    float ww = PbFloat(mtl, w.data(), t, 0.0f);
                    TSTR sh(a); sh += _T("_shader");
                    if (PbTexmap(mtl, sh.data(), t)) cc = Color(1.0f, 1.0f, 1.0f);     // (times the map, below)
                    rest = rest * rtV(1.0f - rtClamp01(cc.r * ww), 1.0f - rtClamp01(cc.g * ww), 1.0f - rtClamp01(cc.b * ww));
                    if (i > 0) { r += ww * PbFloat(mtl, d.data(), t, 0.0f); rw += ww; }
                }
                float ow = skin ? PbFloat(mtl, _T("overall_weight"), t, 1.0f) : 1.0f;
                m.diffuse = (rtV(1.0f, 1.0f, 1.0f) - rest) * ToRt(PbColor(mtl, _T("overall_color"), t, Color(1.0f, 1.0f, 1.0f))) * ow;
                if (scale > 0.0f) r /= scale;
            }
            // Negative: only with Global Illumination, else a plain surface of that colour (see Render).
            m.sssRadius = rw > 0.0f ? -0.5f * r / rw : 0.0f;        // (their radius is how far light spreads, ours a step)
            float e = skin ? PbFloat(mtl, _T("primary_shinyness"), t, 5.0f) : PbFloat(mtl, _T("exponent"), t, 33.0f);
            m.roughness = phys ? 0.5f : powf(2.0f / (rtMaxf(e, 1.0f) + 2.0f), 0.25f);
            float sp = skin ? PbFloat(mtl, _T("primary_weight"), t, 0.3f) : (phys ? 0.0f : 0.5f);
            m.refl0 = 0.12f * sp; m.refl90 = rtMaxf(skin ? 0.5f * PbFloat(mtl, _T("primary_edge_weight"), t, 0.8f) : sp, 1e-4f);
            m.reflCol = ToRt(skin ? PbColor(mtl, _T("primary_spec_color"), t, Color(1.0f, 1.0f, 1.0f)) : PbColor(mtl, _T("Specular"), t, Color(1.0f, 1.0f, 1.0f)));
            const TCHAR* cn[5] = { _T("overall_color"), _T("front_sss_color"), _T("mid_sss_color"), _T("diffuse_color"), _T("transmission") };
            if (MrColorMap(mtl, cn, 5, m, uvChannel, vmap))
            {
                RtMatExtra x = NewExtra();
                x.flags = RT_X_TINT; x.litCol = m.diffuse;
                m.diffuse = rtV(1.0f, 1.0f, 1.0f);
                SetExtra(m, x);
            }
            // Its bump: a "Bump (3dsmax)" shader that holds the map.
            if (Texmap* bs = PbTexmap(mtl, _T("bump"), t))
                BumpSlot(PbTexmap(bs, _T("map"), t), 0.3f * PbFloat(bs, _T("multiplier"), t, 1.0f), m, uvChannel);
            GrLog(_T("    mental ray subsurface as GPU PBR: colour %.2f %.2f %.2f, scattering distance %.3g (needs Global Illumination)"),
                  m.extra ? data.matExtra.back().litCol.x : m.diffuse.x, m.extra ? data.matExtra.back().litCol.y : m.diffuse.y,
                  m.extra ? data.matExtra.back().litCol.z : m.diffuse.z, -m.sssRadius);
            return true;
        }
        return false;
    }

    // Arch & Design (mental ray), Architectural and Raytrace, as GPU PBR settings
    // (Raytrace without transparency: as Standard, for its highlight). False: not one of them.
    bool FromOtherMtl(Mtl* mtl, RtMaterial& m, int& uvChannel, Texmap*& vmap)
    {
        TSTR cls;
        mtl->GetClassName(cls);
        const Class_ID c = mtl->ClassID();
        if (c == Class_ID(1890604853, 1242969684) || c == Class_ID(332471230, 1763586103) || c == Class_ID(655953908, 849023086))
        {
            // (What the material says about itself is only for the viewport.)
            m.opacity = 1.0f; m.selfIllum = rtV(0.0f, 0.0f, 0.0f); m.selfIllumAmt = 0.0f;
        }
        if (c == Class_ID(1890604853, 1242969684))        // Arch & Design (mi)
        {
            Color diff = PbColor(mtl, _T("diff_color"), t, Color(0.5f, 0.5f, 0.5f)) * PbFloat(mtl, _T("diff_weight"), t, 1.0f);
            float refl = rtClamp01(PbFloat(mtl, _T("refl_weight"), t, 0.6f)), refr = rtClamp01(PbFloat(mtl, _T("refr_weight"), t, 0.0f));
            float g = rtClamp01(PbFloat(mtl, _T("refl_gloss"), t, 1.0f)), gt = rtClamp01(PbFloat(mtl, _T("refr_gloss"), t, 1.0f));
            Color rc = PbColor(mtl, _T("refl_color"), t, Color(1.0f, 1.0f, 1.0f)), tc = PbColor(mtl, _T("refr_color"), t, Color(1.0f, 1.0f, 1.0f));
            bool metal = PbInt(mtl, _T("refl_metal"), t, 0) != 0;
            m.model = RT_MODEL_PBR;
            m.diffuse = ToRt(diff);
            m.ior = PbFloat(mtl, _T("refr_ior"), t, 1.4f);
            m.refl0 = PbFloat(mtl, _T("refl_func_low"), t, 0.2f) * refl;
            m.refl90 = PbFloat(mtl, _T("refl_func_high"), t, 1.0f) * refl;
            if (PbInt(mtl, _T("refl_func_fresnel"), t, 0))
            {
                float f = (m.ior - 1.0f) / rtMaxf(m.ior + 1.0f, 1e-3f);
                m.refl0 = f * f * refl; m.refl90 = refl;
            }
            m.refl90 = rtMaxf(m.refl90, 1e-4f);
            m.reflCol = ToRt(rc);
            if (metal) m.flags |= RT_MF_REFLMETAL;
            m.roughness = GlossToRough(g);
            m.transmission = refr;
            m.flags |= RT_MF_TRANSCOL;
            m.transCol = ToRt(tc);
            m.transRough = GlossToRough(gt);
            if (PbInt(mtl, _T("refr_trans_on"), t, 0) && refr > 0.0f)
            {
                // Its translucency takes a share of the transparency.
                float w = rtClamp01(PbFloat(mtl, _T("refr_transw"), t, 0.5f)) * refr;
                m.translMix = w;
                m.translucent = ToRt(PbColor(mtl, _T("refr_transc"), t, Color(0.7f, 0.5f, 0.2f))) * w;
                m.transmission = refr * (1.0f - rtClamp01(PbFloat(mtl, _T("refr_transw"), t, 0.5f)));
            }
            if (PbInt(mtl, _T("self_illum_on"), t, 0))
            {
                RtVec3 e = ToRt(PbColor(mtl, _T("self_illum_color_filter"), t, Color(1.0f, 1.0f, 1.0f)));
                if (!PbInt(mtl, _T("self_illum_color_mode"), t, 1)) e = e * rtFireColor(PbFloat(mtl, _T("self_illum_color_kelvin"), t, 6500.0f));
                float s = PbInt(mtl, _T("self_illum_int_mode"), t, 1)
                        ? PbFloat(mtl, _T("self_illum_int_physical"), t, 1500.0f) * kEmitScale * gMrPhysBoost
                        : PbFloat(mtl, _T("self_illum_int_arbitrary"), t, 1.0f);
                m.selfIllum = e * s; m.emissionStrength = s;
                Slot(NamedMap(mtl, _T("self_illum_map"), _T("self_illum_map_on")), 1.0f, m.emissionMap, uvChannel);
            }
            float an = PbFloat(mtl, _T("anisotropy"), t, 1.0f);
            if (an > 0.0f && fabsf(an - 1.0f) > 0.01f)
            {
                m.anisotropy = rtMinf(0.95f, 1.0f - rtMinf(an, 1.0f / an));
                m.anisoRotation = (PbFloat(mtl, _T("anisoangle"), t, 0.0f) + (an < 1.0f ? 0.25f : 0.0f)) * 6.2831853f;      // (measured)
            }
            ColorSlot(NamedMap(mtl, _T("diff_color_map"), _T("diff_color_map_on")), m, uvChannel, vmap);
            Slot(NamedMap(mtl, _T("cutout_map"), _T("cutout_map_on")), 1.0f, m.opacityMap, uvChannel);
            BumpSlot(NamedMap(mtl, _T("bump_map"), _T("bump_map_on")), PbFloat(mtl, _T("bump_map_amt"), t, 0.3f), m, uvChannel);
            // Its extras.
            RtMatExtra x = NewExtra();
            bool extra = false;
            if (PbInt(mtl, _T("opts_round_corners_on"), t, 0))
            {
                x.roundR = PbFloat(mtl, _T("opts_round_corners_radius"), t, 0.0f);
                if (PbInt(mtl, _T("opts_round_corners_any_mtl"), t, 0)) x.flags |= RT_X_ROUNDANY;
                extra = extra || x.roundR > 0.0f;
                GrLog(_T("    round corners, radius %.3g"), x.roundR);
            }
            if (PbInt(mtl, _T("opts_ao_on"), t, 0))
            {
                x.flags |= RT_X_AO;
                x.aoDist = PbFloat(mtl, _T("opts_ao_distance"), t, 4.0f);
                if (x.aoDist <= 0.0f) x.aoDist = 1e10f;
                x.aoDark = ToRt(PbColor(mtl, _T("opts_ao_dark"), t, Color(0.2f, 0.2f, 0.2f)));
                x.aoAmbient = PbInt(mtl, _T("opts_ao_use_global_ambient"), t, 0) ? rtV(0.0f, 0.0f, 0.0f)
                            : ToRt(PbColor(mtl, _T("opts_ao_ambient"), t, Color(0.0f, 0.0f, 0.0f)));
                extra = true;
                GrLog(_T("    ambient occlusion within %.3g"), x.aoDist);
            }
            float fd = PbFloat(mtl, _T("refl_falloff_dist"), t, 0.0f);
            if (PbInt(mtl, _T("refl_falloff_on"), t, 0) && fd > 0.0f)
            {
                x.flags |= RT_X_REFLDIST; x.reflDist = fd;
                if (PbInt(mtl, _T("refl_falloff_color_on"), t, 0))
                {
                    x.flags |= RT_X_REFLDISTCOL;
                    x.reflDistCol = ToRt(PbColor(mtl, _T("refl_falloff_color"), t, Color(0.2f, 0.2f, 0.2f)));
                }
                extra = true;
            }
            fd = PbFloat(mtl, _T("refr_falloff_dist"), t, 0.0f);
            if (PbInt(mtl, _T("refr_falloff_on"), t, 0) && fd > 0.0f)
            {
                // Light is lost inside: to the colour after that distance, or to nearly nothing.
                Color fc = PbInt(mtl, _T("refr_falloff_color_on"), t, 0) ? PbColor(mtl, _T("refr_falloff_color"), t, Color(0.2f, 0.2f, 0.2f)) : Color(0.02f, 0.02f, 0.02f);
                m.absorb = rtV(powf(rtMaxf(fc.r, 1e-4f), 1.0f / fd), powf(rtMaxf(fc.g, 1e-4f), 1.0f / fd), powf(rtMaxf(fc.b, 1e-4f), 1.0f / fd));
            }
            x.diffRough = 0.72f * rtClamp01(PbFloat(mtl, _T("diff_rough"), t, 0.0f));    // (measured)
            extra = extra || x.diffRough > 0.0f;
            if (refr > 0.0f && PbInt(mtl, _T("opts_skip_inside"), t, 1)) m.flags |= RT_MF_SKIPINSIDE;
            // Thin-walled: light goes straight through.
            if (PbInt(mtl, _T("opts_1sided"), t, 0)) m.ior = 1.0f;
            if (PbInt(mtl, _T("opts_backface_cull"), t, 0)) m.flags |= RT_MF_ONESIDED;
            Slot(NamedMap(mtl, _T("refl_color_map"), _T("refl_color_map_on")), 1.0f, x.reflColMap, uvChannel);
            Slot(NamedMap(mtl, _T("refl_gloss_map"), _T("refl_gloss_map_on")), 1.0f, x.reflGlossMap, uvChannel);
            Slot(NamedMap(mtl, _T("refr_color_map"), _T("refr_color_map_on")), 1.0f, x.refrColMap, uvChannel);
            Slot(NamedMap(mtl, _T("refr_gloss_map"), _T("refr_gloss_map_on")), 1.0f, x.refrGlossMap, uvChannel);
            Slot(NamedMap(mtl, _T("add_color_map"), _T("add_color_map_on")), 1.0f, x.addMap, uvChannel);
            if (m.translMix > 0.0f)
                if (Texmap* tm = NamedMap(mtl, _T("refr_transc_map"), _T("refr_transc_map_on"))) TranslMap(tm, 1.0f, m, uvChannel);
            extra = extra || rtSlotOn(x.reflColMap) || rtSlotOn(x.reflGlossMap) || rtSlotOn(x.refrColMap) || rtSlotOn(x.refrGlossMap) || rtSlotOn(x.addMap);
            if (extra) SetExtra(m, x);
            const TCHAR* skip[] = { _T("diff_rough_map"), _T("refr_ior_map"), _T("refr_transw_map"), _T("anisotropy_map"), _T("anisoangle_map"), _T("environment_map"),
                                    _T("refl_falloff_color_map"), _T("refr_falloff_color_map"), _T("ao_dark_map"), _T("ao_ambient_map"), _T("radius_map"), _T("displacement_map") };
            for (int k = 0; k < 12; k++)
                if (PbTexmap(mtl, skip[k], t)) GrLog(_T("    %s: map in %s is not supported - ignored"), Describe(mtl).data(), skip[k]);
            GrLog(_T("    as GPU PBR: reflectivity %.2f to %.2f, roughness %.2f, transparency %.2f (IOR %.2f)%s"), m.refl0, m.refl90, m.roughness, refr, m.ior, metal ? _T(", metal") : _T(""));
            return true;
        }
        if (c == Class_ID(332471230, 1763586103))         // Architectural
        {
            m.model = RT_MODEL_PBR;
            m.diffuse = ToRt(PbColor(mtl, _T("Diffuse"), t, Color(0.6f, 0.6f, 0.6f)));
            m.ior = PbFloat(mtl, _T("ior"), t, 1.5f);
            float f = (m.ior - 1.0f) / rtMaxf(m.ior + 1.0f, 1e-3f);
            float shin = rtClamp01(PbPercent(mtl, _T("shininess"), t, 0.0f));
            m.refl0 = f * f; m.refl90 = 1.0f; m.reflCol = rtV(1.0f, 1.0f, 1.0f);
            // Measured from Scanline: the surroundings are mirrored from shininess 50
            // on; the highlight gets wider below 100.
            m.roughness = 0.45f * powf(1.0f - shin, 1.3f);
            m.reflDim = 1.0f - rtSmoothstep(0.5f, 1.0f, shin);
            m.transmission = rtClamp01(PbPercent(mtl, _T("transparency"), t, 0.0f));
            m.translMix = rtClamp01(PbPercent(mtl, _T("Translucency"), t, 0.0f));
            m.translucent = rtV(m.translMix, m.translMix, m.translMix);
            float lum = PbFloat(mtl, _T("luminance"), t, 0.0f);
            m.selfIllum = m.diffuse * (lum * kEmitScale);
            ColorSlot(NamedMap(mtl, _T("diffuseMap"), _T("diffuseMapEnable")), m, uvChannel, vmap);
            Slot(NamedMap(mtl, _T("cutoutMap"), _T("cutoutMapEnable")), PbPercent(mtl, _T("cutoutMapAmount"), t, 1.0f), m.opacityMap, uvChannel);
            BumpSlot(NamedMap(mtl, _T("bumpMap"), _T("bumpMapEnable")), PbPercent(mtl, _T("bumpMapAmount"), t, 1.0f), m, uvChannel);
            const TCHAR* skip[] = { _T("filterMap"), _T("shininessMap"), _T("luminanceMap"), _T("translucencyMap"), _T("intensityMap") };
            for (int k = 0; k < 5; k++)
                if (PbTexmap(mtl, skip[k], t)) GrLog(_T("    %s: map in %s is not supported - ignored"), Describe(mtl).data(), skip[k]);
            GrLog(_T("    as GPU PBR: reflectivity %.2f, roughness %.2f, transparency %.2f (IOR %.2f), luminance %.0f cd/m2"), m.refl0, m.roughness, m.transmission, m.ior, lum);
            return true;
        }
        if (c == Class_ID(655953908, 849023086))          // Raytrace
        {
            OldParams p(mtl);
            if (!p.pb) return false;
            Color diff = p.Col(_T("Diffuse"), t, Color(0.5f, 0.5f, 0.5f)), spec = p.Col(_T("Spec. Color"), t, Color(1.0f, 1.0f, 1.0f));
            // Reflect: a colour, or an amount (Reflect Color On: 0 amount, 1 colour, 2 Fresnel).
            int rmode = (int)p.Num(_T("Reflect Color On"), t, 1.0f), tmode = (int)p.Num(_T("Transparency Color On"), t, 1.0f);
            float ra = p.Num(_T("Reflect amount"), t, 0.0f), ta = p.Num(_T("Transparency Amount"), t, 0.0f);
            if (ra > 1.0f) ra *= 0.01f;
            if (ta > 1.0f) ta *= 0.01f;
            Color refl = rmode == 0 ? Color(ra, ra, ra) : p.Col(_T("Reflect"), t, Color(0.0f, 0.0f, 0.0f));
            Color trans = tmode == 0 ? Color(ta, ta, ta) : p.Col(_T("Transparecy"), t, Color(0.0f, 0.0f, 0.0f));
            float rm = rtMax3(ToRt(refl)), tm = rtClamp01(rtMax3(ToRt(trans)));
            float level = p.Num(_T("Specular Level"), t, 50.0f), gloss = p.Num(_T("Glossiness"), t, 40.0f);
            if (level > 10.0f) level *= 0.01f;          // (kept as fractions, shown as percent)
            if (gloss > 1.0f) gloss *= 0.01f;
            m.ior = p.Num(_T("Index of Refraction"), t, 1.55f);
            m.selfIllum = ToRt(p.Col(_T("Luminosity"), t, Color(0.0f, 0.0f, 0.0f)));
            m.selfIllumAmt = 0.0f;
            m.opacity = 1.0f;
            if (tm > 0.0f)
            {
                m.model = RT_MODEL_PBR;
                m.diffuse = ToRt(diff);
                m.transmission = tm;
                m.flags |= RT_MF_TRANSCOL;
                m.transCol = ToRt(trans) * (1.0f / tm);
                m.transRough = 0.0f; m.roughness = 0.0f;
                float f = (m.ior - 1.0f) / rtMaxf(m.ior + 1.0f, 1e-3f);
                m.refl0 = rtMaxf(rm, rmode == 2 || rm <= 0.0f ? f * f : 0.0f);
                m.refl90 = rtMaxf(1.0f * (rmode == 2 ? 1.0f : m.refl0), 1e-4f); m.reflCol = rm > 0.0f ? ToRt(refl) * (1.0f / rm) : rtV(1.0f, 1.0f, 1.0f);
            }
            else
            {
                m.diffuse = ToRt(diff) * (1.0f - rtClamp01(rm));
                m.specular = rm > 0.0f ? ToRt(refl) * (1.0f / rm) : ToRt(spec);
                m.specLevel = level * 0.82f;            // (both measured: probes/mtl_refs.ms, "ray")
                m.specExp = 1.8f * powf(2.0f, 1.0f + 10.0f * rtClamp01(gloss));
                m.reflectAmt = rtClamp01(rm);
                m.opacity = 1.0f;
            }
            for (int k = 0; k < mtl->NumSubTexmaps(); k++)
            {
                Texmap* tx = mtl->GetSubTexmap(k);
                if (!tx || !mtl->SubTexmapOn(k)) continue;
                TSTR n = mtl->GetSubTexmapSlotName(k);
                if (_tcsnicmp(n.data(), _T("Diffuse"), 7) == 0) ColorSlot(tx, m, uvChannel, vmap);
                else if (_tcsnicmp(n.data(), _T("Bump"), 4) == 0) BumpSlot(tx, PbPercent(mtl, _T("bumpMapAmount"), t, 0.3f), m, uvChannel);
                else if (_tcsnicmp(n.data(), _T("Opacity"), 7) == 0) Slot(tx, 1.0f, m.opacityMap, uvChannel);
                else GrLog(_T("    %s: map in %s is not supported - ignored"), Describe(mtl).data(), n.data());
            }
            GrLog(_T("    Raytrace: reflect %.2f, transparency %.2f (IOR %.2f)"), rm, tm, m.ior);
            return true;
        }
        return false;
    }
    // Glossiness (mental ray's, Architectural's shininess) as roughness (matched by eye and
    // measure against their own renderers: tests\probes\mtl_refs.ms).
    static float GlossToRough(float g)
    {
        float k = 1.0f - g;
        return k * (0.3f + 0.7f * k * k);
    }

    int FromMtl(Mtl* mtl)
    {
        std::map<Mtl*, int>::iterator it = byMtl.find(mtl);
        if (it != byMtl.end()) return it->second;

        Interval valid = FOREVER;
        mtl->Update(t, valid);
        {
            int id = mtl->ClassID() == Class_ID(MATTE_CLASS_ID, 0) ? FromMatte(mtl) : FromMix(mtl);
            if (id >= 0)
            {
                byMtl[mtl] = id;
                if (mtl->GetGBufID()) data.matGbuf[id] = mtl->GetGBufID();
                return id;
            }
        }

        RtMaterial m;
        InitMaterial(m);
        Color diffuse = mtl->GetDiffuse();
        float shin = mtl->GetShininess();        // glossiness, 0..1
        Color si = mtl->GetSelfIllumColor();
        if (si.r + si.g + si.b <= 0.0f)
            si = diffuse * mtl->GetSelfIllum();
        // Standard, Self-Illumination as an amount: the diffuse colour (its
        // map included) replaces that share of the lighting, as in Max.
        // As a colour it is added (si above).
        if (mtl->ClassID() == Class_ID(DMTL_CLASS_ID, 0) && !mtl->GetSelfIllumColorOn())
        {
            m.selfIllumAmt = mtl->GetSelfIllum();
            si = diffuse * m.selfIllumAmt;
        }

        m.diffuse   = ToRt(diffuse);
        m.specular  = ToRt(mtl->GetSpecular());
        m.specLevel = mtl->GetShinStr();
        m.selfIllum = ToRt(si);
        m.specExp   = powf(2.0f, 1.0f + 10.0f * shin);
        m.opacity   = 1.0f - mtl->GetXParency();

        int uvChannel = -1;
        Texmap* vmap = NULL;
        unsigned char gflags = 0;
        GrLog(_T("  material %s"), Describe(mtl).data());
        curIor = 1.5f;
        if (mtl->ClassID() == Class_ID(DMTL_CLASS_ID, 0))
            curIor = static_cast<StdMat2*>(mtl)->GetIOR(t);
        else if (mtl->ClassID() == GPUPBR_CLASS_ID && mtl->GetParamBlock(0))
            curIor = PbFloat(mtl, _T("ior"), t, 1.5f);

        if (IsVRay(mtl))
        {
            m.diffuse = rtV(0.5f, 0.5f, 0.5f);
            m.specLevel = 0.0f;
            m.selfIllum = rtV(0.0f, 0.0f, 0.0f);
            m.opacity = 1.0f;
            GrLog(_T("    %s: V-Ray material, not supported - rendered grey"), Describe(mtl).data());
        }
        else if (mtl->ClassID() == GPUPBR_CLASS_ID && mtl->GetParamBlock(0))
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
            Color absCol(1.0f, 1.0f, 1.0f);
            float absDist = 100.0f;
            pb->GetValue(pbr_absorb_color, t, absCol, iv);
            pb->GetValue(pbr_absorb_dist, t, absDist, iv);
            float transl = 0.0f;
            Color translCol(1.0f, 1.0f, 1.0f);
            pb->GetValue(pbr_transl, t, transl, iv);
            pb->GetValue(pbr_transl_color, t, translCol, iv);
            float aniso = 0.0f, anRot = 0.0f;
            pb->GetValue(pbr_aniso, t, aniso, iv);
            pb->GetValue(pbr_aniso_rot, t, anRot, iv);
            if (aniso > 0.0f)
            {
                m.anisotropy = rtMinf(aniso, 1.0f);
                m.anisoRotation = anRot * 3.14159265f / 180.0f;
                GrLog(_T("    anisotropy %.2f, rotation %.0f deg"), aniso, anRot);
            }
            float sheen = 0.0f, coat = 0.0f, coatRough = 0.0f, sss = 0.0f, disp = 0.0f;
            pb->GetValue(pbr_sheen, t, sheen, iv);
            pb->GetValue(pbr_coat, t, coat, iv);
            pb->GetValue(pbr_coat_rough, t, coatRough, iv);
            pb->GetValue(pbr_sss_radius, t, sss, iv);
            pb->GetValue(pbr_dispersion, t, disp, iv);
            m.sheen = sheen; m.coat = coat; m.coatAlpha = coatRough * coatRough;
            m.sssRadius = sss; m.dispersion = disp;
            int prio = 0;
            pb->GetValue(pbr_priority, t, prio, iv);
            m.priority = prio;
            // Flakes, thin film, hair.
            float flakes = 0.0f, flakeSize = 0.1f, film = 0.0f, filmVary = 0.0f;
            int hair = 0;
            pb->GetValue(pbr_flakes, t, flakes, iv);
            pb->GetValue(pbr_flake_size, t, flakeSize, iv);
            pb->GetValue(pbr_film, t, film, iv);
            pb->GetValue(pbr_film_vary, t, filmVary, iv);
            pb->GetValue(pbr_hair, t, hair, iv);
            if (flakes > 0.0f || film > 0.0f || hair > 0)
            {
                RtMatExtra x = NewExtra();
                x.flakes = rtClamp01(flakes); x.flakeSize = rtMaxf(flakeSize, 1e-4f);
                x.flakeTilt = 0.35f; x.flakeAlpha = 0.04f;
                x.flakeCol = ToRt(base) * 0.4f + rtV(0.5f, 0.5f, 0.5f);
                x.flags |= RT_X_FLAKEENV;
                x.filmNm = film; x.filmVary = filmVary;
                x.hair = hair < 0 ? 0 : (hair > 2 ? 2 : hair);
                SetExtra(m, x);
                GrLog(_T("    flakes %.2f (%.3g units), thin film %.0f nm, hair %d"), flakes, flakeSize, film, x.hair);
            }
            if (prio > 0) GrLog(_T("    nesting priority %d"), prio);
            if (sheen > 0.0f || coat > 0.0f || sss > 0.0f || disp > 0.0f)
                GrLog(_T("    sheen %.2f, coat %.2f (rough %.2f), subsurface %.3g, dispersion %.3f"), sheen, coat, coatRough, sss, disp);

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
            // Absorption: absCol is reached after absDist, so per scene
            // unit the light left is absCol^(1 / absDist).
            if (trans > 0.0f && (absCol.r < 1.0f || absCol.g < 1.0f || absCol.b < 1.0f) && absDist > 0.0f)
            {
                float k = 1.0f / absDist;
                m.absorb = rtV(powf(rtMaxf(absCol.r, 1e-4f), k), powf(rtMaxf(absCol.g, 1e-4f), k),
                               powf(rtMaxf(absCol.b, 1e-4f), k));
                GrLog(_T("    absorption: colour %.2f %.2f %.2f after %.1f units"), absCol.r, absCol.g, absCol.b, absDist);
            }
            if (transl > 0.0f)
            {
                transl = rtMinf(transl, 1.0f);
                m.translMix = transl;
                m.translucent = ToRt(translCol) * transl;
                GrLog(_T("    translucency %.2f, tint %.2f %.2f %.2f"), transl, translCol.r, translCol.g, translCol.b);
            }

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
            if (transl > 0.0f && (tx = pb->GetTexmap(pbr_transl_map, t)) != NULL)
                TranslMap(tx, 1.0f, m, uvChannel);

            GrLog(_T("    PBR: metallic %.2f, roughness %.2f, transmission %.2f, emission x%.2f, normal map %s"),
                  metal, rough, trans, estr, rtSlotOn(m.normalMap) ? _T("yes") : _T("no"));
        }
        else if (FromOtherMtl(mtl, m, uvChannel, vmap) || FromToonOrMr(mtl, m, uvChannel, vmap)) {}
        else if (mtl->ClassID() == Class_ID(DMTL_CLASS_ID, 0))
        {
            StdMat2* sm = static_cast<StdMat2*>(mtl);
            Texmap* tex; float amt;
            if (sm->GetWire())
            {
                m.flags |= RT_MF_WIRE | RT_MF_VARY | (sm->GetWireUnits() ? RT_MF_WIREUNITS : 0);
                m.wireSize = sm->GetWireSize(t);
            }
            m.opacFall = rtClamp01(sm->GetOpacFalloff(t));
            if (m.opacFall > 0.0f) m.flags |= RT_MF_VARY | (sm->GetFalloffOut() ? RT_MF_FALLOUT : 0);
            if (sm->IsFaceted()) gflags |= MG_FACETED;
            if (sm->GetFaceMap()) { gflags |= MG_FACEMAP; }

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
            if (GetSlot(sm, ID_SP, tex, amt) && Slot(tex, amt, m.metalMap, uvChannel) == SLOT_TEXTURE)
                m.flags |= RT_MF_STDMAPS;
            if (GetSlot(sm, ID_SH, tex, amt) && Slot(tex, amt, m.roughMap, uvChannel) == SLOT_TEXTURE)
                m.flags |= RT_MF_STDMAPS;
            if (GetSlot(sm, ID_SI, tex, amt) && Slot(tex, amt, m.emissionMap, uvChannel) == SLOT_TEXTURE && !mtl->GetSelfIllumColorOn())
                m.flags |= RT_MF_SIMAP;
            if (GetSlot(sm, ID_FI, tex, amt))
                GrLog(_T("    %s: map in Filter Color is not supported - ignored"), Describe(mtl).data());
            if (GetSlot(sm, ID_RL, tex, amt) && !IsRayMap(tex))
                GrLog(_T("    %s: map %s in Reflection is not supported (only Raytrace, Reflect/Refract and Flat Mirror) - ignored"), Describe(mtl).data(), Describe(tex).data());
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
                {
                    m.bumpAmount = amt;
                    // Scanline's bump strength for our own versions of its
                    // maps, measured close up (no pixel averaging): regular
                    // and fractal Noise match; turbulence and Smoke are 1.47,
                    // Dent 2.9 times stronger, Cellular 0.8 times.
                    TSTR cn;
                    tex->GetClassName(cn);
                    if (_tcsicmp(cn.data(), _T("Noise")) == 0)
                    {
                        if (PbInt(tex, _T("type"), t, 0) == 2) m.bumpAmount *= 1.47f;
                    }
                    else if (_tcsicmp(cn.data(), _T("Smoke")) == 0) m.bumpAmount *= 1.47f;
                    else if (_tcsicmp(cn.data(), _T("Dent")) == 0) m.bumpAmount *= 2.9f;
                    else if (_tcsicmp(cn.data(), _T("Cellular")) == 0) m.bumpAmount *= 0.8f;
                    if (m.bumpMap.proc >= 0 && !HasXYZ(tex)) m.flags |= RT_MF_BUMP2D;
                }
            }
            // Translucent Shader: light from behind shows through in the
            // translucent colour.
            if (Shader* sh = sm->GetShader())
            {
                TSTR shn; sh->GetClassName(shn);
                if (_tcsicmp(shn.data(), _T("Metal")) == 0 && !GetSlot(sm, ID_DI, tex, amt) && !(m.flags & RT_MF_STDMAPS))
                {
                    // Metal (SDK sample stdmtl.cpp): the level is taken from the
                    // diffuse, the highlight has the diffuse colour (Beckmann).
                    float r = rtMaxf(1.0f - shin, 0.03f);
                    m.specular = m.diffuse;
                    m.diffuse = m.diffuse * (1.0f - rtClamp01(m.specLevel));
                    m.specExp = 2.0f / (r * r);
                    m.specLevel *= 0.159f / (r * r);
                }
                Color tc = PbColor(sh, _T("translucentColor"), t, Color(0.0f, 0.0f, 0.0f));
                Texmap* tmap = NULL; float tamt = 0.0f;
                // Its map channel has no standard ID: find it by name.
                for (int ch = 0; ch < sm->NumSubTexmaps(); ch++)
                {
                    TSTR nm = sm->GetSubTexmapSlotName(ch);
                    if (_tcsstr(nm.data(), _T("Translucent")) && sm->GetSubTexmap(ch) && sm->MapEnabled(ch))
                    {
                        tmap = sm->GetSubTexmap(ch);
                        tamt = sm->GetTexmapAmt(ch, t);
                        break;
                    }
                }
                if (tc.r > 0.0f || tc.g > 0.0f || tc.b > 0.0f || tmap)
                {
                    m.translucent = ToRt(tc);
                    GrLog(_T("    Translucent Shader: translucent colour %.2f %.2f %.2f"), tc.r, tc.g, tc.b);
                    if (tmap) TranslMap(tmap, tamt, m, uvChannel);
                }
            }
        }

        else
        {
            TSTR cls;
            mtl->GetClassName(cls);
            GrLog(_T("    %s: %s materials are not supported - only the diffuse colour is used"), Describe(mtl).data(), cls.data());
        }
        // Not 2-Sided: seen from the front only. Glass needs its back faces.
        if (m.model == RT_MODEL_STANDARD && m.refractAmt <= 0.0f && !force2Side && !IsVRay(mtl)
            && !(mtl->Requirements(-1) & MTLREQ_2SIDE))
            m.flags |= RT_MF_ONESIDED;

        GrLog(_T("    opacity %.2f, reflect %.2f, refract %.2f (IOR %.2f), bump %.2f, UV channel %d"),
              m.opacity, m.reflectAmt, m.refractAmt, m.ior, m.bumpAmount, uvChannel);
        // Anisotropy follows the UVs: channel 1 when no map chose one.
        if (m.model == RT_MODEL_PBR && m.anisotropy > 0.0f && uvChannel < 0)
            uvChannel = 1;
        int id = Add(m, uvChannel, vmap);
        byMtl[mtl] = id;
        geomFlags[id] = gflags;
        data.matGbuf[id] = mtl->GetGBufID();
        return id;
    }

    // A bump slot holding Max's Normal Bump map:
    // fills the normal map slot and returns true.
    bool NormalBump(Texmap* tex, float amt, RtMaterial& m, int& uvChannel)
    {
        if (!tex) return false;
        TSTR cls;
        tex->GetClassName(cls);
        if (_tcsicmp(cls.data(), _T("Normal Bump")) != 0) return false;
        Texmap* nm = PbTexmap(tex, _T("normal_map"), t);
        float mult = PbFloat(tex, _T("mult_spin"), t, 1.0f);
        if (PbInt(tex, _T("map1on"), t, 1) == 0) nm = NULL;
        if (nm && Slot(nm, 1.0f, m.normalMap, uvChannel) == SLOT_TEXTURE)
        {
            m.normalStrength = mult * amt;
            m.flipGreen = PbInt(tex, _T("flipgreen"), t, 0) ? 1 : 0;
            GrLog(_T("    normal map via %s: strength %.2f%s"), Describe(tex).data(), m.normalStrength,
                  m.flipGreen ? _T(", green flipped") : _T(""));
        }
        else
            GrLog(_T("    %s: no usable normal map"), Describe(tex).data());
        return true;
    }

    // An enabled map in a Standard material slot.
    // Translucency colour map. Maps evaluated per vertex (3D maps) are
    // only supported in the diffuse slot.
    void TranslMap(Texmap* tex, float amt, RtMaterial& m, int& uvChannel)
    {
        SlotResult r = (SlotResult)Slot(tex, amt, m.translMap, uvChannel);
        if (r == SLOT_TEXTURE)
            GrLog(_T("    translucency map: %s, amount %.2f"), tex->GetName().data(), amt);
        else if (r == SLOT_3D)
        {
            InitSlot(m.translMap);
            GrLog(_T("    translucency map %s: 3D maps are not supported here - ignored"), tex->GetName().data());
        }
    }

    bool GetSlot(StdMat2* sm, int stdID, Texmap*& tex, float& amt)
    {
        int ch = (int)sm->StdIDToChannel(stdID);
        if (ch < 0 || ch >= sm->NumSubTexmaps()) return false;
        tex = sm->GetSubTexmap(ch);
        if (!tex || !sm->MapEnabled(ch)) return false;
        amt = sm->GetTexmapAmt(ch, t);
        return true;
    }

    // A copy of material 'base' that casts no shadows (for objects with
    // Cast Shadows off), made once per material.
    std::map<int, int> noShadowOf;
    int Shadowless(int base)
    {
        std::map<int, int>::iterator it = noShadowOf.find(base);
        if (it != noShadowOf.end()) return it->second;
        RtMaterial m = out[base];
        m.noShadow = 1;
        int id = Add(m, channel[base], vertexMap[base]);
        data.matGbuf[id] = data.matGbuf[base];
        geomFlags[id] = geomFlags[base];
        noShadowOf[base] = id;
        return id;
    }

    // Material for one face. Multi/Sub-Object picks by material ID
    // (modulo the number of sub-materials). noShadow: the object's Cast
    // Shadows is off.
    int ForFace(Mtl* mtl, int matID, DWORD wire, bool noShadow = false)
    {
        int depth = 0;
        while (mtl && depth++ < 8)
        {
            Mtl* sub = NULL;
            if (mtl->IsMultiMtl())
            {
                int n = mtl->NumSubMtls();
                sub = n > 0 ? mtl->GetSubMtl(matID % n) : NULL;
                // Switched off in the Multi/Sub-Object material (its lists may be in another order).
                IParamBlock2 *pi, *pe; ParamID ii, ie;
                int ni = PbTabCount(mtl, _T("materialIDList"), pi, ii), ne = PbTabCount(mtl, _T("mapEnabled"), pe, ie);
                for (int k = 0; sub && k < ni && k < ne; k++)
                {
                    int id = 0, on = 1;
                    Interval iv = FOREVER;
                    pi->GetValue(ii, t, id, iv, k);
                    if (id != matID % n) continue;
                    pe->GetValue(ie, t, on, iv, k);
                    if (!on) sub = NULL;
                    break;
                }
            }
            else if (mtl->ClassID() == Class_ID(BAKE_SHELL_CLASS_ID, 0))       // Shell material: what it renders
                sub = mtl->GetSubMtl(PbInt(mtl, _T("renderMtlIndex"), t, 0));
            else break;
            if (!sub) { mtl = NULL; wire = 0; break; }      // an empty slot is black, as in Max
            mtl = sub;
        }
        int r = mtl ? FromMtl(mtl) : FromWireColor(wire);
        return noShadow ? Shadowless(r) : r;
    }
};

//---------------------------------------------------------------------
// Geometry
//---------------------------------------------------------------------
// Face Map: each face shows the whole map (from the Max SDK).
static void FaceMapUV(Face& f, Point3* tv)
{
    static const float ta[3][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 } }, tb[3][2] = { { 1, 1 }, { 0, 1 }, { 0, 0 } };
    int hid = 2;
    if (!(f.flags & EDGE_A)) hid = 0;
    else if (!(f.flags & EDGE_B)) hid = 1;
    int na = 2 - hid;
    bool a = f.v[(hid + 2) % 3] < f.v[hid];
    for (int i = 0; i < 3; i++)
    {
        tv[i] = a ? Point3(ta[na][0], ta[na][1], 0.0f) : Point3(tb[na][0], tb[na][1], 0.0f);
        na = (na + 1) % 3;
    }
}

// closeMesh / closeTm / closeOut (optional, motion blur of shape-changing
// objects): the same mesh at shutter close; its triangles go to closeOut,
// one for each triangle added to out.
static void ExportMesh(INode* node, Mesh& mesh, const Matrix3& tm, Mtl* mtl, DWORD wire,
                       MaterialTable& mats, RtSceneData& out, const Point3& camPosWorld,
                       const Mesh* closeMesh = NULL, const Matrix3* closeTm = NULL,
                       std::vector<RtTri>* closeOut = NULL, std::map<int, int>* matIdOf = NULL)
{
    const int nv = mesh.getNumVerts();
    const int nf = mesh.getNumFaces();
    if (nv == 0 || nf == 0) return;

    std::vector<RtVec3> wv(nv);
    for (int i = 0; i < nv; i++)
        wv[i] = ToRt(mesh.verts[i] * tm);
    // A mirrored transform (negative scale) turns the faces inside out:
    // take their corners in the other order, as Max does.
    const int ord[3] = { 0, tm.Parity() ? 2 : 1, tm.Parity() ? 1 : 2 };

    // Render elements (Object ID): which Max object this is.
    const int tag = out.AddTag(node ? node->GetGBufID() : 0, wire, node);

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
        fn[f] = rtCross(wv[fc.v[ord[1]]] - wv[fc.v[0]], wv[fc.v[ord[2]]] - wv[fc.v[0]]);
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
        RtVec3 p0 = wv[fc.v[0]], p1 = wv[fc.v[ord[1]]], p2 = wv[fc.v[ord[2]]];
        RtVec3 e1 = p1 - p0, e2 = p2 - p0;
        if (rtLength(rtCross(e1, e2)) <= 0.0f) continue;   // degenerate

        RtTri tri;
        tri.v0 = p0; tri.e1 = e1; tri.e2 = e2;
        tri.material = mats.ForFace(mtl, fc.getMatID(), wire, node && !node->CastShadows());
        if (matIdOf) (*matIdOf)[tri.material] = fc.getMatID();

        // Texture coordinates from the material's map channel.
        RtTriUV uv;
        memset(&uv, 0, sizeof(uv));
        int ch = mats.channel[tri.material];
        const int gflags = mats.geomFlags[tri.material];
        if (gflags & MaterialTable::MG_FACEMAP)
        {
            Point3 tv[3];
            FaceMapUV(fc, tv);
            uv.u0 = tv[0].x; uv.v0 = tv[0].y;
            uv.u1 = tv[ord[1]].x; uv.v1 = tv[ord[1]].y;
            uv.u2 = tv[ord[2]].x; uv.v2 = tv[ord[2]].y;
        }
        else if (ch >= 0 && mesh.mapSupport(ch) && mesh.mapFaces(ch) && mesh.mapVerts(ch))
        {
            const TVFace& tf = mesh.mapFaces(ch)[f];
            const UVVert* mv = mesh.mapVerts(ch);
            uv.u0 = mv[tf.t[0]].x; uv.v0 = mv[tf.t[0]].y;
            uv.u1 = mv[tf.t[ord[1]]].x; uv.v1 = mv[tf.t[ord[1]]].y;
            uv.u2 = mv[tf.t[ord[2]]].x; uv.v2 = mv[tf.t[ord[2]]].y;
        }

        RtVec3 n[3];
        DWORD sg = fc.smGroup;
        for (int k = 0; k < 3; k++)
        {
            if (sg == 0 || (gflags & MaterialTable::MG_FACETED))
            {
                n[k] = fn[f];
            }
            else
            {
                int v = fc.v[ord[k]];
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
        sh.n0 = rtOctEncode(n[0]); sh.n1 = rtOctEncode(n[1]); sh.n2 = rtOctEncode(n[2]);
        sh.object = objIndex;
        // Hidden edges (Wire): between our corners 0-1, 1-2, 2-0.
        int hide = 0;
        for (int k = 0; k < 3; k++)
            if (!fc.getEdgeVis(ord[1] == 1 ? k : 2 - k)) hide |= 1 << k;
        sh.tag = tag | (hide << 28);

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
                Point3 pw = mesh.verts[fc.v[ord[k]]] * tm;
                for (int mc = 0; mc < mesh.getNumMaps() && mc < MapContext::kMaxChannels; mc++)
                {
                    if (!mesh.mapSupport(mc) || !mesh.mapFaces(mc)) continue;
                    sc->SetUVW(mc, mesh.mapVerts(mc)[mesh.mapFaces(mc)[f].t[ord[k]]]);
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
        if (closeOut)
        {
            RtVec3 q0 = ToRt(closeMesh->verts[fc.v[0]] * *closeTm);
            RtVec3 q1 = ToRt(closeMesh->verts[fc.v[ord[1]]] * *closeTm);
            RtVec3 q2 = ToRt(closeMesh->verts[fc.v[ord[2]]] * *closeTm);
            RtTri ct = tri;
            ct.v0 = q0; ct.e1 = q1 - q0; ct.e2 = q2 - q0;
            closeOut->push_back(ct);
        }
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

static void ClearLight(RtLight& L)
{
    memset(&L, 0, sizeof(L));
    L.excl = L.projTex = L.group = -1;
    L.shDens = 1.0f;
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

    ClearLight(L);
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

// Photometric lights in real units: candelas (with the dimmer), falling
// off with the square of the distance in metres. kPhotometricScale turns
// cd/m^2 into Max's render units (measured against Scanline).
static const float kPhotometricScale = 1.0f / 1500.0f;
static float MetresPerUnit()
{
    float m = (float)GetMasterScale(UNITS_METERS);
    return m > 0.0f ? m : 0.0254f;
}
static void PhotometricUnits(LightscapeLight* ll, const LightState& ls, TimeValue t, RtLight& L)
{
    float cd = ll->GetResultingIntensity(t);
    RtVec3 c = ToRt(ls.color);                 // filter x Kelvin colour
    // mr Photographic exposure: photometric lights are physical, as in
    // mental ray (measured: within 2%).
    L.color = c * (cd * kPhotometricScale * gMrPhysBoost);
    L.decay = 3;
    L.decayRadius = 1.0f / MetresPerUnit();    // 1 metre in scene units
    GrLog(_T("  photometric: %.0f cd, colour %.2f %.2f %.2f (light state intensity %.3f)"),
          cd, c.x, c.y, c.z, ls.intens);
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
        // Uniform Diffuse lights are brighter straight ahead (cosine), and
        // each point of a shape lights what is near it (inverse square).
        L.emitCos = ll->GetDistribution() == LightscapeLight::DIFFUSE_DIST ? 1 : 0;
        L.nearField = 1;
        return;
    }

    if (IsStandardLight(obj))
    {
        ShadowType* st = static_cast<GenLight*>(obj)->GetShadowGenerator();
        if (IsVRay(st))
        {
            GrLog(_T("  V-Ray shadow type not supported - using sharp ray-traced shadows"));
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

// Photometric lights with a Web distribution: the IES file sets the beam
// shape, the light's own intensity the brightness (the table is scaled so
// its brightest direction is 1).
static void WebDistribution(Object* obj, const Matrix3& tm, RtLight& L, std::vector<float>& iesData)
{
    if (!obj->IsSubClassOf(LIGHTSCAPE_LIGHT_CLASS)) return;
    LightscapeLight* ll = static_cast<LightscapeLight*>(obj);
    if (ll->GetDistribution() != LightscapeLight::WEB_DIST) return;
    const TCHAR* fn = ll->GetWebFileName();
    std::vector<float> table;
    int nh = 0;
    float flux = 0.0f;
    TSTR info;
    if (!fn || !fn[0] || !LoadIes(fn, table, nh, flux, info))
    {
        GrLog(_T("  IES web file %s: %s, using a uniform light"), fn && fn[0] ? fn : _T("(none)"), info.data());
        return;
    }
    float peak = 0.0f;
    for (size_t i = 0; i < table.size(); i++) if (table[i] > peak) peak = table[i];
    if (peak <= 0.0f) return;
    L.type = RT_LIGHT_OMNI;
    L.overshoot = 1;
    L.dir = rtNormalize(-ToRt(tm.GetRow(2)));
    L.ax = rtNormalize(ToRt(tm.GetRow(0)));
    L.iesOffset = (int)iesData.size();
    L.iesNV = kIesNV;
    L.iesNH = nh;
    for (size_t i = 0; i < table.size(); i++) iesData.push_back(table[i] / peak);
    GrLog(_T("  IES web file %s: %s"), fn, info.data());
}

// Max's View for GetRenderMesh: with it objects build the mesh they render
// with, as for Scanline - displacement mapping (a Disp Approx modifier, or
// an Editable Mesh / Poly's displacement approximation, with the
// material's Displacement map), render-only subdivision (TurboSmooth /
// MeshSmooth render iterations) and renderable splines.
class GrView : public View
{
public:
    float cx, cy, xs, ys;
    bool persp;
    GrView(const ExportInput& in)
    {
        RtCamera c;
        memset(&c, 0, sizeof(c));
        MakeCamera(*in.view, in.width, in.height, in.pixelAspect, c);
        cx = c.cx; cy = c.cy; xs = c.xscale; ys = c.yscale; persp = !c.ortho;
        screenW = (float)in.width; screenH = (float)in.height;
        worldToView = in.view->affineTM;
        affineTM = in.view->affineTM;
        projType = in.view->projType;
        fov = in.view->fov;
        pixelSize = 1.0f;
        flags = RENDER_MESH_DISPLACEMENT_MAP;
    }
    Point2 ViewToScreen(Point3 p)
    {
        if (persp && p.z != 0.0f) return Point2(cx + xs * p.x / p.z, cy + ys * p.y / p.z);
        return Point2(cx + xs * p.x, cy + ys * p.y);
    }
};

struct Walker
{
    const ExportInput& in;
    RtSceneData& out;
    ExportStats& stats;
    MaterialTable mats;

    Walker(const ExportInput& i, RtSceneData& o, ExportStats& s)
        : in(i), out(o), stats(s), mats(o, i.t, i.view->affineTM), lightObjects(0), view(i)
    {
        mats.force2Side = i.rp->force2Side != FALSE;
        float w = 0.0f;
        if (MxsNumber(_T("if rendForceWireframe then 1 else 0"), w) && w != 0.0f)
        {
            mats.forceWire = true;
            if (MxsNumber(_T("rendWireThickness"), w)) mats.forceWireSize = w;
        }
        camPos = Inverse(i.view->affineTM).GetTrans();
    }

    int lightObjects;       // lights in the scene, also those switched off
    struct LightList { size_t light; ExclList* list; };
    std::vector<LightList> lists;       // lights with an Exclude / Include list
    std::map<Object*, int> lightGroup;  // light mixer: instances of a light share an image
    std::map<Texmap*, int> projTex;     // Projector Maps, as textures

    // Light mixer: the image this light's share goes to (the last one is
    // for all lights beyond the first seven).
    int Group(INode* node, Object* obj)
    {
        if (!in.lightMixer) return -1;
        std::map<Object*, int>::iterator it = lightGroup.find(obj);
        if (it != lightGroup.end()) return it->second;
        int g = (int)out.groupNames.size();
        if (g >= RT_MAX_GROUPS) { g = RT_MAX_GROUPS - 1; out.groupNames[g] = "Other lights"; out.groupNodes[g] = NULL; }
        else { out.groupNames.push_back(GrNarrow(node->GetName())); out.groupNodes.push_back(node); }
        lightGroup[obj] = g;
        return g;
    }

    // What the lights of Max have in common: lists, what they affect, shadow
    // colour, projector, motion.
    void LightExtras(INode* node, Object* obj, const Matrix3& tm, RtLight& L)
    {
        const TimeValue t = in.t;
        L.group = Group(node, obj);
        const bool standard = IsStandardLight(obj);
        if (standard || obj->IsSubClassOf(LIGHTSCAPE_LIGHT_CLASS))
        {
            GenLight* gl = static_cast<GenLight*>(obj);
            ExclList& xl = gl->GetExclusionList();
            if (xl.Count() > 0 || xl.TestFlag(NT_INCLUDE))      // (an empty Include list: lights nothing)
            {
                LightList l = { out.lights.size(), &xl };
                lists.push_back(l);
            }
            if (!gl->GetAffectDiffuse()) L.flags |= RT_LF_NODIFFUSE;
            if (!gl->GetAffectSpecular()) L.flags |= RT_LF_NOSPECULAR;
            if (standard)
            {
                Point3 sc = gl->GetShadColor(t);
                L.shColor = ToRt(sc);
                L.shDens = gl->GetShadMult(t);
                // (With GI, one-sided walls keep the light out as before.)
                float two = 1.0f;
                if (L.shadows && !in.gi)
                {
                    TCHAR cmd[160];
                    _stprintf(cmd, _T("(maxOps.getNodeByHandle %u).shadowGenerator.twoSidedShadows"), (unsigned)node->GetHandle());
                    if (MxsNumber(cmd, two) && two == 0.0f) L.flags |= RT_LF_ONESIDED;
                }
            }
            Texmap* pm = gl->GetProjector() ? gl->GetProjMap() : NULL;
            if (pm)
            {
                std::map<Texmap*, int>::iterator it = projTex.find(pm);
                if (it == projTex.end())
                {
                    PrepareTexmap(pm, t);
                    int ti = mats.Bake2D(pm);
                    if (ti < 0) GrLog(_T("  projector map %s: could not be evaluated - ignored"), Describe(pm).data());
                    it = projTex.insert(std::make_pair(pm, ti)).first;
                }
                L.projTex = it->second;
                RtVec3 X = rtNormalize(ToRt(tm.GetRow(0))), Y = rtNormalize(ToRt(tm.GetRow(1)));
                float asp = gl->GetAspect(t);
                if (asp <= 0.0f || gl->GetSpotShape() == CIRCLE_LIGHT) asp = 1.0f;
                float r = 1.0f;
                if (L.type == RT_LIGHT_SPOT) r = tanf(acosf(rtMaxf(-1.0f, rtMinf(1.0f, L.fall))));
                else if (L.type == RT_LIGHT_DIRECT) r = L.fall;
                r = rtMaxf(r, 1e-4f);
                if (L.type == RT_LIGHT_OMNI) { L.projX = X; L.projY = Y; }
                else { L.projX = X * (1.0f / r); L.projY = Y * (asp / r); }
                GrLog(_T("  projector map %s"), Describe(pm).data());
            }
        }
        // Motion blur: where the light is at shutter open and close.
        if (in.shutter > 0.0f)
        {
            TimeValue half = (TimeValue)(in.shutter * 0.5f * GetTicksPerFrame() + 0.5f);
            if (half > 0)
            {
                Matrix3 m0 = node->GetObjTMAfterWSM(t - half), m1 = node->GetObjTMAfterWSM(t + half);
                float d = 0.0f;
                for (int r = 0; r < 4; r++) d += Length(m0.GetRow(r) - m1.GetRow(r));
                if (d > 1e-4f)
                {
                    const RtVec3 x = L.ax, y = L.ay;
                    const Matrix3 inv = Inverse(tm);
                    Matrix3* m[2] = { &m0, &m1 };
                    RtVec3 pos[2], dir[2], ax[2], ay[2];
                    for (int k = 0; k < 2; k++)
                    {
                        Matrix3 rel = inv * *m[k];       // from the frame's place to this one
                        rel.NoTrans();
                        pos[k] = ToRt(m[k]->GetTrans());
                        dir[k] = rtNormalize(-ToRt(m[k]->GetRow(2)));
                        ax[k] = ToRt(VectorTransform(rel, Point3(x.x, x.y, x.z)));
                        ay[k] = ToRt(VectorTransform(rel, Point3(y.x, y.y, y.z)));
                    }
                    L.moving = 1;
                    L.pos = pos[0]; L.dir = dir[0]; L.ax = ax[0]; L.ay = ay[0];
                    L.posB = pos[1]; L.dirB = dir[1]; L.axB = ax[1]; L.ayB = ay[1];
                    stats.moving++;
                    GrLog(_T("  moves %.1f units during the shutter"), rtLength(pos[1] - pos[0]));
                }
            }
        }
    }

    // After the walk: two bits per object and list (RtScene::lightMask).
    void LightLists()
    {
        int used = 0;
        for (size_t k = 0; k < lists.size(); k++)
        {
            if (used >= 32) { GrLog(_T("Lights: more than 32 Exclude / Include lists are not supported - the others are ignored")); break; }
            ExclList& xl = *lists[k].list;
            const bool incl = xl.TestFlag(NT_INCLUDE) != 0, ill = xl.TestFlag(NT_AFFECT_ILLUM) != 0, sh = xl.TestFlag(NT_AFFECT_SHADOWCAST) != 0;
            if (out.lightMask.empty()) out.lightMask.assign(out.tagNode.size() * 2, 0u);
            int off = 0;
            for (size_t g = 0; g < out.tagNode.size(); g++)
            {
                INode* n = static_cast<INode*>(out.tagNode[g]);
                bool in_ = n && xl.FindNode(n) >= 0;
                if (in_ != incl)
                {
                    if (ill) out.lightMask[g * 2] |= 1u << used;
                    if (sh) out.lightMask[g * 2 + 1] |= 1u << used;
                    off++;
                }
            }
            out.lights[lists[k].light].excl = used++;
            GrLog(_T("Light list %d: %s, %d object(s) left out of %s"), used, incl ? _T("Include") : _T("Exclude"), off,
                  ill && sh ? _T("light and shadows") : (ill ? _T("light") : _T("shadows")));
        }
    }
    GrView view;

    // The object's render-time mesh (GetRenderMesh, see GrView); del: the
    // caller deletes it. Falls back to the plain mesh if there is none.
    // Either way 'keep' is the TriObject to delete afterwards (or NULL).
    Mesh* RenderMesh(INode* node, Object* obj, TimeValue tt, BOOL& del, TriObject*& keep)
    {
        del = FALSE; keep = NULL;
        GeomObject* go = static_cast<GeomObject*>(obj);
        Mesh* m = go->GetRenderMesh(tt, node, view, del);
        if (m && m->getNumFaces() > 0) return m;
        if (m && del) delete m;
        del = FALSE;
        // Fall back to the plain mesh for geometry only: a spline's would be
        // its filled shape, which Max doesn't render.
        if (obj->SuperClassID() != GEOMOBJECT_CLASS_ID) return NULL;
        if (!go->CanConvertToType(triObjectClassID)) return NULL;
        TriObject* tri = static_cast<TriObject*>(go->ConvertToType(tt, triObjectClassID));
        if (!tri) return NULL;
        if (tri != obj) keep = tri;
        return &tri->GetMesh();
    }
    static void DoneMesh(Mesh* m, BOOL del, TriObject* keep)
    {
        if (del && m) delete m;
        if (keep) keep->DeleteMe();
    }

    Point3 camPos;

    // Instancing: nodes that share one evaluated object and material (Max
    // instances) are exported as one mesh plus a transform each.
    typedef std::pair<Object*, Mtl*> InstKey;
    struct InstGroup { int mesh; int tris; int placed; bool tried; InstGroup() : mesh(-1), tris(0), placed(0), tried(false) {} };
    std::map<InstKey, int> useCount;
    std::map<InstKey, InstGroup> groups;

    // Geometry that will be rendered (the same tests as VisitNode).
    bool RenderableGeom(INode* node, const ObjectState& os)
    {
        const RendParams& rp = *in.rp;
        if (!os.obj || (os.obj->SuperClassID() != GEOMOBJECT_CLASS_ID && os.obj->SuperClassID() != SHAPE_CLASS_ID)) return false;
        if (node->IsNodeHidden(TRUE) && !rp.rendHidden) return false;
        if (!os.obj->IsRenderable() || !node->Renderable()) return false;
        if (!node->GetPrimaryVisibility()) return false;
        if (node->GetVisibility(in.t) <= 0.0f) return false;
        if (rp.rendType == RENDTYPE_SELECT && !node->Selected()) return false;
        return !IsVRay(os.obj);
    }

    void Count(INode* node)
    {
        if (!node->IsRootNode())
        {
            ObjectState os = node->EvalWorldState(in.t);
            // A mapped material on an object without mapping coordinates: Max
            // switches its Generate Mapping Coordinates on when it renders.
            Mtl* mtl = node->GetMtl();
            if (mtl && RenderableGeom(node, os) && !os.obj->HasUVW() && (mtl->Requirements(-1) & MTLREQ_UV))
            {
                Object* base = node->GetObjectRef() ? node->GetObjectRef()->FindBaseObject() : os.obj;
                if (base && !base->HasUVW()) base->SetGenUVW(TRUE);
                os = node->EvalWorldState(in.t);
            }
            if (RenderableGeom(node, os))
                useCount[InstKey(os.obj, node->GetMtl())]++;
        }
        for (int i = 0; i < node->NumberOfChildren(); i++)
            Count(node->GetChildNode(i));
    }

    // Object -> world in rtXform's layout (rows give x', y', z').
    static void ToRows(const Matrix3& tm, float* o2w)
    {
        for (int r = 0; r < 3; r++)
        {
            for (int c = 0; c < 3; c++) o2w[r * 4 + c] = tm.GetRow(c)[r];
            o2w[r * 4 + 3] = tm.GetRow(3)[r];
        }
    }

    // Motion blur: the node's transforms at shutter open, middle (the
    // frame) and close. Returns false if it doesn't move (or blur is off).
    bool MotionKeys(INode* node, const ObjectState& os, float* k)
    {
        if (in.shutter <= 0.0f || !node->GetMotBlurOnOff(in.t)) return false;
        TimeValue half = (TimeValue)(in.shutter * 0.5f * GetTicksPerFrame() + 0.5f);
        if (half <= 0) return false;
        Matrix3 m[3] = { node->GetObjTMAfterWSM(in.t - half), node->GetObjTMAfterWSM(in.t),
                         node->GetObjTMAfterWSM(in.t + half) };
        bool moving = false;
        float scale = Length(m[1].GetRow(0)) + Length(m[1].GetRow(1)) + Length(m[1].GetRow(2)) + 1e-6f;
        for (int i = 0; i < 3; i += 2)
            for (int r = 0; r < 4; r++)
            {
                float d = Length(m[i].GetRow(r) - m[1].GetRow(r));
                if (d > 1e-5f * (r == 3 ? scale + Length(m[1].GetRow(3)) : scale)) moving = true;
            }
        if (!moving) return false;
        for (int i = 0; i < 3; i++) ToRows(m[i], k + i * 12);
        return true;
    }

    // The node's mesh (object space) and object -> world transform at time tt.
    bool EvalMesh(INode* node, TimeValue tt, Mesh& mesh, Matrix3& tm)
    {
        ObjectState os = node->EvalWorldState(tt);
        if (!os.obj || (os.obj->SuperClassID() != GEOMOBJECT_CLASS_ID && os.obj->SuperClassID() != SHAPE_CLASS_ID)) return false;
        BOOL del; TriObject* keep;
        Mesh* m = RenderMesh(node, os.obj, tt, del, keep);
        if (!m) return false;
        mesh = *m;
        DoneMesh(m, del, keep);
        tm = node->GetObjTMAfterWSM(tt);
        return true;
    }

    // Motion blur for an object that changes shape during the shutter
    // (Skin, Morpher, animated modifiers): its triangles at shutter open
    // and close, in world space, as an instance of its own. Returns false
    // when it doesn't change shape (or can't be blurred this way).
    // os is re-evaluated at the frame afterwards (evaluating other times
    // can replace the object it pointed to).
    bool ExportDeforming(INode* node, ObjectState& os)
    {
        if (in.shutter <= 0.0f || !node->GetMotBlurOnOff(in.t)) return false;
        TimeValue half = (TimeValue)(in.shutter * 0.5f * GetTicksPerFrame() + 0.5f);
        if (half <= 0) return false;
        Interval iv = os.Validity(in.t);
        if (iv.InInterval(in.t - half) && iv.InInterval(in.t + half)) return false;   // shape constant

        Mesh m0, m1;
        Matrix3 tm0, tm1;
        bool ok = EvalMesh(node, in.t - half, m0, tm0) && EvalMesh(node, in.t + half, m1, tm1);
        os = node->EvalWorldState(in.t);                // back to the frame
        if (!ok || !os.obj) return false;
        if (m0.getNumVerts() != m1.getNumVerts() || m0.getNumFaces() != m1.getNumFaces())
        {
            GrLog(_T("object \"%s\": its mesh changes during the shutter - shape not blurred"), node->GetName());
            return false;
        }
        // Does any vertex move relative to the object (beyond its rigid motion)?
        Box3 bb = m0.getBoundingBox();
        float tol = 1e-5f * Length(bb.pmax - bb.pmin) + 1e-6f;
        bool changes = false;
        for (int i = 0; i < m0.getNumVerts() && !changes; i++)
            changes = Length(m0.verts[i] - m1.verts[i]) > tol;
        if (!changes) return false;

        RtSceneData local;
        std::vector<RtTri> close;
        ExportMesh(node, m0, tm0, node->GetMtl(), node->GetWireColor(), mats, local, camPos, &m1, &tm1, &close);
        if (local.tris.empty()) return false;
        if (!local.colors.empty())
        {
            GrLog(_T("object \"%s\": changes shape, but motion blur is not supported with 3D maps evaluated per vertex - ignored"),
                  node->GetName());
            return false;
        }
        int mesh = out.AddMesh(local.tris, local.shade, local.uvs, local.colors, &close);
        // Placed in world space as it is; object space (for 3D maps) at the frame.
        float ident[12] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0 };
        RtObject ob;
        Matrix3 w2o = Inverse(node->GetObjTMAfterWSM(in.t));
        for (int r = 0; r < 3; r++)
        {
            for (int c = 0; c < 3; c++) ob.w2o[r * 4 + c] = w2o.GetRow(c)[r];
            ob.w2o[r * 4 + 3] = w2o.GetRow(3)[r];
        }
        int objIndex = (int)out.objects.size();
        out.objects.push_back(ob);
        out.AddInstance(mesh, ident, ident, objIndex, out.AddTag(node->GetGBufID(), node->GetWireColor(), node), -1);
        GrLog(_T("object \"%s\": %d tris, changes shape (motion blur), material %s"), node->GetName(),
              (int)local.tris.size(), Describe(node->GetMtl()).data());
        stats.objects++;
        stats.moving++;
        stats.faces += (int)local.tris.size();
        return true;
    }

    // Particle systems (Particle Flow and others with the particle
    // interface): each particle becomes an instance of its shape, so
    // particles sharing a shape share one mesh on the GPU. Returns false
    // to export the merged mesh instead (no particle data, or shapes whose
    // 3D maps are baked per vertex).
    bool ExportParticles(INode* node, const ObjectState& os)
    {
        // Particle Flow: the particles render through their particle groups
        // (one per event); the PF Source itself draws nothing.
        TSTR cls;
        os.obj->GetClassName(cls);
        if (_tcsicmp(cls.data(), _T("PF Source")) == 0) return true;
        IParticleObjectExt* pe = GetParticleObjectExtInterface(os.obj);
        if (!pe) return false;
        pe->UpdateParticles(node, in.t);
        int n = pe->NumParticles();
        if (n <= 0) return false;
        for (int i = 0; i < n; i++)
            if (!pe->GetParticleShapeByIndex(i) || !pe->GetParticleTMByIndex(i)) return false;
        std::map<Mesh*, std::pair<int, int> > shapes;    // shape -> (mesh, tris)
        int placed = 0;
        int tag = out.AddTag(node->GetGBufID(), node->GetWireColor(), node);
        for (int i = 0; i < n; i++)
        {
            Mesh* sh = pe->GetParticleShapeByIndex(i);
            std::map<Mesh*, std::pair<int, int> >::iterator it = shapes.find(sh);
            int mesh, tris = 0;
            if (it == shapes.end())
            {
                RtSceneData local;
                Matrix3 ident(1);
                ExportMesh(node, *sh, ident, node->GetMtl(), node->GetWireColor(), mats, local, camPos);
                if (!local.colors.empty())
                {
                    if (placed == 0) return false;      // nothing placed yet: export merged
                    mesh = -1;
                }
                else mesh = local.tris.empty() ? -1 : out.AddMesh(local.tris, local.shade, local.uvs, local.colors);
                tris = (int)local.tris.size();
                shapes[sh] = std::make_pair(mesh, tris);
            }
            else { mesh = it->second.first; tris = it->second.second; }
            if (mesh < 0) continue;
            Matrix3 tm = *pe->GetParticleTMByIndex(i);
            float o2w[12], w2o[12];
            ToRows(tm, o2w);
            ToRows(Inverse(tm), w2o);
            RtObject ob;
            memcpy(ob.w2o, w2o, sizeof(w2o));
            int objIndex = (int)out.objects.size();
            out.objects.push_back(ob);
            out.AddInstance(mesh, o2w, w2o, objIndex, tag, -1);
            placed++;
            stats.faces += tris;
        }
        GrLog(_T("object \"%s\": %d particles as instances of %d shape(s), material %s"), node->GetName(), placed,
              (int)shapes.size(), Describe(node->GetMtl()).data());
        stats.objects++;
        stats.instances += placed;
        stats.meshes += (int)shapes.size();
        return true;
    }

    // ActiveShade object cache (gGeomCacheOn): an object's mesh from the
    // last export, reused unless the object changed shape since. Material
    // indices are looked up again (the table is rebuilt every export).
    bool GeomFromCache(INode* node, RtSceneData& local)
    {
        if (!gGeomCacheOn || gGeomDirtyAll || gGeomDirty.count(node)) return false;
        std::map<INode*, GeomCacheEntry>::iterator it = gGeomCache.find(node);
        if (it == gGeomCache.end() || it->second.mtl != node->GetMtl()) return false;
        // Another time: only if the shape is not animated over it.
        if (!it->second.valid.InInterval(in.t)) return false;
        const GeomCacheEntry& e = it->second;
        std::map<int, int> remap;
        for (size_t k = 0; k < e.mats.size(); k++)
        {
            int ni = mats.ForFace(node->GetMtl(), e.mats[k].matID, node->GetWireColor(), !node->CastShadows());
            if (mats.channel[ni] != e.mats[k].channel || mats.vertexMap[ni]) return false;
            remap[e.mats[k].index] = ni;
        }
        local.tris = e.tris;
        local.shade = e.shade;
        local.uvs = e.uvs;
        for (size_t i = 0; i < local.tris.size(); i++) local.tris[i].material = remap[local.tris[i].material];
        stats.cachedObjects++;
        return true;
    }
    // A Standard material (or a sub-material of one) with a Displacement
    // map on: the render mesh depends on the map, which the object's own
    // validity doesn't cover (an animated map, a map edit) - not cached.
    static bool MtlDisplaces(Mtl* m, int depth = 0)
    {
        if (!m || depth > 8) return false;
        if (m->ClassID() == Class_ID(DMTL_CLASS_ID, 0))
        {
            StdMat2* sm = static_cast<StdMat2*>(m);
            int ch = (int)sm->StdIDToChannel(ID_DP);
            if (ch >= 0 && ch < sm->NumSubTexmaps() && sm->GetSubTexmap(ch) && sm->MapEnabled(ch)) return true;
        }
        for (int i = 0; i < m->NumSubMtls(); i++)
            if (MtlDisplaces(m->GetSubMtl(i), depth + 1)) return true;
        return false;
    }

    void GeomToCache(INode* node, Object* obj, const RtSceneData& local, const std::map<int, int>& matIdOf)
    {
        if (!gGeomCacheOn || !local.colors.empty() || MtlDisplaces(node->GetMtl())) return;
        GeomCacheEntry& e = gGeomCache[node];
        e.mtl = node->GetMtl();
        e.valid = obj->ObjectValidity(in.t);
        e.tris = local.tris; e.shade = local.shade; e.uvs = local.uvs;
        e.mats.clear();
        for (std::map<int, int>::const_iterator it = matIdOf.begin(); it != matIdOf.end(); ++it)
        {
            GeomCacheEntry::Mat m;
            m.index = it->first; m.matID = it->second; m.channel = mats.channel[it->first];
            e.mats.push_back(m);
        }
    }

    // Exports 'node' as an instance if it shares its object with others,
    // or moves during the shutter (motion keys k, else NULL). Returns
    // false to export it as ordinary triangles instead.
    bool ExportInstance(INode* node, const ObjectState& os, const float* k)
    {
        InstKey key(os.obj, node->GetMtl());
        std::map<InstKey, int>::iterator uc = useCount.find(key);
        if (uc == useCount.end()) return false;
        bool shared = uc->second >= 2;
        if (!shared && !k && !in.instanceAll) return false;
        Matrix3 tm = node->GetObjTMAfterWSM(in.t);
        if (tm.Parity() && !k) return false;       // mirrored: keep as triangles

        InstGroup& g = groups[key];
        if (!g.tried)
        {
            g.tried = true;
            RtSceneData local;
            Matrix3 ident(1);
            if (!GeomFromCache(node, local))
            {
                BOOL del; TriObject* keep;
                Mesh* m = RenderMesh(node, os.obj, in.t, del, keep);
                if (!m) return false;
                std::map<int, int> matIdOf;
                ExportMesh(node, *m, ident, node->GetMtl(), node->GetWireColor(), mats, local, camPos,
                           NULL, NULL, NULL, &matIdOf);
                DoneMesh(m, del, keep);
                GeomToCache(node, os.obj, local, matIdOf);
            }
            // 3D maps baked per vertex depend on the world position: no sharing.
            if (!local.tris.empty() && local.colors.empty())
            {
                g.mesh = out.AddMesh(local.tris, local.shade, local.uvs, local.colors);
                g.tris = (int)local.tris.size();
                if (shared)
                {
                    stats.meshes++;
                    GrLog(_T("object \"%s\": shared mesh, %d tris, used by %d instances, material %s"), node->GetName(),
                          g.tris, uc->second, Describe(node->GetMtl()).data());
                }
            }
            else if (!local.tris.empty())
                GrLog(_T("object \"%s\": %s (3D maps evaluated per vertex)"), node->GetName(),
                      shared ? _T("instances not shared") : _T("moves, but motion blur is not supported with these maps - ignored"));
        }
        if (g.mesh < 0) return false;

        // Transforms in rtXform's layout: rows give x', y', z'.
        float o2w[12], w2o[12];
        Matrix3 inv = Inverse(tm);
        for (int r = 0; r < 3; r++)
        {
            for (int c = 0; c < 3; c++)
            {
                o2w[r * 4 + c] = tm.GetRow(c)[r];
                w2o[r * 4 + c] = inv.GetRow(c)[r];
            }
            o2w[r * 4 + 3] = tm.GetRow(3)[r];
            w2o[r * 4 + 3] = inv.GetRow(3)[r];
        }
        RtObject ob;
        memcpy(ob.w2o, w2o, sizeof(w2o));
        int objIndex = (int)out.objects.size();
        out.objects.push_back(ob);
        int motion = k ? out.AddMotion(k, k + 12, k + 24) : -1;
        out.AddInstance(g.mesh, o2w, w2o, objIndex, out.AddTag(node->GetGBufID(), node->GetWireColor(), node), motion);
        g.placed++;
        if (!shared && k)
            GrLog(_T("object \"%s\": %d tris, moving (motion blur), material %s"), node->GetName(), g.tris,
                  Describe(node->GetMtl()).data());
        else if (!shared)
            GrLog(_T("object \"%s\": %d tris, material %s"), node->GetName(), g.tris, Describe(node->GetMtl()).data());
        else if (g.placed <= 10)
            GrLog(_T("object \"%s\": instance (%d tris)%s"), node->GetName(), g.tris, k ? _T(", moving") : _T(""));
        else if (g.placed == 11)
            GrLog(_T("  (more instances of this mesh not listed)"));
        stats.objects++;
        if (shared) stats.instances++;
        if (k) stats.moving++;
        stats.faces += g.tris;
        return true;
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
        if (ExportVolumeNode(node, os, t, out)) return;     // smoke, fire

        switch (os.obj->SuperClassID())
        {
        case LIGHT_CLASS_ID:
        {
            lightObjects++;
            if (IsVRay(os.obj))
            {
                GrLog(_T("light \"%s\": V-Ray light, not supported - skipped"), node->GetName());
                return;
            }
            LightObject* lo = static_cast<LightObject*>(os.obj);
            LightState ls;
            Interval valid = FOREVER;
            if (lo->EvalLightState(t, valid, &ls) != REF_SUCCEED) return;

            // Max's Skylight: becomes the sky colour for global illumination.
            TSTR cls;
            os.obj->GetClassName(cls);
            // The IES Sun's direction, also when it is off: Max's IES Sky follows it.
            if (_tcsicmp(cls.data(), _T("IES Sun")) == 0)
            {
                s_haveSun = true;
                s_sunDir = rtNormalize(ToRt(node->GetObjTMAfterWSM(t).GetRow(2)));
            }
            // Daylight system, IES Sky: Max's sky model (MakeCieSky, after the walk).
            if (_tcsicmp(cls.data(), _T("IES Sky")) == 0)
            {
                if (ls.on)
                {
                    // colour x multiplier; the sky itself is built after the walk
                    // (MakeCieSky), once the IES Sun's direction is known.
                    out.skyColor = ToRt(ls.color) * ls.intens;
                    out.hasSkylight = true;
                    s_iesSky = true;
                    s_skyBase = out.skyColor;
                    s_skyCover = PbFloat(os.obj, _T("sky_cover"), t, 0.0f);
                    GrLog(_T("IES sky \"%s\": colour x multiplier %.2f, sky cover %.2f (CIE sky, used for GI)"),
                          node->GetName(), ls.intens, s_skyCover);
                }
                return;
            }
            // mr Sky: its settings; the sky is built after the walk (MakeMrSky).
            if (_tcsicmp(cls.data(), _T("mr Sky")) == 0)
            {
                if (ls.on)
                {
                    s_mrSky = true;
                    s_mrSkyS = MrReadSky(os.obj, t);
                    out.hasSkylight = true;
                    GrLog(_T("mr Sky \"%s\": multiplier %.2f, haze %.1f, red/blue tint %.2f, saturation %.2f (used for GI)"),
                          node->GetName(), s_mrSkyS.mult, s_mrSkyS.haze, s_mrSkyS.red, s_mrSkyS.sat);
                    if (PbInt(os.obj, _T("SkyLightModel"), t, 0) != 0)
                        GrLog(_T("  mr Sky: only the Haze Driven sky model is supported (Perez / CIE models render as Haze Driven)"));
                }
                return;
            }
            // mr Sun: a directional light whose colour comes from the sun model
            // (set after the walk, when the mr Sky's haze is known).
            if (_tcsicmp(cls.data(), _T("mr Sun")) == 0)
            {
                Matrix3 tm = node->GetObjTMAfterWSM(t);
                s_mrSunFound = true;
                s_mrSunDir = rtNormalize(ToRt(tm.GetRow(2)));
                if (!ls.on) return;
                RtLight L;
                ClearLight(L);
                L.type = RT_LIGHT_DIRECT;
                L.pos = ToRt(tm.GetTrans());
                L.dir = rtNormalize(-ToRt(tm.GetRow(2)));
                L.overshoot = 1;
                L.shadows = PbInt(os.obj, _T("castShadows"), t, ls.shadow ? 1 : 0) ? 1 : 0;
                MrSunPending p;
                p.light = (int)out.lights.size();
                // The panel's Multiplier is "skymult"; "multiplier" is the generic
                // light intensity, which a Daylight system holds at 0 for the mr Sun.
                p.mult = PbFloat(os.obj, _T("skymult"), t, 1.0f);
                p.inherit = PbInt(os.obj, _T("inherit"), t, 1);
                p.haze = rtMaxf(0.0f, rtMinf(15.0f, PbFloat(os.obj, _T("haze"), t, 0.0f)));
                p.red = PbFloat(os.obj, _T("redblueshift"), t, 0.0f);
                p.sat = PbFloat(os.obj, _T("saturation"), t, 1.0f);
                s_mrSuns.push_back(p);
                L.group = Group(node, os.obj);
                out.lights.push_back(L);
                s_lightNodes.push_back(node);
                stats.lights++;
                return;
            }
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
                // Volume Light is shadowed only by Shadow Map shadows (Max).
                if (ShadowType* st = gl->GetShadowGenerator())
                {
                    TSTR sn;
                    st->GetClassName(sn);
                    L.volShadow = _tcsstr(sn.data(), _T("Shadow Map")) != NULL || _tcsstr(sn.data(), _T("shadowMap")) != NULL;
                }
                if (gl->GetAtmosShadows(t))
                {
                    float op = gl->GetAtmosOpacity(t);
                    L.atmos = op > 1.0f ? 0.01f * op : op;
                }
            }
            SetLightShape(os.obj, node->GetObjTMAfterWSM(t), t, L);
            // (IES Sun: Max's light state already holds its lux in render units.)
            if (os.obj->IsSubClassOf(LIGHTSCAPE_LIGHT_CLASS))
                PhotometricUnits(static_cast<LightscapeLight*>(os.obj), ls, t, L);
            WebDistribution(os.obj, node->GetObjTMAfterWSM(t), L, out.iesData);
            static const TCHAR* shapes[] = { _T("point"), _T("rectangle"), _T("disc"), _T("sphere"), _T("line") };
            static const TCHAR* types[] = { _T("omni"), _T("spot"), _T("direct") };
            GrLog(_T("light \"%s\": %s, %s, colour x multiplier %.2f %.2f %.2f, shadows %s%s%s"),
                  node->GetName(), types[L.type], shapes[L.shape], L.color.x, L.color.y, L.color.z,
                  L.shadows ? _T("on") : _T("off"), L.atmos > 0.0f ? _T(", atmosphere shadows") : _T(""), L.emitCos ? _T(", diffuse (cosine) emission") : _T(""));
            LightExtras(node, os.obj, node->GetObjTMAfterWSM(t), L);
            out.lights.push_back(L);
            s_lightNodes.push_back(node);
            stats.lights++;
            break;
        }
        case SHAPE_CLASS_ID:        // splines set to render (Enable In Renderer)
        case GEOMOBJECT_CLASS_ID:
        {
            const RendParams& rp = *in.rp;
            if (node->IsNodeHidden(TRUE) && !rp.rendHidden) return;
            if (!os.obj->IsRenderable() || !node->Renderable()) return;
            if (!node->GetPrimaryVisibility()) return;
            if (node->GetVisibility(t) <= 0.0f) return;
            if (rp.rendType == RENDTYPE_SELECT && !node->Selected()) return;
            if (IsVRay(os.obj))
            {
                GrLog(_T("object \"%s\": V-Ray object, not supported - skipped"), node->GetName());
                return;
            }

            if (ExportParticles(node, os)) break;
            if (ExportDeforming(node, os)) break;
            if (!os.obj) return;
            float keys[36];
            if (ExportInstance(node, os, MotionKeys(node, os, keys) ? keys : NULL)) break;

            BOOL del; TriObject* keep;
            Mesh* m = RenderMesh(node, os.obj, t, del, keep);
            if (!m) return;

            size_t before = out.tris.size();
            ExportMesh(node, *m, node->GetObjTMAfterWSM(t), node->GetMtl(),
                       node->GetWireColor(), mats, out, camPos);
            DoneMesh(m, del, keep);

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

bool gGeomCacheOn = false, gGeomDirtyAll = true;
std::set<INode*> gGeomDirty;
std::map<INode*, GeomCacheEntry> gGeomCache;
void GeomCacheClear() { std::map<INode*, GeomCacheEntry>().swap(gGeomCache); gGeomDirty.clear(); gGeomDirtyAll = true; }

void ExportScene(const ExportInput& in, RtSceneData& out, ExportStats& stats)
{
    out = RtSceneData();
    stats = ExportStats();
    GrLog(_T("Export: frame %d, %d x %d, %s view"), in.t / GetTicksPerFrame(), in.width, in.height,
          in.view->projType == PROJ_PERSPECTIVE ? _T("perspective") : _T("parallel"));

    out.ambient    = ToRt(in.frp->ambient);
    out.background = ToRt(in.frp->background);

    ExportFog(in, out);

    Walker w(in, out, stats);
    if (in.root)
    {
        w.Count(in.root);
        w.Visit(in.root);
    }
    w.LightLists();
    if (in.fireLight > 0.0f)
    {
        int n = out.AddFireLights(in.fireLight, in.lightMixer);
        if (n > 0) GrLog(_T("Fire: lights the scene through %d light(s), brightness x%.2f"), n, in.fireLight);
    }
    out.lightGroups = (int)out.groupNames.size();
    if (stats.instances > 0)
        GrLog(_T("Instancing: %d instances of %d shared meshes"), stats.instances, stats.meshes);
    if (gGeomCacheOn)
    {
        GrLog(_T("Scene cache: %d object(s) reused from the last export"), stats.cachedObjects);
        gGeomDirty.clear();      // changes so far are in this export
        gGeomDirtyAll = false;
    }
    if (in.shutter > 0.0f)
        GrLog(_T("Motion blur: shutter %.2f frames, %d moving objects"), in.shutter, stats.moving);

    // No scene lights: use Max's default lights, as the scanline does.
    // (A scene whose lights are all off or ambient only stays dark, as there.)
    if (w.lightObjects == 0 && out.lights.empty() && !out.hasSkylight && in.defLights && in.numDefLights > 0)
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

    // Volume Light: its lights, as indices into the exported lights.
    for (size_t k = 0; k < s_vlPending.size(); k++)
    {
        RtFog& f = out.fogs[s_vlPending[k].fog];
        f.vlNum = 0;
        for (size_t n = 0; n < s_vlPending[k].nodes.size(); n++)
            for (size_t li = 0; li < s_lightNodes.size() && li < out.lights.size(); li++)
                if (s_lightNodes[li] == s_vlPending[k].nodes[n] && f.vlNum < RT_MAX_VLIGHTS)
                    f.vlLight[f.vlNum++] = (int)li;
        GrLog(_T("  Volume Light: %d light(s)%s"), f.vlNum, f.vlNum == 0 ? _T(" - nothing will glow (lights off or not standard lights?)") : _T(""));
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
    if (s_iesSky && out.envMode == RT_ENV_NONE)
        MakeCieSky(out);
    MakeMrSky(out);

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
    // Clay render: every material plain light grey and matt, keeping only
    // opacity cut-outs (leaves keep their shape). No glow, no reflections.
    if (in.clay)
    {
        for (size_t i = 0; i < out.materials.size(); i++)
        {
            const RtMaterial& m = out.materials[i];
            RtMaterial c;
            InitMaterial(c);
            c.diffuse = rtV(0.7f, 0.7f, 0.7f);
            c.opacity = m.opacity;
            c.opacityMap = m.opacityMap;
            c.flags = m.flags & (RT_MF_ONESIDED | RT_MF_WIRE | RT_MF_WIREUNITS | RT_MF_VARY);
            c.wireSize = m.wireSize;
            out.materials[i] = c;
        }
        GrLog(_T("Clay render: %d materials replaced by matt grey (opacity cut-outs kept)"), (int)out.materials.size());
    }
    DWORD tBvh = GetTickCount();
    out.BuildBVH();
    tBvh = GetTickCount() - tBvh;
    GrLog(_T("BVH: %d nodes, %d triangles (%d extra from spatial splits), built in %.2fs"), (int)out.nodes.size(),
          (int)out.tris.size(), out.bvhDuplicates, tBvh / 1000.0f);
    out.BuildEmitters();
    if (!out.emitTris.empty())
        GrLog(_T("Glowing triangles sampled as lights (with GI): %d"), (int)out.emitTris.size());
}
