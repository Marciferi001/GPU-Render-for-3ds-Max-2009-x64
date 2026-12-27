/**********************************************************************
    exportenv.cpp - the environment: sky and environment maps, the
    Daylight system's skies, mr Sun and Sky, fog and the other atmospheres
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
// Scene walk
//---------------------------------------------------------------------
// Volume Light: its lights are matched to the exported lights after the
// scene walk (ExportFog runs first). s_lightNodes runs parallel to
// out.lights.
std::vector<INode*> s_lightNodes;
// Daylight: the IES Sky (cloud cover, its uniform brightness) and the IES
// Sun's direction, turned into a CIE sky after the scene walk.
bool   s_iesSky = false, s_haveSun = false;
float  s_skyCover = 0.0f;
RtVec3 s_skyBase, s_sunDir;
std::vector<VlPending> s_vlPending;

//---------------------------------------------------------------------
// mr Sun / mr Sky / mr Physical Sky (mental ray's physical sun and sky).
// Max cannot evaluate them, so GPU Render has its own model, fitted to
// mental ray renders of Max 2009 (tests\probes\mrsky_fit.ms, mrsun_fit.ms):
//  - Sky: Preetham et al. 1999 with turbidity T = 2 + haze. Brightness uses
//    Preetham's distribution with the angle to the sun capped at 90 degrees
//    and zenith luminance 2.0954 (4.0453 T - 4.9710) tan(chi) render units;
//    colour uses Preetham's zenith chromaticity with refitted distribution
//    coefficients and a fitted XYZ -> RGB matrix (within 2% above 12 degrees
//    of sun height; green within 1%).
//  - Below the horizon: ground colour x (sky + sun light on a level
//    surface) / pi. Sun below the horizon: no sky (mental ray: 0.1%).
//  - Sun: normal irradiance per channel E0 exp(-m (tau0 + k beta)), air mass
//    m (Kasten-Young), beta = 0.04608 T - 0.04586 (within 1-2%).
//  - Red/Blue Tint r: red x (1 + r), blue x (1 - r); Saturation s: luminance
//    (Rec. 709) + s (colour - luminance); Multiplier scales the sky only.
//---------------------------------------------------------------------
bool s_mrSky = false;           // an mr Sky light is on
bool s_mrEnv = false;           // the environment map is mr Physical Sky
Animatable* s_mrEnvMap = NULL;  // ... that map (its sun disc settings)
bool s_mrSunFound = false;      // an mr Sun exists (its direction is known)
RtVec3 s_mrSunDir;              // towards the sun
MrSkySettings s_mrSkyS, s_mrEnvS;
std::vector<MrSunPending> s_mrSuns;

static float MrPerez(float th, float g, const float* c)
{
    return (1.0f + c[0] * expf(c[1] / rtMaxf(cosf(th), 1e-3f))) * (1.0f + c[2] * expf(c[3] * g) + c[4] * cosf(g) * cosf(g));
}

// Sky radiance (render units, before tint and multiplier) for a direction
// above the horizon; sun = towards the sun (above the horizon).
static RtVec3 MrSkyRgb(float T, RtVec3 sun, RtVec3 d)
{
    static const float px[10] = { -0.018856f, -0.238841f, -0.063697f, 0.003525f, 0.000461f, 0.228784f, -0.097877f, -0.583879f, -0.003036f, 0.082756f };
    static const float py[10] = { -0.016309f, -0.261022f, -0.114551f, 0.052991f, -0.010557f, 0.211091f, -0.05578f, -1.905262f, -0.012343f, 0.048334f };
    static const float M[9] = { 2.21456f, -0.659011f, -0.436915f, -0.641951f, 1.594126f, 0.025122f, -0.08823f, -0.099891f, 1.085121f };
    const float kPi = 3.14159265358979f;
    float cY[5] = { 0.1787f * T - 1.4630f, -0.3554f * T + 0.4275f, -0.0227f * T + 5.3251f, 0.1206f * T - 2.5771f, -0.0670f * T + 0.3703f };
    float cx[5], cy[5];
    for (int i = 0; i < 5; i++) { cx[i] = px[2 * i] * T + px[2 * i + 1]; cy[i] = py[2 * i] * T + py[2 * i + 1]; }
    float ths = acosf(rtMinf(1.0f, rtMaxf(-1.0f, sun.z)));
    float th = acosf(rtMinf(1.0f, rtMaxf(-1.0f, d.z)));
    float g = acosf(rtMinf(1.0f, rtMaxf(-1.0f, rtDot(d, sun))));
    float gc = rtMinf(g, 0.5f * kPi);
    float chi = (4.0f / 9.0f - T / 120.0f) * (kPi - 2.0f * ths);
    float Yz = 2.0954f * (4.0453f * T - 4.9710f) * tanf(chi);
    float t3 = ths * ths * ths, t2 = ths * ths;
    float xz = (0.00166f * t3 - 0.00375f * t2 + 0.00209f * ths) * T * T
             + (-0.02903f * t3 + 0.06377f * t2 - 0.03202f * ths + 0.00394f) * T
             + (0.11693f * t3 - 0.21196f * t2 + 0.06052f * ths + 0.25886f);
    float yz = (0.00275f * t3 - 0.00610f * t2 + 0.00317f * ths) * T * T
             + (-0.04214f * t3 + 0.08970f * t2 - 0.04153f * ths + 0.00516f) * T
             + (0.15346f * t3 - 0.26756f * t2 + 0.06670f * ths + 0.26688f);
    float Y = Yz * MrPerez(th, gc, cY) / MrPerez(0.0f, ths, cY);
    float x = xz * MrPerez(th, g, cx) / MrPerez(0.0f, ths, cx);
    float y = yz * MrPerez(th, g, cy) / MrPerez(0.0f, ths, cy);
    if (y <= 1e-4f || Y <= 0.0f) return rtV(0.0f, 0.0f, 0.0f);
    float X = x / y * Y, Z = (1.0f - x - y) / y * Y;
    return rtV(rtMaxf(0.0f, M[0] * X + M[1] * Y + M[2] * Z), rtMaxf(0.0f, M[3] * X + M[4] * Y + M[5] * Z),
               rtMaxf(0.0f, M[6] * X + M[7] * Y + M[8] * Z));
}

// The sun's light on a surface facing it (render units), sun height in
// degrees; 0 below the horizon.
static RtVec3 MrSunRgb(float altDeg, float T)
{
    if (altDeg <= 0.0f) return rtV(0.0f, 0.0f, 0.0f);
    static const float p[9] = { 269.4776f, 0.1076f, 1.8905f, 267.1553f, 0.1299f, 2.1624f, 244.1817f, 0.1936f, 2.6404f };
    float m = 1.0f / (sinf(altDeg * 0.0174533f) + 0.50572f * powf(altDeg + 6.07995f, -1.6364f));
    float beta = 0.04608f * T - 0.04586f;
    return rtV(p[0] * expf(-m * (p[1] + p[2] * beta)), p[3] * expf(-m * (p[4] + p[5] * beta)), p[6] * expf(-m * (p[7] + p[8] * beta)));
}

static RtVec3 MrTint(RtVec3 c, float red, float sat)
{
    c = rtV(c.x * (1.0f + red), c.y, c.z * (1.0f - red));
    float l = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    return rtV(rtMaxf(0.0f, l + sat * (c.x - l)), rtMaxf(0.0f, l + sat * (c.y - l)), rtMaxf(0.0f, l + sat * (c.z - l)));
}

MrSkySettings MrReadSky(Animatable* a, TimeValue t)
{
    MrSkySettings s;
    s.mult = PbFloat(a, _T("Multiplier"), t, 1.0f);
    s.haze = rtMaxf(0.0f, rtMinf(15.0f, PbFloat(a, _T("Haze"), t, 0.0f)));
    s.red = PbFloat(a, _T("Redness"), t, 0.0f);
    s.sat = PbFloat(a, _T("Saturation"), t, 1.0f);
    Color gc = PbColor(a, _T("Ground_Color"), t, Color(0.2f, 0.2f, 0.2f));
    s.ground = rtV(gc.r, gc.g, gc.b);
    return s;
}

//---------------------------------------------------------------------
// Environment
//---------------------------------------------------------------------

// Keeps at most 4 saved skies (about 100 MB each): deletes the oldest ones first.
static void GrPruneSkies()
{
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    if (n == 0 || n > MAX_PATH - 64) return;
    for (int guard = 0; guard < 64; guard++)
    {
        WIN32_FIND_DATAA fd, oldest;
        int count = 0;
        HANDLE h = FindFirstFileA((std::string(tmp) + "gpurender_sky_*.bin").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do
        {
            if (count++ == 0 || CompareFileTime(&fd.ftLastWriteTime, &oldest.ftLastWriteTime) < 0) oldest = fd;
        }
        while (FindNextFileA(h, &fd));
        FindClose(h);
        if (count < 4 || !DeleteFileA((std::string(tmp) + oldest.cFileName).c_str())) return;
    }
}

struct BakedEnv { int w, h; bool screen; std::vector<float> img; };
static std::map<Texmap*, BakedEnv> gEnvCache;    // kept between renders (see the bake cache in export.cpp)

// Bakes the environment map: screen-mapped maps at render resolution,
// everything else into a lat-long image matching rtDirToLatLong().
void BakeEnvironment(const ExportInput& in, RtSceneData& out, ExportStats& stats)
{
    Texmap* env = in.rp->envMap;
    if (env && IsVRay(env))
    {
        GrLog(_T("Environment map %s: V-Ray map, not supported - skipped"), Describe(env).data());
        stats.failedMaps++;
        env = NULL;
    }
    if (!env) return;
    // mr Physical Sky: Max cannot evaluate it (it bakes black); MakeMrSky
    // builds it from its settings (or the mr Sky's, when it inherits them).
    {
        TSTR ecls;
        env->GetClassName(ecls);
        if (_tcsicmp(ecls.data(), _T("mr Physical Sky")) == 0)
        {
            s_mrEnv = true;
            s_mrEnvMap = env;
            s_mrEnvS = MrReadSky(env, in.t);
            if (PbInt(env, _T("InheritFromSky"), in.t, 1) && s_mrSky) s_mrEnvS = s_mrSkyS;
            return;
        }
    }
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

    // ... or from an earlier Max session: saved in the temp folder under a key
    // made of the size and the same 64 check points.
    std::string skyFile;
    if (!reused && !screen && (size_t)w * h > 500000)
    {
        std::vector<int> xs, ys;
        CheckPoints(w, h, xs, ys);
        std::vector<float> probe(xs.size() * 3 + 2);
        probe[0] = (float)w; probe[1] = (float)h;
        bool ok = true;
        for (size_t i = 0; i < xs.size() && ok; i++)
            ok = EnvEval::Texel(env, sc, out.cam, camPos, screen, xs[i], ys[i], w, h, &probe[i * 3 + 2]);
        TSTR name = Describe(env);
        char tmp[MAX_PATH], file[64];
        DWORD n = GetTempPathA(MAX_PATH, tmp);
        if (ok && n > 0 && n < MAX_PATH - 64)
        {
            GrKey key = grHash(&probe[0], probe.size() * sizeof(float), grHash(name.data(), name.Length() * sizeof(TCHAR)));
            sprintf(file, "gpurender_sky_%08x%08x.bin", (unsigned)(key >> 32), (unsigned)key);
            skyFile = std::string(tmp) + file;
            DWORD tb = GetTickCount();
            if (FILE* fs = fopen(skyFile.c_str(), "rb"))
            {
                std::vector<float> d((size_t)w * h * 3);
                char more;
                if (fread(&d[0], d.size() * sizeof(float), 1, fs) == 1 && fread(&more, 1, 1, fs) == 0)
                {
                    img.swap(d);
                    reused = true;
                    BakedEnv& b = gEnvCache[env];
                    b.w = w; b.h = h; b.screen = screen; b.img = img;
                    GrLog(_T("  environment read from disk in %.2fs (%hs)"), (GetTickCount() - tb) / 1000.0f, file);
                }
                fclose(fs);
            }
        }
    }

    if (!reused)
    {
        // One thread: Max's map evaluation serialises internally, so more
        // threads made this slower (24 s instead of 12 s for 4096 x 2048).
        DWORD tb = GetTickCount();
        img.assign((size_t)w * h * 3, 0.0f);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (!EnvEval::Texel(env, sc, out.cam, camPos, screen, x, y, w, h, &img[((size_t)y * w + x) * 3]))
                {
                    stats.failedMaps++;
                    img.clear();
                    return;
                }
        GrLog(_T("  environment baked in %.2fs"), (GetTickCount() - tb) / 1000.0f);
        if (gEnvCache.size() >= 4) gEnvCache.clear();
        BakedEnv& b = gEnvCache[env];
        b.w = w; b.h = h; b.screen = screen;
        b.img = img;
        if (!skyFile.empty())
        {
            GrPruneSkies();
            if (FILE* fs = fopen(skyFile.c_str(), "wb"))
            {
                bool ok = fwrite(&img[0], img.size() * sizeof(float), 1, fs) == 1;
                if (fclose(fs) != 0 || !ok) DeleteFileA(skyFile.c_str());
            }
        }
    }
    out.envW = w;
    out.envH = h;
    out.envMode = screen ? RT_ENV_SCREEN : RT_ENV_LATLONG;
    out.BuildSkyCdf();
    stats.envMap = true;

    float peak = 0.0f;
    for (size_t i = 0; i < img.size(); i++) if (img[i] > peak) peak = img[i];
    GrLog(_T("Environment %s: %s %d x %d, brightest value %.2f%s"), Describe(env).data(),
          screen ? _T("screen") : _T("spherical"), w, h, peak, peak > 1.0f ? _T(" (HDR)") : _T(""));
    if (reused)
        GrLog(_T("  (reused cached environment)"));
}

// Temporary probe: Max's atmosphere (Fog, Volume Fog) sampled along known
// camera-space segments and logged, to match its formulas on the GPU.
// MAXScript (maxscrpt.lib): Fog's Exponential option has no C++ getter.
extern __declspec(dllimport) BOOL ExecuteMAXScriptScript(MCHAR* s, BOOL quietErrors, FPValue* fpv);

// One number from a MAXScript expression (ints and booleans included).
bool MxsNumber(const TCHAR* expr, float& out)
{
    FPValue v;
    if (!ExecuteMAXScriptScript(const_cast<TCHAR*>(expr), TRUE, &v)) return false;
    switch (v.type)
    {
    case TYPE_FLOAT: case TYPE_ANGLE: case TYPE_PCNT_FRAC: case TYPE_WORLD: case TYPE_COLOR_CHANNEL:
        out = v.f; return true;
    case TYPE_INT: case TYPE_INDEX: case TYPE_TIMEVALUE: case TYPE_RADIOBTN_INDEX:
        out = (float)v.i; return true;
    case TYPE_BOOL:
        out = v.i ? 1.0f : 0.0f; return true;
    case TYPE_DOUBLE:
        out = (float)v.dbl; return true;
    default:
        return false;
    }
}

// Gizmos of a Volume Fog or Fire Effect (SphereGizmo, BoxGizmo, CylGizmo):
// the list may have empty slots. Returns how many gizmos it has.
static int ReadGizmos(int index, TimeValue t, RtFog& f, int& gizmosSkipped)
{
    TCHAR cmd[512];
    Atmospheric* atm = GetCOREInterface()->GetAtmospheric(index);
    int ng = 0;
    f.numGizmos = 0;
    gizmosSkipped = 0;
    for (int k = 0; atm && k < atm->NumGizmos(); k++)
    {
        INode* node = atm->GetGizmo(k);
        if (!node) continue;
        ng++;
        Object* obj = node->GetObjectRef() ? node->GetObjectRef()->FindBaseObject() : NULL;
        TSTR cn;
        if (obj) obj->GetClassName(cn);
        int shape = !obj ? -1 : (_tcsstr(cn.data(), _T("Sphere")) ? 0 : (_tcsstr(cn.data(), _T("Box")) ? 1 : (_tcsstr(cn.data(), _T("Cyl")) ? 2 : -1)));
        if (shape < 0 || f.numGizmos >= RT_MAX_FOG_GIZMOS) { gizmosSkipped++; continue; }
        TCHAR g[128];
        _stprintf(g, _T("(getGizmo (getAtmospheric %d) %d)"), index + 1, k + 1);
        float d[3] = { 0, 0, 0 };
        bool ok = true;
        const TCHAR* dims[3][3] = { { _T("radius"), NULL, NULL }, { _T("width"), _T("length"), _T("height") },
                                    { _T("radius"), NULL, _T("height") } };
        for (int c = 0; c < 3 && ok; c++)
            if (dims[shape][c])
            {
                _stprintf(cmd, _T("%s.%s"), g, dims[shape][c]);
                ok = MxsNumber(cmd, d[c]);
            }
        if (!ok) { gizmosSkipped++; continue; }
        Matrix3 w2g = Inverse(node->GetObjTMAfterWSM(t));
        RtFogGizmo& z = f.gizmos[f.numGizmos++];
        z.shape = shape;
        z.r0 = ToRt(w2g.GetRow(0)); z.r1 = ToRt(w2g.GetRow(1)); z.r2 = ToRt(w2g.GetRow(2)); z.t = ToRt(w2g.GetRow(3));
        z.a = shape == 1 ? 0.5f * d[0] : d[0];
        z.b = 0.5f * d[1];
        z.c = d[2];
    }
    return ng;
}

// Volume Fog: no C++ interface, so its settings and gizmos are read with
// MAXScript, one value at a time. Returns false if they could not be read.
static bool ReadVolumeFog(int index, TimeValue t, RtFog& f, int& gizmosSkipped)
{
    TCHAR cmd[512];
    const TCHAR* names[19] = { _T("Density"), _T("Step_Size"), _T("Max_Steps"), _T("Exponential"), _T("Fog_Background"),
                               _T("Noise_Type"), _T("size"), _T("levels"), _T("phase"), _T("Uniformity"),
                               _T("Low_Threshold"), _T("High_Threshold"), _T("invert"), _T("Wind_Direction"),
                               _T("Wind_Strength"), _T("Soften_Gizmo_Edges"), _T("fog_color.r"), _T("fog_color.g"),
                               _T("fog_color.b") };
    float x[19];
    for (int k = 0; k < 19; k++)
    {
        _stprintf(cmd, _T("(getAtmospheric %d).%s"), index + 1, names[k]);
        if (!MxsNumber(cmd, x[k]))
        {
            GrLog(_T("  (could not read %s)"), names[k]);
            return false;
        }
    }
    f.type = RT_FOG_VOLUME;
    f.density = x[0] / 1000.0f;
    f.step = x[1] > 0.0f ? x[1] : 1.0f;
    f.maxSteps = (int)x[2];
    f.expo = x[3] != 0.0f;
    f.fogBG = x[4] != 0.0f;
    f.noiseType = (int)x[5];
    f.size = x[6]; f.levels = x[7]; f.phase = x[8]; f.uniformity = x[9];
    f.low = x[10]; f.high = x[11]; f.invert = x[12] != 0.0f;
    // Wind: Max's directions front, back, left, right, top, bottom: where the
    // wind comes from (measured: wind from the left moves the fog right by
    // strength x phase units).
    static const float wd[6][3] = { { 0, -1, 0 }, { 0, 1, 0 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    int w = (int)x[13]; if (w < 0 || w > 5) w = 0;
    f.wind = rtV(wd[w][0], wd[w][1], wd[w][2]) * (x[14] * f.phase);
    f.soften = x[15];
    f.color = rtV(x[16], x[17], x[18]) * (1.0f / 255.0f);
    int ng = ReadGizmos(index, t, f, gizmosSkipped);
    // Gizmos that could not be used: rather no fog than fog everywhere.
    if (ng > 0 && f.numGizmos == 0) return false;
    return true;
}

// IES Sky (no environment map): Max's own sky, measured with Scanline +
// Light Tracer in a Daylight system (sun at 24, 47 and 75 degrees; walls
// facing the four directions within 0.03 of Max's).
// How much it lights a level surface, in render units per colour x
// multiplier: the IESNA daylight formulas (klux) times 2.09, 2.09, 2.2:
//   clear (cover 0)          0.8 + 15.5 sqrt(sin alt)
//   partly cloudy (0.5)      0.3 + 45 sin alt
//   overcast (1)             0.3 + 21 sin alt
// Its shape by direction (CIE sky formula): clear sky (type 12) at cover 0,
// a = -1.04, b = -0.83, c = 5, d = -1.5, e = 0 at 0.5 (fits Max's partly
// cloudy sky within 0.002), overcast with a = 3.4 at 1. Max does not blend:
// covers below 0.35 are clear, 0.35 to 0.75 partly cloudy, above overcast.
// Nothing comes from below the horizon; with the sun below it the sky is
// dark (Max: zero at night). Lights the scene only; the camera
// still sees the background colour.
static float CieSkyLum(const float* p, RtVec3 dir, RtVec3 sun)
{
    const float kPi = 3.14159265358979f;
    float chi = acosf(rtMaxf(-1.0f, rtMinf(1.0f, rtDot(dir, sun))));
    float phi = 1.0f + p[0] * expf(p[1] / rtMaxf(dir.z, 0.01f));
    float f = 1.0f + p[2] * (expf(p[3] * chi) - expf(p[3] * kPi * 0.5f)) + p[4] * cosf(chi) * cosf(chi);
    return rtMaxf(phi * f, 0.0f);
}

void MakeCieSky(RtSceneData& out)
{
    const float kPi = 3.14159265358979f;
    static const float clear[5] = { -1.0f, -0.32f, 10.0f, -3.0f, 0.45f };
    // Partly cloudy and overcast: fitted to Max's Light Tracer (overcast is a
    // little flatter than CIE type 1).
    static const float partly[5] = { -1.04f, -0.83f, 5.0f, -1.5f, 0.0f };
    static const float overcast[5] = { 3.4f, -0.7f, 0.0f, -1.0f, 0.0f };
    float cv = s_skyCover < 0.0f ? 0.0f : (s_skyCover > 1.0f ? 1.0f : s_skyCover);
    RtVec3 sun = s_haveSun ? rtNormalize(s_sunDir) : rtV(0.0f, 0.0f, 1.0f);
    float alt = asinf(rtMaxf(-1.0f, rtMinf(1.0f, sun.z)));
    float sa = sinf(rtMaxf(alt, 0.0f));
    if (sun.z <= 0.0f)
    {
        // Sun below the horizon: Max's sky gives no light (night).
        out.skyColor = rtV(0.0f, 0.0f, 0.0f);
        out.hasSkylight = false;
        GrLog(_T("  IES sky: sun below the horizon, the sky gives no light (as Max)"));
        return;
    }
    // Max's three skies (no blending between them): level-surface light and shape.
    int kind = cv < 0.35f ? 0 : (cv <= 0.75f ? 1 : 2);
    float Eh = kind == 0 ? 2.09f * (0.8f + 15.5f * sqrtf(sa)) : kind == 1 ? 2.09f * (0.3f + 45.0f * sa) : 2.2f * (0.3f + 21.0f * sa);
    const float* pa = kind == 0 ? clear : kind == 1 ? partly : overcast;
    const int w = 256, h = 128;
    std::vector<float> L1((size_t)w * h, 0.0f);
    double E1 = 0.0;
    for (int y = 0; y < h; y++)
    {
        float v = 1.0f - (y + 0.5f) / h;
        float lat = (v - 0.5f) * kPi;
        float dw = (2.0f * kPi / w) * (kPi / h) * cosf(lat);
        for (int x = 0; x < w; x++)
        {
            RtVec3 dir = rtLatLongToDir((x + 0.5f) / w, v);
            if (dir.z <= 0.0f) continue;
            size_t p = (size_t)y * w + x;
            L1[p] = CieSkyLum(pa, dir, sun);
            E1 += L1[p] * dir.z * dw;
        }
    }
    if (E1 <= 0.0) return;
    float s1 = (float)(Eh / E1);
    out.envTexels.assign((size_t)w * h * 3, 0.0f);
    for (size_t p = 0; p < L1.size(); p++)
    {
        float l = L1[p] * s1;
        out.envTexels[p * 3 + 0] = s_skyBase.x * l;
        out.envTexels[p * 3 + 1] = s_skyBase.y * l;
        out.envTexels[p * 3 + 2] = s_skyBase.z * l;
    }
    out.envW = w; out.envH = h;
    out.envMode = RT_ENV_SKYLIGHT;
    out.BuildSkyCdf();
    GrLog(_T("  IES sky: cover %.2f, sun %.0f degrees up%s, lights a level surface with %.1f x colour x multiplier"), cv,
          alt * 57.2958f, s_haveSun ? _T("") : _T(" (no IES Sun: assumed overhead)"), Eh);
}

// mr Sun colours and the mr sky image (see MrSkyRgb). The camera sees the sky
// when the environment map is mr Physical Sky; an mr Sky light alone only
// lights the scene.
float gMrPhysBoost = 1.0f;

// Colour correction of the mr Sky, measured against mental ray (final
// gather) on a grey box lit by the mr Sky alone (tests\probes\mrfg_view.ms,
// 8 Dec 2026): GPU / mental ray per channel by sun height (35, 47, 59, 75
// degrees: 8, 9, 10, 12 h in that scene) and haze (0, 2, 5, 7, 8.5, 12, 15). The correction
// brings each to the value at noon and haze 0 (1.030 1.011 1.033: that small
// difference is left). Without it the sky was up to 15% too blue at haze
// 5-7, up to 12% too red at a low sun, and 8% too blue at haze 0 at 35 degrees.
static RtVec3 MrSkyFix(float haze, float alt)
{
    static const float hz[] = { 0.0f, 2.0f, 5.0f, 7.0f, 8.5f, 12.0f, 15.0f };
    static const float al[] = { 35.0f, 47.0f, 59.0f, 75.0f };
    static const float r[4][7][3] = {
        { { 1.036f, 1.025f, 1.082f }, { 1.057f, 1.035f, 1.096f }, { 1.099f, 1.044f, 1.069f }, { 1.119f, 1.044f, 1.046f },
          { 1.120f, 1.034f, 1.021f }, { 1.087f, 1.011f, 0.989f }, { 1.047f, 1.015f, 0.964f } },
        { { 1.024f, 1.013f, 1.069f }, { 1.034f, 1.028f, 1.101f }, { 1.071f, 1.050f, 1.108f }, { 1.092f, 1.049f, 1.069f },
          { 1.103f, 1.043f, 1.040f }, { 1.087f, 1.013f, 0.996f }, { 1.061f, 1.001f, 0.967f } },
        { { 1.018f, 1.012f, 1.045f }, { 1.023f, 1.023f, 1.103f }, { 1.048f, 1.055f, 1.144f }, { 1.076f, 1.077f, 1.131f },
          { 1.085f, 1.070f, 1.083f }, { 1.080f, 1.028f, 0.999f }, { 1.067f, 1.001f, 0.965f } },
        { { 1.030f, 1.011f, 1.033f }, { 1.020f, 1.022f, 1.106f }, { 1.022f, 1.048f, 1.145f }, { 1.037f, 1.077f, 1.145f },
          { 1.042f, 1.082f, 1.110f }, { 1.038f, 1.044f, 0.992f }, { 1.043f, 1.012f, 0.950f } } };
    const int nh = 7, na = 4;
    haze = rtMaxf(hz[0], rtMinf(haze, hz[nh - 1]));
    alt = rtMaxf(al[0], rtMinf(alt, al[na - 1]));
    int i = 0, j = 0;
    while (i < nh - 2 && haze > hz[i + 1]) i++;
    while (j < na - 2 && alt > al[j + 1]) j++;
    float fh = (haze - hz[i]) / (hz[i + 1] - hz[i]), fa = (alt - al[j]) / (al[j + 1] - al[j]);
    float c[3];
    for (int k = 0; k < 3; k++)
    {
        float a0 = r[j][i][k] + (r[j][i + 1][k] - r[j][i][k]) * fh;
        float a1 = r[j + 1][i][k] + (r[j + 1][i + 1][k] - r[j + 1][i][k]) * fh;
        c[k] = r[3][0][k] / (a0 + (a1 - a0) * fa);
    }
    return rtV(c[0], c[1], c[2]);
}

void MakeMrSky(RtSceneData& out)
{
    const float kPi = 3.14159265358979f;
    RtVec3 sun = s_mrSunFound ? s_mrSunDir : rtV(0.0f, 0.0f, 1.0f);
    float alt = asinf(rtMaxf(-1.0f, rtMinf(1.0f, sun.z))) * 57.2958f;
    for (size_t i = 0; i < s_mrSuns.size(); i++)
    {
        const MrSunPending& p = s_mrSuns[i];
        float haze = p.haze, red = p.red, sat = p.sat;
        if (p.inherit && (s_mrSky || s_mrEnv))
        {
            const MrSkySettings& s = s_mrSky ? s_mrSkyS : s_mrEnvS;
            haze = s.haze; red = s.red; sat = s.sat;
        }
        RtVec3 E = MrTint(MrSunRgb(alt, 2.0f + haze), red, sat) * p.mult;
        out.lights[p.light].color = E * (gMrPhysBoost / kPi);   // a direct light of colour C gives albedo x C x cos
        GrLog(_T("mr Sun: %.0f degrees up, haze %.1f: light on a surface facing it %.1f %.1f %.1f x multiplier %.2f"),
              alt, haze, E.x / rtMaxf(p.mult, 1e-6f), E.y / rtMaxf(p.mult, 1e-6f), E.z / rtMaxf(p.mult, 1e-6f), p.mult);
    }
    if (!s_mrSky && !s_mrEnv) return;
    if (out.envMode != RT_ENV_NONE)
    {
        if (s_mrSky)
            GrLog(_T("  mr Sky: the environment map lights the scene instead (mental ray: the mr Sky light; use mr Physical Sky as the environment)"));
        return;
    }
    const MrSkySettings& s = s_mrEnv ? s_mrEnvS : s_mrSkyS;
    const int w = 256, h = 128;
    out.envTexels.assign((size_t)w * h * 3, 0.0f);
    if (sun.z > 0.0f)
    {
        float T = 2.0f + s.haze;
        const RtVec3 hazeFix = MrSkyFix(s.haze, alt);
        // Above the horizon, and the light it gives a level surface.
        RtVec3 Esky = rtV(0.0f, 0.0f, 0.0f);
        for (int y = 0; y < h; y++)
        {
            float v = 1.0f - (y + 0.5f) / h;
            float lat = (v - 0.5f) * kPi;
            float dw = (2.0f * kPi / w) * (kPi / h) * cosf(lat);
            for (int x = 0; x < w; x++)
            {
                RtVec3 d = rtLatLongToDir((x + 0.5f) / w, v);
                if (d.z <= 0.0f) continue;
                RtVec3 c = MrTint(MrSkyRgb(T, sun, d), s.red, s.sat) * hazeFix * s.mult;
                float* o = &out.envTexels[((size_t)y * w + x) * 3];
                o[0] = c.x; o[1] = c.y; o[2] = c.z;
                Esky = Esky + c * (d.z * dw);
            }
        }
        // Below: the ground, lit by the sky and the sun.
        RtVec3 Esun = MrTint(MrSunRgb(alt, T), s.red, s.sat) * sun.z;
        RtVec3 gr = rtV(s.ground.x * (Esky.x + Esun.x), s.ground.y * (Esky.y + Esun.y), s.ground.z * (Esky.z + Esun.z)) * (1.0f / kPi);
        for (int y = 0; y < h; y++)
        {
            float v = 1.0f - (y + 0.5f) / h;
            for (int x = 0; x < w; x++)
            {
                RtVec3 d = rtLatLongToDir((x + 0.5f) / w, v);
                if (d.z > 0.0f) continue;
                float* o = &out.envTexels[((size_t)y * w + x) * 3];
                o[0] = gr.x; o[1] = gr.y; o[2] = gr.z;
            }
        }
        GrLog(_T("  mr sky: sun %.0f degrees up, haze %.1f, multiplier %.2f: lights a level surface with %.1f %.1f %.1f; ground %.2f %.2f %.2f"),
              alt, s.haze, s.mult, Esky.x, Esky.y, Esky.z, gr.x, gr.y, gr.z);
    }
    else
        GrLog(_T("  mr sky: sun below the horizon - the sky is dark (mental ray: about 0.1%% of daylight)"));
    for (size_t i = 0; i < out.envTexels.size(); i++) out.envTexels[i] *= gMrPhysBoost;
    out.envW = w; out.envH = h;
    out.envMode = s_mrEnv ? RT_ENV_LATLONG : RT_ENV_SKYLIGHT;
    out.BuildSkyCdf();
    if (s_mrEnv && s_mrSunFound && sun.z > -0.01f && !s_mrSuns.empty())
    {
        // The sun disc: the mr Sun's light spread over the real sun's size
        // (0.2665 degrees radius), drawn Disk Scale times larger, x Disk
        // Intensity, as mr Physical Sky's Sun Disk Appearance.
        const float r0 = 0.2665f * kPi / 180.0f;
        float scale = PbFloat(s_mrEnvMap, _T("sun_disk_scale"), 0, 4.0f);
        float inten = PbFloat(s_mrEnvMap, _T("sun_disk_intensity"), 0, 1.0f);
        float omega = 2.0f * kPi * (1.0f - cosf(r0));
        RtVec3 E = out.lights[s_mrSuns[0].light].color * kPi;      // light colour C -> irradiance C x pi
        out.sunDisc = E * (inten / omega);
        // Its full brightness (thousands of times the sky's) turns every
        // pixel it touches at all white, so its edge comes out as blocky
        // as the pixels. Capped at 16 x the brightest sky it still burns
        // out, but a partly covered pixel gets a partial value: a round edge.
        float skyMax = 0.0f;
        for (size_t i = 0; i < out.envTexels.size(); i++) skyMax = rtMaxf(skyMax, out.envTexels[i]);
        float discMax = rtMaxf(out.sunDisc.x, rtMaxf(out.sunDisc.y, out.sunDisc.z));
        if (skyMax > 0.0f && discMax > 16.0f * skyMax) out.sunDisc = out.sunDisc * (16.0f * skyMax / discMax);
        out.sunDiscDir = sun;
        out.sunDiscCos = cosf(r0 * rtMaxf(scale, 0.1f));
        GrLog(_T("  mr Physical Sky: the camera sees the sky and the sun disc (scale %.1f, intensity %.2f)"), scale, inten);
    }
    else if (s_mrEnv)
        GrLog(_T("  mr Physical Sky: the camera sees the sky"));
    if (!s_mrSunFound)
        GrLog(_T("  mr sky: no mr Sun in the scene - sun assumed overhead"));
}

// Bakes one of Fog's maps for the GPU: screen-mapped maps per pixel of the
// frame (at most 1024 wide), others as a lat-long image by direction (as
// the environment). Returns the texture index, or -1.
static int BakeFogMap(const ExportInput& in, RtSceneData& out, Texmap* tex, int& screen)
{
    if (!tex) return -1;
    PrepareTexmap(tex, in.t);
    UVGen* g = tex->GetTheUVGen();
    screen = (g && g->IsStdUVGen() && static_cast<StdUVGen*>(g)->GetCoordMapping(0) == UVMAP_SCREEN_ENV) ? 1 : 0;
    int w, h;
    if (screen)
    {
        float k = in.width > 1024 ? 1024.0f / in.width : 1.0f;
        w = (int)(in.width * k + 0.5f); h = (int)(in.height * k + 0.5f);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
    }
    else { w = 1024; h = 512; }
    Matrix3 w2c = in.view->affineTM;
    MapContext sc(in.t, w2c);
    sc.SetFilterSize(1.0f / w, 1e-3f);
    Point3 camPos = Inverse(w2c).GetTrans();
    RtCamera cam;
    memset(&cam, 0, sizeof(cam));
    MakeCamera(*in.view, w, h, in.pixelAspect, cam);
    const float kPi = 3.14159265358979f;
    std::vector<unsigned int> img((size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            float u = (x + 0.5f) / w, v = 1.0f - (y + 0.5f) / h;
            RtVec3 d;
            if (screen) { RtVec3 o; rtCameraRay(cam, x + 0.5f, y + 0.5f, o, d); }
            else
            {
                float phi = (u - 0.5f) * 2.0f * kPi, lat = (v - 0.5f) * kPi;
                d = rtV(cosf(lat) * cosf(phi), cosf(lat) * sinf(phi), sinf(lat));
            }
            Point3 dw(d.x, d.y, d.z);
            sc.SetScreen(u, v, x, y);
            sc.SetAllUVW(Point3(u, v, 0.0f));
            sc.SetPoint(camPos + dw * 1000.0f, -dw, dw);
            AColor c(0.0f, 0.0f, 0.0f, 1.0f);
            if (!SafeEvalColor(tex, sc, c)) return -1;
            img[(size_t)y * w + x] = PackColor(c);
        }
    return out.AddTexture(&img[0], w, h, 0);
}

// Max's Fog atmospheric effects (Standard and Layered) for the GPU. Other
// atmospherics, and Fog's maps and horizon noise, are logged and skipped.
static bool ReadVolumeLight(int index, RtFog& f, std::vector<INode*>& nodes)
{
    TCHAR cmd[256];
    const TCHAR* names[17] = { _T("Density"), _T("Max_Light"), _T("Min_Light"), _T("Exponential"), _T("Atten__Start"),
                               _T("Atten__End"), _T("Noise_On"), _T("Noise_Amount"), _T("Noise_Type"), _T("size"),
                               _T("levels"), _T("Uniformity"), _T("Low_Threshold"), _T("High_Threshold"), _T("invert"),
                               _T("Wind_Direction"), _T("Wind_Strength") };
    float x[17];
    for (int k = 0; k < 17; k++)
    {
        _stprintf(cmd, _T("(getAtmospheric %d).%s"), index + 1, names[k]);
        if (!MxsNumber(cmd, x[k])) return false;
    }
    float ph = 0.0f, c[3] = { 1, 1, 1 }, useAttCol = 0.0f;
    _stprintf(cmd, _T("(getAtmospheric %d).phase"), index + 1); MxsNumber(cmd, ph);
    const TCHAR* ch[3] = { _T("r"), _T("g"), _T("b") };
    for (int k = 0; k < 3; k++)
    {
        _stprintf(cmd, _T("(getAtmospheric %d).fog_color.%s"), index + 1, ch[k]);
        if (MxsNumber(cmd, c[k])) c[k] /= 255.0f;
    }
    _stprintf(cmd, _T("(getAtmospheric %d).Use_Attenuation_Color"), index + 1); MxsNumber(cmd, useAttCol);
    f.type = RT_FOG_VLIGHT;
    f.density = x[0];
    f.maxLight = x[1] / 100.0f; f.minLight = x[2] / 100.0f;
    f.expo = x[3] != 0.0f;
    f.attenStart = x[4] / 100.0f; f.attenEnd = x[5] / 100.0f;
    f.noiseOn = x[6] != 0.0f; f.noiseAmount = x[7];
    f.noiseType = (int)x[8]; f.size = x[9]; f.levels = x[10]; f.uniformity = x[11];
    f.low = x[12]; f.high = x[13]; f.invert = x[14] != 0.0f; f.phase = ph;
    static const float wd[6][3] = { { 0, -1, 0 }, { 0, 1, 0 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    int w = (int)x[15]; if (w < 0 || w > 5) w = 0;
    f.wind = rtV(wd[w][0], wd[w][1], wd[w][2]) * (x[16] * ph);
    f.color = rtV(c[0], c[1], c[2]);
    if (useAttCol != 0.0f) GrLog(_T("  Volume Light: Attenuation Color is not supported - ignored"));
    Atmospheric* atm = GetCOREInterface()->GetAtmospheric(index);
    for (int k = 0; atm && k < atm->NumGizmos(); k++)
        if (INode* n = atm->GetGizmo(k)) nodes.push_back(n);
    return true;
}

// Fire Effect: settings with MAXScript, gizmos as Volume Fog's.
static bool ReadFire(int index, TimeValue t, RtFog& f, int& skipped)
{
    TCHAR cmd[256];
    const TCHAR* names[11] = { _T("Flame_Type"), _T("Stretch"), _T("Regularity"), _T("Flame_Size"), _T("Flame_Detail"),
                               _T("Density"), _T("phase"), _T("Drift"), _T("Explosion"), _T("Smoke"), _T("Fury") };
    float x[11];
    for (int k = 0; k < 11; k++)
    {
        _stprintf(cmd, _T("(getAtmospheric %d).%s"), index + 1, names[k]);
        if (!MxsNumber(cmd, x[k])) return false;
    }
    RtVec3* cols[3] = { &f.color, &f.outerCol, &f.smokeCol };
    const TCHAR* cn[3] = { _T("Inner_Color"), _T("Outer_Color"), _T("Smoke_Color") };
    const TCHAR* ch[3] = { _T("r"), _T("g"), _T("b") };
    for (int c = 0; c < 3; c++)
    {
        float v[3] = { 0, 0, 0 };
        for (int k = 0; k < 3; k++)
        {
            _stprintf(cmd, _T("(getAtmospheric %d).%s.%s"), index + 1, cn[c], ch[k]);
            if (!MxsNumber(cmd, v[k])) return false;
        }
        *cols[c] = rtV(v[0], v[1], v[2]) * (1.0f / 255.0f);
    }
    f.type = RT_FOG_FIRE;
    f.flameType = (int)x[0];
    f.stretch = x[1] > 0.01f ? x[1] : 0.01f;
    f.uniformity = x[2];                 // Regularity
    f.size = x[3] > 0.01f ? x[3] : 0.01f;
    f.levels = x[4];
    f.density = x[5];
    f.phase = x[6];
    f.drift = x[7];
    f.explosion = x[8] != 0.0f;
    f.smokeOn = x[9] != 0.0f;
    int ng = ReadGizmos(index, t, f, skipped);
    return ng > 0 && f.numGizmos > 0;
}

void ExportFog(const ExportInput& in, RtSceneData& out)
{
    s_lightNodes.clear();
    s_vlPending.clear();
    s_iesSky = s_haveSun = false;
    s_mrSky = s_mrEnv = s_mrSunFound = false;
    s_mrEnvMap = NULL;
    s_mrSuns.clear();
    Interface* ip = GetCOREInterface();
    for (int i = 0; i < ip->NumAtmospheric(); i++)
    {
        Atmospheric* a = ip->GetAtmospheric(i);
        if (!a || !a->Active(in.t)) continue;
        TSTR cls;
        a->GetClassName(cls);
        bool isVolume = _tcscmp(cls.data(), _T("Volume Fog")) == 0;
        bool isVLight = _tcscmp(cls.data(), _T("Volume Light")) == 0;
        bool isFire = _tcscmp(cls.data(), _T("Fire Effect")) == 0;
        if (a->ClassID() != Class_ID(FOG_CLASS_ID, 0) && !isVolume && !isVLight && !isFire)
        {
            GrLog(_T("Atmosphere %s: not supported - skipped"), a->GetName().data());
            continue;
        }
        if (out.fogs.size() >= RT_MAX_FOGS)
        {
            GrLog(_T("Fog %s: more than %d atmosphere effects - skipped"), a->GetName().data(), RT_MAX_FOGS);
            continue;
        }
        if (isFire)
        {
            RtFog f;
            memset(&f, 0, sizeof(f));
            f.colorTex = f.opacTex = -1;
            int skipped = 0;
            if (!ReadFire(i, in.t, f, skipped))
            {
                GrLog(_T("Fire Effect %s: no usable gizmo or settings could not be read - skipped"), a->GetName().data());
                continue;
            }
            out.fogs.push_back(f);
            GrLog(_T("Fire Effect %s: %s, density %.1f, regularity %.2f, flame size %.1f%s (Max's look, own flame pattern)"),
                  a->GetName().data(), f.flameType ? _T("fireball") : _T("tendril"), f.density, f.uniformity, f.size,
                  f.explosion ? _T(", explosion") : _T(""));
            if (skipped)
                GrLog(_T("  %d gizmo(s) not used (at most %d spheres, boxes or cylinders)"), skipped, RT_MAX_FOG_GIZMOS);
            continue;
        }
        if (isVLight)
        {
            RtFog f;
            memset(&f, 0, sizeof(f));
            f.colorTex = f.opacTex = -1;
            VlPending p;
            if (!ReadVolumeLight(i, f, p.nodes))
            {
                GrLog(_T("Volume Light %s: settings could not be read - skipped"), a->GetName().data());
                continue;
            }
            p.fog = (int)out.fogs.size();
            s_vlPending.push_back(p);
            out.fogs.push_back(f);
            GrLog(_T("Volume Light %s: density %.2f, max light %.0f%%, min light %.0f%%%s%s"), a->GetName().data(),
                  f.density, f.maxLight * 100.0f, f.minLight * 100.0f, f.expo ? _T(", exponential") : _T(""),
                  f.noiseOn ? _T(", noise") : _T(""));
            continue;
        }
        if (isVolume)
        {
            RtFog f;
            memset(&f, 0, sizeof(f));
            f.colorTex = f.opacTex = -1;
            int skipped = 0;
            if (!ReadVolumeFog(i, in.t, f, skipped))
            {
                GrLog(_T("Volume Fog %s: settings or gizmos could not be read - skipped"), a->GetName().data());
                continue;
            }
            out.fogs.push_back(f);
            GrLog(_T("Volume Fog %s: density %.2f, step %.1f x %d%s, noise %s size %.1f, uniformity %.2f, %s"),
                  a->GetName().data(), f.density * 1000.0f, f.step, f.maxSteps, f.expo ? _T(" exponential") : _T(""),
                  f.noiseType == 0 ? _T("regular") : (f.noiseType == 1 ? _T("fractal") : _T("turbulence")),
                  f.size, f.uniformity, f.numGizmos ? _T("inside its gizmos") : _T("fills the scene"));
            if (skipped)
                GrLog(_T("  %d gizmo(s) not used (at most %d spheres, boxes or cylinders)"), skipped, RT_MAX_FOG_GIZMOS);
            continue;
        }
        if (out.fogs.size() >= RT_MAX_FOGS)
        {
            GrLog(_T("Fog %s: more than %d atmosphere effects - skipped"), a->GetName().data(), RT_MAX_FOGS);
            continue;
        }
        StdFog* sf = static_cast<StdFog*>(a);
        RtFog f;
        memset(&f, 0, sizeof(f));
        f.colorTex = f.opacTex = -1;
        f.color   = ToRt(sf->GetColor(in.t));
        f.fogBG   = sf->GetFogBackground() != 0;
        f.type    = sf->GetType() == 1 ? RT_FOG_LAYERED : RT_FOG_STANDARD;
        TCHAR cmd[64];
        _stprintf(cmd, _T("(getAtmospheric %d).exponential"), i + 1);
        FPValue v;
        if (ExecuteMAXScriptScript(cmd, TRUE, &v) && v.type == TYPE_INT) f.expo = v.i != 0;
        f.nearAmt = sf->GetNear(in.t);
        f.farAmt  = sf->GetFar(in.t);
        f.nearR   = in.view->nearRange;
        f.farR    = in.view->farRange;
        f.top     = sf->GetTop(in.t);
        f.bottom  = sf->GetBottom(in.t);
        if (f.top < f.bottom) { float x = f.top; f.top = f.bottom; f.bottom = x; }
        f.density = sf->GetDensity(in.t) / 100.0f;
        f.falloff = sf->GetFalloffType();
        if (f.type == RT_FOG_STANDARD)
            GrLog(_T("Fog %s: standard, %.0f%% at %.1f to %.0f%% at %.1f%s%s"), a->GetName().data(),
                  f.nearAmt * 100.0f, f.nearR, f.farAmt * 100.0f, f.farR,
                  f.expo ? _T(", exponential") : _T(""), f.fogBG ? _T("") : _T(", background not fogged"));
        else
            GrLog(_T("Fog %s: layered, %.1f to %.1f, density %.0f, falloff %s%s"), a->GetName().data(),
                  f.bottom, f.top, f.density * 100.0f,
                  f.falloff == 0 ? _T("top") : (f.falloff == 1 ? _T("bottom") : _T("none")),
                  f.fogBG ? _T("") : _T(", background not fogged"));
        // Environment Color / Opacity Maps (baked; both share one mapping).
        int scr = 0;
        if (sf->GetUseMap() && sf->GetColorMap())
        {
            f.colorTex = BakeFogMap(in, out, sf->GetColorMap(), scr);
            f.mapScreen = scr;
            GrLog(_T("  colour map %s%s"), sf->GetColorMap()->GetName().data(),
                  f.colorTex < 0 ? _T(": could not be evaluated - plain colour used") : (scr ? _T(" (screen)") : _T("")));
        }
        if (sf->GetUseOpac() && sf->GetOpacMap())
        {
            f.opacTex = BakeFogMap(in, out, sf->GetOpacMap(), scr);
            if (f.colorTex < 0) f.mapScreen = scr;
            else if (scr != f.mapScreen) GrLog(_T("  the opacity map uses the colour map's mapping"));
            GrLog(_T("  opacity map %s%s"), sf->GetOpacMap()->GetName().data(),
                  f.opacTex < 0 ? _T(": could not be evaluated - not used") : (scr ? _T(" (screen)") : _T("")));
        }
        f.mapW = (float)in.width; f.mapH = (float)in.height;
        if (f.type == RT_FOG_LAYERED && sf->GetUseNoise())
        {
            f.hnoise = 1;
            f.hnSize = sf->GetNoiseScale(in.t);
            f.hnAngle = sf->GetNoiseAngle(in.t);        // radians
            f.hnPhase = sf->GetNoisePhase(in.t);
            GrLog(_T("  horizon noise: size %.1f, angle %.1f degrees, phase %.1f (Max's shape, own noise pattern)"),
                  f.hnSize, f.hnAngle * 180.0f / 3.14159265f, f.hnPhase);
        }
        out.fogs.push_back(f);
    }
}
