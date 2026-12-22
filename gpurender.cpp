/**********************************************************************
    gpurender.cpp - GPU Render for 3ds Max 2009 x64

    The renderer plugin: the Render Setup rollup and its saved settings,
    loading the CUDA back end (gpurender_cuda.dll), and the render flow:
      export the scene (export.cpp) -> region / exposure / depth of field
      -> texture memory
      -> trace on the GPUs (or the CPU fallback, cpurender.cpp)
      -> denoise (denoise.cpp) -> write the Max frame buffer.
    Every render writes a diagnostic log to %TEMP%\gpurender_log.txt.
    Also registers the GPU PBR Material (pbrmtl.cpp).
 **********************************************************************/

#include "max.h"
#include "bmmlib.h"   // defines BMMExport, then includes bitmap.h
#include "render.h"
#include "resource.h"
#include "export.h"
#include "cpurender.h"
#include "grc_api.h"
#include "grscene.h"
#include "pbrmtl.h"
#include "denoise.h"
#include "renderelements.h"
#include "pbbitmap.h"
#include "gbuf.h"
#include "toneop.h"
#include "iFnPub.h"
#include "stdmat.h"
#include "interactiverender.h"
#include <stdarg.h>
#include <process.h>
#include <stdio.h>
#include <vector>
#include <string>
#include <algorithm>

#define GPURENDER_CLASS_ID Class_ID(0x5a3c71e2, 0x1f9b4d06)

HINSTANCE hInstance = NULL;

static TCHAR* GetString(int id)
{
    static TCHAR buf[256];
    if (hInstance && LoadString(hInstance, id, buf, sizeof(buf) / sizeof(buf[0])))
        return buf;
    return _T("");
}

// Shared with the other source files.
TCHAR* GrGetString(int id) { return GetString(id); }

//---------------------------------------------------------------------
// CUDA back ends, loaded at runtime from the DLLs next to this plugin, one
// per CUDA toolkit (grc_api.h). Every GPU goes to the newest back end with
// native code for it (else the newest that can run it at all), so a mix of
// old and new cards uses several back ends at once. With none, the CPU.
//---------------------------------------------------------------------
struct GrBackend
{
    const char*   file;
    const TCHAR*  label;
    int           ccMin, ccMax;          // native code (compute capability x 10)
    HMODULE       module;
    GrcDeviceInfoFn fnDeviceInfo;
    GrcRenderFn   fnRender;
    GrcDenoiseFn  fnDenoise;
    int           devices;
    TSTR          status;                // why it isn't used, if it isn't
};

struct GrGpu                             // one physical GPU
{
    GrcDeviceInfo info;
    int backend, local;                  // its back end, and its number there
};

class GpuBridge
{
public:
    GpuBridge() : tried(false) {}

    // GPU denoising (first back end with a GPU); false if unavailable or it failed.
    bool Denoise(float* rgba, const DenoiseGuide& g, float strength, TSTR& error)
    {
        if (!Available()) return false;
        GrBackend& be = backends[gpus[0].backend];
        if (!be.fnDenoise) return false;
        char err[256] = { 0 };
        int r = be.fnDenoise(rgba, &g.normal[0], &g.depth[0], &g.albedo[0], g.w, g.h, strength, err, sizeof(err));
        error = err;
        return r == GRC_OK;
    }

    // Memory of the smallest selected GPU, in bytes (0 if none).
    size_t MinMemory(unsigned mask)
    {
        Load();
        size_t m = 0;
        for (int d = 0; d < (int)gpus.size(); d++)
            if (Selected(mask, d) && (m == 0 || gpus[d].info.memBytes < m)) m = gpus[d].info.memBytes;
        return m;
    }

    bool Available() { Load(); return !gpus.empty(); }
    int DeviceCount() { Load(); return (int)gpus.size(); }
    static bool Selected(unsigned mask, int d) { return mask == 0u || (d < 32 && ((mask >> d) & 1u)); }
    const TCHAR* BackendLabel(int b) { Load(); return backends[b].label; }

    // The back ends a selection uses, and each one's own device mask.
    int Split(unsigned mask, std::vector<int>& be, std::vector<unsigned>& local)
    {
        Load();
        be.clear(); local.clear();
        for (int d = 0; d < (int)gpus.size(); d++)
        {
            if (!Selected(mask, d)) continue;
            size_t k = 0;
            while (k < be.size() && be[k] != gpus[d].backend) k++;
            if (k == be.size()) { be.push_back(gpus[d].backend); local.push_back(0u); }
            local[k] |= 1u << gpus[d].local;
        }
        return (int)be.size();
    }

    int RenderOn(int b, unsigned localMask, const RtScene& scene, int width, int height, int aa, float noise,
                 const GrcOptions& opt, float* rgba, GrcProgressFn progress, void* user, TSTR& error, GrcRenderStats& stats)
    {
        GrcOptions o = opt;
        o.deviceMask = localMask;
        char err[512] = { 0 };
        int r = backends[b].fnRender(&scene, width, height, aa, noise, &o, rgba, progress, user, err, sizeof(err), &stats);
        if (r == GRC_OK && stats.optixFailed > 0)
        {
            GrLog(_T("OptiX: couldn't start (%hs); the hit search used CUDA"), err);
            err[0] = 0;
        }
        else if (r == GRC_OK && stats.optix > 0)
            GrLog(_T("OptiX: hit search on the RT cores (%d GPU%s)"), stats.optix, stats.optix == 1 ? _T("") : _T("s"));
        if (stats.gpuReset > 0)
            GrLog(_T("GPU: %d GPU%s left unusable by an earlier failed render, reset before this one"),
                  stats.gpuReset, stats.gpuReset == 1 ? _T("") : _T("s"));
        error = err;
        return r;
    }


    // "GPU: 2 x Quadro 6000", "GPU 1: Quadro 6000", "GPUs 0, 2: ..."
    TSTR Describe(unsigned mask)
    {
        Load();
        TSTR s;
        if (gpus.empty()) return status;
        int n = 0, first = -1;
        bool same = true;
        for (int d = 0; d < (int)gpus.size(); d++)
            if (Selected(mask, d))
            {
                if (first < 0) first = d;
                else if (strcmp(gpus[d].info.name, gpus[first].info.name) != 0) same = false;
                n++;
            }
        if (n == 0) { s = _T("GPU: none of the selected GPUs is installed"); return s; }
        if (n == (int)gpus.size() && same)
        {
            if (n == 1) s.printf(_T("GPU: %hs"), gpus[first].info.name);
            else s.printf(_T("GPU: %d x %hs"), n, gpus[first].info.name);
            return s;
        }
        TSTR nums, names;
        for (int d = 0; d < (int)gpus.size(); d++)
            if (Selected(mask, d))
            {
                TSTR a, c;
                a.printf(_T("%s%d"), nums.Length() ? _T(", ") : _T(""), d);
                c.printf(_T("%s%hs"), names.Length() ? _T(", ") : _T(""), gpus[d].info.name);
                nums += a; names += c;
            }
        s.printf(_T("%s %s: %s"), n == 1 ? _T("GPU") : _T("GPUs"), nums.data(), names.data());
        return s;
    }

    // "0: Quadro 6000 (CUDA 8)" for the panel's GPU menu.
    TSTR MenuName(int d)
    {
        Load();
        TSTR s;
        if (d >= 0 && d < (int)gpus.size())
            s.printf(_T("%d: %hs (%s)"), d, gpus[d].info.name, backends[gpus[d].backend].label);
        return s;
    }

    // A line per GPU (number, name, compute capability, memory, back end,
    // used or not), then a line per back end that isn't used and why.
    TSTR List(unsigned mask)
    {
        Load();
        TSTR s;
        for (int d = 0; d < (int)gpus.size(); d++)
        {
            const GrcDeviceInfo& i = gpus[d].info;
            TSTR one;
            one.printf(_T("%d: %hs, compute %d.%d, %d MB, %s, %s\n"), d, i.name, i.ccMajor, i.ccMinor,
                       (int)(i.memBytes >> 20), backends[gpus[d].backend].label, Selected(mask, d) ? _T("used") : _T("not used"));
            s += one;
        }
        for (size_t b = 0; b < backends.size(); b++)
        {
            bool used = false;
            for (size_t d = 0; d < gpus.size(); d++) used = used || gpus[d].backend == (int)b;
            if (used) continue;
            TSTR one;
            one.printf(_T("%s: %s\n"), backends[b].label, backends[b].status.data());
            s += one;
        }
        if (gpus.empty()) s += status;
        return s;
    }

    // Benchmark: renders a scene file's scene on GPU d alone. Returns the
    // report line (name, back end, seconds, mean brightness, checksum).
    TSTR Bench(int d, const GrsFile& f)
    {
        Load();
        TSTR line;
        if (d < 0 || d >= (int)gpus.size()) return line;
        const GrcDeviceInfo& i = gpus[d].info;
        GrcOptions o;
        memset(&o, 0, sizeof(o));
        o.bucketMode = f.set.bucketMode; o.bucketRows = f.set.bucketRows;
        o.wavefront = f.set.wavefront; o.timeLimit = f.set.timeLimit;
        std::vector<float> rgba((size_t)f.set.width * f.set.height * 4, 0.0f);
        GrcRenderStats st;
        memset(&st, 0, sizeof(st));
        TSTR err;
        LARGE_INTEGER q0, q1, fq;
        QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&q0);
        int r = RenderOn(gpus[d].backend, 1u << gpus[d].local, f.scene, f.set.width, f.set.height, f.set.aa,
                         f.set.noise, o, &rgba[0], NULL, NULL, err, st);
        QueryPerformanceCounter(&q1);
        double secs = (double)(q1.QuadPart - q0.QuadPart) / (double)fq.QuadPart;
        if (r != GRC_OK)
        {
            line.printf(_T("GPU %d: %hs (%s): failed: %s\n"), d, i.name, backends[gpus[d].backend].label, err.data());
            return line;
        }
        double mean = 0.0;
        unsigned sum = grsChecksum(&rgba[0], f.set.width, f.set.height, mean);
        line.printf(_T("GPU %d: %hs, compute %d.%d (%s): %.2f s, mean %.4f, checksum %08x\n"), d, i.name,
                    i.ccMajor, i.ccMinor, backends[gpus[d].backend].label, secs, mean, sum);
        return line;
    }

private:
    bool tried;
    std::vector<GrBackend> backends;
    std::vector<GrGpu> gpus;             // in PCI order (the same in every back end)
    TSTR status;

    static bool Native(const GrBackend& b, const GrcDeviceInfo& i)
    {
        int cc = i.ccMajor * 10 + i.ccMinor;
        return cc >= b.ccMin && cc <= b.ccMax;
    }

    void LoadOne(const char* file, const TCHAR* label, int ccMin, int ccMax)
    {
        GrBackend b;
        b.file = file; b.label = label; b.ccMin = ccMin; b.ccMax = ccMax;
        b.module = NULL; b.fnDeviceInfo = NULL; b.fnRender = NULL; b.fnDenoise = NULL; b.devices = 0;

        TCHAR path[MAX_PATH];
        DWORD n = GetModuleFileName(hInstance, path, MAX_PATH);
        while (n > 0 && path[n - 1] != _T('\\')) n--;
        path[n] = 0;
        TSTR name;
        name.printf(_T("%hs"), file);
        _tcsncat(path, name.data(), MAX_PATH - n - 1);
        if (GetFileAttributes(path) == INVALID_FILE_ATTRIBUTES) return;     // not installed: not listed

        b.module = LoadLibraryEx(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!b.module)
        {
            b.status.printf(_T("%hs failed to load (error %u)"), file, (unsigned)GetLastError());
            backends.push_back(b);
            return;
        }
        GrcApiVersionFn fnVersion = (GrcApiVersionFn)GetProcAddress(b.module, "grcApiVersion");
        GrcDeviceCountFn fnCount = (GrcDeviceCountFn)GetProcAddress(b.module, "grcDeviceCount");
        GrcLayoutFn fnLayout = (GrcLayoutFn)GetProcAddress(b.module, "grcLayout");
        b.fnDeviceInfo = (GrcDeviceInfoFn)GetProcAddress(b.module, "grcDeviceInfo");
        b.fnRender = (GrcRenderFn)GetProcAddress(b.module, "grcRender");
        b.fnDenoise = (GrcDenoiseFn)GetProcAddress(b.module, "grcDenoise");
        if (!fnVersion || !fnCount || !b.fnDeviceInfo || !b.fnRender || !fnLayout || fnVersion() != GRC_API_VERSION)
        {
            b.status.printf(_T("%hs is the wrong version"), file);
            b.fnRender = NULL;
            backends.push_back(b);
            return;
        }
        unsigned mine[GRC_LAYOUT_COUNT], theirs[GRC_LAYOUT_COUNT];
        grcLayoutSizes(mine);
        memset(theirs, 0, sizeof(theirs));
        if (fnLayout(theirs, GRC_LAYOUT_COUNT) != GRC_LAYOUT_COUNT || memcmp(mine, theirs, sizeof(mine)) != 0)
        {
            int k = 0;
            while (k < GRC_LAYOUT_COUNT && mine[k] == theirs[k]) k++;
            b.status.printf(_T("%hs lays out the scene differently (struct %d: %u bytes, plugin %u) - not used"),
                            file, k, k < GRC_LAYOUT_COUNT ? theirs[k] : 0u, k < GRC_LAYOUT_COUNT ? mine[k] : 0u);
            b.fnRender = NULL;
            backends.push_back(b);
            return;
        }
        b.devices = fnCount();
        if (b.devices <= 0) b.status = _T("no GPU it can use (or the driver is too old for it)");
        int bi = (int)backends.size();
        backends.push_back(b);
        for (int d = 0; d < b.devices; d++)
        {
            GrcDeviceInfo info;
            memset(&info, 0, sizeof(info));
            if (!b.fnDeviceInfo(d, &info)) continue;
            size_t k = 0;
            while (k < gpus.size() && !(gpus[k].info.pciDomain == info.pciDomain && gpus[k].info.pciBus == info.pciBus
                                         && gpus[k].info.pciDevice == info.pciDevice))
                k++;
            if (k == gpus.size())
            {
                GrGpu g;
                g.info = info; g.backend = bi; g.local = d;
                gpus.push_back(g);
            }
            // Back ends load oldest first: a newer one takes the card when it
            // has native code for it, or when the older one hasn't either.
            else if (Native(backends[bi], info) || !Native(backends[gpus[k].backend], gpus[k].info))
            {
                gpus[k].backend = bi;
                gpus[k].local = d;
            }
        }
    }

    void Load()
    {
        if (tried) return;
        tried = true;
        LoadOne(GRC_DLL_CUDA8, _T("CUDA 8"), 20, 52);
        if (backends.empty() || strcmp(backends[0].file, GRC_DLL_CUDA8) != 0)
            LoadOne(GRC_DLL_LEGACY, _T("CUDA 8"), 20, 52);
        LoadOne(GRC_DLL_CUDA11, _T("CUDA 11"), 35, 86);
        LoadOne(GRC_DLL_CUDA12, _T("CUDA 12"), 50, 120);
        LoadOne(GRC_DLL_OPTIX, _T("OptiX"), 75, 120);    // last: takes Turing and newer
        // PCI order: the same numbers whichever back ends are installed.
        for (size_t i = 1; i < gpus.size(); i++)
            for (size_t j = i; j > 0; j--)
            {
                const GrcDeviceInfo& x = gpus[j - 1].info;
                const GrcDeviceInfo& y = gpus[j].info;
                bool after = x.pciDomain != y.pciDomain ? x.pciDomain > y.pciDomain
                           : x.pciBus != y.pciBus ? x.pciBus > y.pciBus : x.pciDevice > y.pciDevice;
                if (!after) break;
                GrGpu t = gpus[j - 1]; gpus[j - 1] = gpus[j]; gpus[j] = t;
            }
        if (gpus.empty())
        {
            if (backends.empty()) status = _T("CPU (no gpurender_cuda*.dll found)");
            else
            {
                status = _T("CPU (");
                for (size_t b = 0; b < backends.size(); b++)
                {
                    TSTR one;
                    one.printf(_T("%s%s: %s"), b ? _T("; ") : _T(""), backends[b].label, backends[b].status.data());
                    status += one;
                }
                status += _T(")");
            }
        }
    }
};

static GpuBridge gGpu;

// The plugin's folder (with the trailing backslash).
// The real Windows version (GetVersionEx says 6.2 on Windows 10/11 to
// programs without a manifest for them). Numbers only; the service-pack
// text stays as GetVersionEx gave it.
static void GrRealVersion(OSVERSIONINFOEX& os)
{
    typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOEXW*);
    RtlGetVersionFn fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOEXW w;
    memset(&w, 0, sizeof(w));
    w.dwOSVersionInfoSize = sizeof(w);
    if (fn && fn(&w) == 0)
    {
        os.dwMajorVersion = w.dwMajorVersion; os.dwMinorVersion = w.dwMinorVersion; os.dwBuildNumber = w.dwBuildNumber;
    }
}

static TSTR GrPluginDir()
{
    TCHAR path[MAX_PATH];
    DWORD n = GetModuleFileName(hInstance, path, MAX_PATH);
    while (n > 0 && path[n - 1] != _T('\\')) n--;
    path[n] = 0;
    return TSTR(path);
}

// A path as a char string (the scene file functions are char-only).
static std::string GrNarrow(const TCHAR* t)
{
#ifdef _UNICODE
    char buf[MAX_PATH * 2];
    WideCharToMultiByte(CP_ACP, 0, t, -1, buf, sizeof(buf), NULL, NULL);
    return std::string(buf);
#else
    return std::string(t);
#endif
}

// GPURender.saveScene "<file>": the next render also writes its exported
// scene and settings there (a .grs file for grtest.exe), then forgets it.
static TSTR gSaveScenePath;

// Which GPUs render: bit i = CUDA device i, 0 = all. Saved per machine (not
// with the scene, which may move to a PC with other cards) in
// plugcfg\gpurender.ini, [GPUs] use = all | 0,2,...
static unsigned gDevMask = 0u;
static bool gDevMaskRead = false;

static TSTR GrIniPath()
{
    TSTR p = GetCOREInterface()->GetDir(APP_PLUGCFG_DIR);
    p += _T("\\gpurender.ini");
    return p;
}

// "all" -> 0; "0,2" -> bits 0 and 2; ",cpu" adds the CPU (cpu = true). False if a
// part is not a number 0..31, "all" or "cpu", or no GPU is named.
static bool GrParseDevices(const TCHAR* text, unsigned& mask, bool& cpu)
{
    TSTR t(text ? text : _T(""));
    unsigned m = 0u;
    bool all = t.Length() == 0, c = false;
    const TCHAR* p = t.data();
    while (*p)
    {
        while (*p == _T(' ') || *p == _T(',')) p++;
        if (!*p) break;
        if (_tcsnicmp(p, _T("all"), 3) == 0) { all = true; p += 3; continue; }
        if (_tcsnicmp(p, _T("cpu"), 3) == 0) { c = true; p += 3; continue; }
        if (*p < _T('0') || *p > _T('9')) return false;
        int v = 0;
        while (*p >= _T('0') && *p <= _T('9')) v = v * 10 + (*p++ - _T('0'));
        if (v > 31) return false;
        m |= 1u << v;
    }
    if (!all && m == 0u) return false;
    mask = all ? 0u : m;
    cpu = c;
    return true;
}

static bool gDevCpu = false;      // the CPU joins the GPUs (work queue)

static unsigned GrDevMask()
{
    if (!gDevMaskRead)
    {
        gDevMaskRead = true;
        TCHAR buf[128] = { 0 };
        GetPrivateProfileString(_T("GPUs"), _T("use"), _T("all"), buf, 128, GrIniPath().data());
        unsigned m = 0u;
        bool c = false;
        if (GrParseDevices(buf, m, c)) { gDevMask = m; gDevCpu = c; }
    }
    return gDevMask;
}

static TSTR GrDevText(unsigned m, bool cpu)
{
    TSTR v;
    if (m == 0u) v = _T("all");
    else for (int d = 0; d < 32; d++) if ((m >> d) & 1u)
    {
        TSTR one; one.printf(_T("%s%d"), v.Length() ? _T(",") : _T(""), d); v += one;
    }
    if (cpu) v += _T(",cpu");
    return v;
}

static void GrSetDevMask(unsigned m, bool cpu)
{
    gDevMask = m; gDevCpu = cpu; gDevMaskRead = true;
    TSTR v = GrDevText(m, cpu);
    WritePrivateProfileString(_T("GPUs"), _T("use"), v.data(), GrIniPath().data());
}

// The last render's results, shared by all renderer instances: Max may
// render with a copy of the renderer (e.g. MAXScript render()), and the
// rollup should still show what happened.
struct LastRender
{
    bool        valid;
    ExportStats stats;
    DWORD       exportMs, traceMs;
    TSTR        device, error, memInfo;
    LastRender() : valid(false), exportMs(0), traceMs(0) {}
};
static LastRender gLast;

//---------------------------------------------------------------------
// Renderer
//---------------------------------------------------------------------
class GPURenderParamDlg;

//---------------------------------------------------------------------
// Render elements
//---------------------------------------------------------------------
// Max's standard render elements that GPU Render fills in.
enum ElemKind
{
    EK_DIFFUSE, EK_SPECULAR, EK_REFLECT, EK_REFRACT, EK_EMIT, EK_BACKGROUND, EK_LIGHTING,
    EK_Z, EK_ALPHA, EK_OBJECTID, EK_MATERIALID, EK_AO
};

static int ElementKind(Animatable* e)
{
    if (!e) return -1;
    // Ambient occlusion: mental ray's "mr A&D Raw: Ambient Occlusion"
    // element (Max 2009 has no standard AO element).
    TSTR cls;
    e->GetClassName(cls);
    if (_tcsstr(cls.data(), _T("Ambient Occlusion"))) return EK_AO;
    Class_ID c = e->ClassID();
    if (c.PartB() != 0) return -1;
    switch (c.PartA())
    {
    case 0x04: return EK_DIFFUSE;
    case 0x02: return EK_SPECULAR;
    case 0x06: return EK_REFLECT;
    case 0x07: return EK_REFRACT;
    case 0x05: return EK_EMIT;          // Self-Illumination
    case 0x0f: return EK_BACKGROUND;
    case 0x11: return EK_LIGHTING;
    case 0x0c: return EK_Z;
    case 0x0d: return EK_ALPHA;
    case 0x15: return EK_OBJECTID;
    case 0x14: return EK_MATERIALID;
    }
    return -1;
}

// Path-traced element (RT_AOV_*) for a kind, or -1.
static int ElementAov(int kind)
{
    switch (kind)
    {
    case EK_DIFFUSE:    return RT_AOV_DIFFUSE;
    case EK_SPECULAR:   return RT_AOV_SPECULAR;
    case EK_REFLECT:    return RT_AOV_REFLECT;
    case EK_REFRACT:    return RT_AOV_REFRACT;
    case EK_EMIT:       return RT_AOV_EMIT;
    case EK_BACKGROUND: return RT_AOV_BACKGROUND;
    case EK_LIGHTING:   return RT_AOV_LIGHTING;
    case EK_AO:         return RT_AOV_AO;
    }
    return -1;
}

struct ElemOut
{
    IRenderElement* el;
    int kind;
    Bitmap* bm;
    TSTR name;
};

// Max asks the renderer which element types it fills in.
struct GrElementCompat : public IRenderElementCompatible
{
    BOOL IsCompatible(IRenderElement* e) { return ElementKind(e) >= 0; }
};
static GrElementCompat gElementCompat;

class GPURenderer;
class GrIRender;
void* GrIRenderInterface(GPURenderer* r, GrIRender*& ir);   // ActiveShade (below)
void GrIRenderDelete(GrIRender* ir);

class GPURenderer : public Renderer
{
public:
    GrIRender* irender;           // ActiveShade, made on first request
    // ActiveShade: keep the exported scene (keepExport) so the full pass
    // after a quick one can trace it again without exporting (reuseExport).
    RtSceneData kept;
    bool keptValid, keepExport, reuseExport;
    void* GetInterface(ULONG id)
    {
        if (id == IRenderElementCompatible::IID) return static_cast<IRenderElementCompatible*>(&gElementCompat);
        if (id == I_RENDER_ID) return GrIRenderInterface(this, irender);
        return Renderer::GetInterface(id);
    }
    BaseInterface* GetInterface(Interface_ID id) { return Renderer::GetInterface(id); }

    INode*      sceneNode;
    INode*      viewNode;
    ViewParams  viewParams;
    TemporalHistory history;      // animation: the previous frame, for temporal denoising
    // Animation (several frames between Open and Close): from the second
    // frame the scene cache is on (unchanged objects and their BVHs are
    // reused), and each frame gets a line in %TEMP%\gpurender_frames.txt.
    int         framesSinceOpen;
    bool        animCache;
    bool        renderBegun;      // RenderBegin sent to the scene (Open), RenderEnd due (Close)
    DWORD       animStartMs, animSlowMs;
    int         animSlowFrame;
    RendParams  RP;
    std::vector<DefaultLight> defLights;

    // Results of the last render, shown in the rollup.
    ExportStats lastStats;
    DWORD       lastExportMs, lastTraceMs;
    int         lastThreads;
    TSTR        lastError;
    TSTR        lastDevice;

    // Parameters (saved with the scene).
    BOOL        forceCPU;
    int         aaGrid;       // antialiasing: aaGrid x aaGrid samples per pixel
    int         maxDepth;     // max reflection/refraction bounces
    BOOL        giEnabled;    // global illumination (path traced)
    int         giBounces;    // diffuse bounces
    int         giPaths;      // paths per antialiasing sample
    int         lightSamples; // samples per area light
    int         lightPicks;   // many lights: lights shadow-tested per shading point (0 = all)
    BOOL        wavefront;    // GPU: wavefront mode (MAXScript option, not saved)
    BOOL        workQueue;    // GPU through the plugin's work queue even alone (MAXScript option, not saved; for testing)
    BOOL        caustics;     // photon-mapped caustics from the lights through glass and mirrors
    int         causticPhotons; // photons sent per frame
    float       causticRadius;  // gather radius (0 = 2% of the size of the glass / mirror objects)
    float       skyMult;      // sky / environment light multiplier
    float       noiseThresh;  // adaptive sampling: stop when this clean (0 = off)
    float       timeLimit;    // seconds of tracing, then stop (0 = none; GPU)
    int         texLimit;     // largest texture side in pixels (0 = no limit)
    BOOL        texCompress;  // block-compress textures (else only when they wouldn't fit)
    BOOL        clayRender;   // every material plain grey (checking lighting and modelling)
    float       aoDistance;   // ambient occlusion element ray length (0 = 5% of the scene)
    // Image (post effects on the finished image, all off by default; denoise.h)
    float       bloom, bloomSize, glare, glareAngle, chromatic, distortion, grain;
    int         glareSpikes;
    BOOL        filmic;
    // Realism (all off by default): GI bounces with Russian roulette up to
    // giMaxBounces; aerial perspective distance; scattering medium.
    int         giMaxBounces;
    float       aerialDist, mediumDensity, mediumAlbedo, mediumG, mediumMaxDist;
    BOOL        lowNoise;         // low-discrepancy samples
    BOOL        clampBounce;      // firefly clamp on bounce light only
    float       cloudCover, cloudBase, cloudTop, cloudSize, cloudDensity;   // metres; density 1 = normal
    int         cloudSeed;
    int         bladeCount;   // depth of field: aperture blades (0 = round)
    float       exposureEV;   // exposure in stops (+ = brighter)
    BOOL        denoise;      // filter the finished image
    float       denoiseAmt;   // 0..1
    BOOL        bucketsAlways;// render in row bands even when the frame fits
    BOOL        dofEnabled;   // depth of field from the camera target, at fStop
    float       fStop;
    BOOL        motionBlur;   // moving objects and camera blurred over the shutter
    float       shutter;      // shutter open, in frames (centred on the frame)
    bool        checkOnly;    // Check scene: export and report, don't trace
    TSTR        checkReport;
    TSTR        lastMemInfo;  // memory / bucket summary of the last render

    GPURenderParamDlg* activeDlg;

    GPURenderer() : irender(NULL), keptValid(false), keepExport(false), reuseExport(false), framesSinceOpen(0), animCache(false), renderBegun(false), animStartMs(0), animSlowMs(0), animSlowFrame(0), sceneNode(NULL), viewNode(NULL), lastExportMs(0), lastTraceMs(0),
                    lastThreads(0), activeDlg(NULL) { ResetParams(); }
    ~GPURenderer() { if (irender) GrIRenderDelete(irender); }

    IOResult Save(ISave* isave);
    IOResult Load(ILoad* iload);

    int Open(INode* scene, INode* vnode, ViewParams* viewPar, RendParams& rp,
             HWND hwnd, DefaultLight* defaultLights = NULL, int numDefLights = 0,
             RendProgressCallback* prog = NULL);
    int Render(TimeValue t, Bitmap* tobm, FrameRendParams& frp, HWND hwnd,
               RendProgressCallback* prog = NULL, ViewParams* vp = NULL);
    void Close(HWND hwnd, RendProgressCallback* prog = NULL);

    RendParamDlg* CreateParamDialog(IRendParams* ir, BOOL prog = FALSE);
    void ResetParams()
    {
        forceCPU = FALSE; aaGrid = 2; maxDepth = 6;
        giEnabled = FALSE; giBounces = 2; giPaths = 4; lightSamples = 4; lightPicks = 8; wavefront = FALSE; workQueue = FALSE; caustics = FALSE; causticPhotons = 1000000; causticRadius = 0.0f; skyMult = 1.0f;
        noiseThresh = 0.02f; timeLimit = 0.0f;
        texLimit = 0; texCompress = FALSE; bucketsAlways = FALSE; exposureEV = 0.0f;
        clayRender = FALSE; aoDistance = 0.0f; bladeCount = 0;
        denoise = TRUE; denoiseAmt = 1.0f;
        dofEnabled = FALSE; fStop = 2.8f; checkOnly = false;
        motionBlur = FALSE; shutter = 0.5f;
        bloom = 0.0f; bloomSize = 1.0f; glare = 0.0f; glareSpikes = 6; glareAngle = 0.0f;
        chromatic = 0.0f; distortion = 0.0f; grain = 0.0f; filmic = FALSE;
        giMaxBounces = 0; aerialDist = 0.0f; mediumDensity = 0.0f; mediumAlbedo = 0.9f;
        mediumG = 0.6f; mediumMaxDist = 0.0f;
        lowNoise = FALSE; clampBounce = FALSE;
        cloudCover = 0.0f; cloudBase = 1200.0f; cloudTop = 3000.0f; cloudSize = 1500.0f; cloudDensity = 1.0f; cloudSeed = 1;
    }

    // Draft / Preview / Final buttons.
    void ApplyPreset(int which)
    {
        static const int   aa[3]     = { 1, 2, 4 };
        static const int   depth[3]  = { 4, 6, 8 };
        static const int   bounce[3] = { 1, 2, 3 };
        static const int   paths[3]  = { 2, 4, 8 };
        static const int   ls[3]     = { 2, 4, 8 };
        static const float noise[3]  = { 0.05f, 0.02f, 0.01f };
        aaGrid = aa[which]; maxDepth = depth[which]; giEnabled = TRUE; giBounces = bounce[which];
        giPaths = paths[which]; lightSamples = ls[which]; noiseThresh = noise[which];
        denoise = TRUE; denoiseAmt = 1.0f;
    }

    RefTargetHandle Clone(RemapDir& remap)
    {
        GPURenderer* r = new GPURenderer();
        r->forceCPU = forceCPU;
        r->aaGrid = aaGrid;
        r->maxDepth = maxDepth;
        r->giEnabled = giEnabled;
        r->giBounces = giBounces;
        r->giPaths = giPaths;
        r->lightSamples = lightSamples;
        r->lightPicks = lightPicks;
        r->wavefront = wavefront;
        r->workQueue = workQueue;
        r->caustics = caustics; r->causticPhotons = causticPhotons; r->causticRadius = causticRadius;
        r->skyMult = skyMult;
        r->bloom = bloom; r->bloomSize = bloomSize; r->glare = glare; r->glareSpikes = glareSpikes;
        r->glareAngle = glareAngle; r->chromatic = chromatic; r->distortion = distortion;
        r->grain = grain; r->filmic = filmic;
        r->giMaxBounces = giMaxBounces; r->aerialDist = aerialDist; r->mediumDensity = mediumDensity;
        r->mediumAlbedo = mediumAlbedo; r->mediumG = mediumG; r->mediumMaxDist = mediumMaxDist;
        r->lowNoise = lowNoise; r->clampBounce = clampBounce; r->cloudCover = cloudCover; r->cloudBase = cloudBase;
        r->cloudTop = cloudTop; r->cloudSize = cloudSize; r->cloudDensity = cloudDensity; r->cloudSeed = cloudSeed;
        r->noiseThresh = noiseThresh;
        r->timeLimit = timeLimit;
        r->texLimit = texLimit;
        r->texCompress = texCompress;
        r->clayRender = clayRender;
        r->aoDistance = aoDistance;
        r->bladeCount = bladeCount;
        r->bucketsAlways = bucketsAlways;
        r->exposureEV = exposureEV;
        r->denoise = denoise;
        r->denoiseAmt = denoiseAmt;
        r->dofEnabled = dofEnabled;
        r->fStop = fStop;
        r->motionBlur = motionBlur;
        r->shutter = shutter;
        BaseClone(this, r, remap);
        return r;
    }
    Class_ID ClassID() { return GPURENDER_CLASS_ID; }
    void GetClassName(TSTR& s) { s = GetString(IDS_CLASS_NAME); }
    void DeleteThis() { delete this; }

    RefResult NotifyRefChanged(Interval, RefTargetHandle, PartID&, RefMessage)
    {
        return REF_SUCCEED;
    }
};

//---------------------------------------------------------------------
// Render Setup rollup
//---------------------------------------------------------------------
class GPURenderParamDlg : public RendParamDlg
{
public:
    GPURenderer* rend;
    IRendParams* ir;
    HWND         hPanel;
    HWND         hRealism;      // second rollup: the realism options

    GPURenderParamDlg(GPURenderer* r, IRendParams* i, BOOL prog);
    ~GPURenderParamDlg();
    void AcceptParams() {}
    void DeleteThis() { delete this; }
    void UpdateInfo();
    void LoadControls(BOOL prog);
    void LoadRealism(BOOL prog);
    void RealismChanged(int id, ISpinnerControl* spin);     // spin NULL: a check box
    void CheckScene();

    void SetupSpinner(int spinID, int editID, int lo, int hi, int value, BOOL readOnly)
    {
        ISpinnerControl* spin = GetISpinner(GetDlgItem(hPanel, spinID));
        if (!spin) return;
        spin->LinkToEdit(GetDlgItem(hPanel, editID), EDITTYPE_INT);
        spin->SetLimits(lo, hi, FALSE);
        spin->SetValue(value, FALSE);
        if (readOnly) spin->Disable();
        ReleaseISpinner(spin);
    }

    void SetupFloatSpinner(int spinID, int editID, float lo, float hi, float value, BOOL readOnly,
                           float scale = 0.05f)
    {
        ISpinnerControl* spin = GetISpinner(GetDlgItem(hPanel, spinID));
        if (!spin) return;
        spin->LinkToEdit(GetDlgItem(hPanel, editID), EDITTYPE_FLOAT);
        spin->SetLimits(lo, hi, FALSE);
        spin->SetScale(scale);
        spin->SetValue(value, FALSE);
        if (readOnly) spin->Disable();
        ReleaseISpinner(spin);
    }
};

static INT_PTR CALLBACK PanelDlgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GPURenderParamDlg* dlg = reinterpret_cast<GPURenderParamDlg*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtr(hWnd, GWLP_USERDATA, lParam);
        return TRUE;
    case WM_COMMAND:
        if (dlg && LOWORD(wParam) == IDC_GPUS && HIWORD(wParam) == BN_CLICKED)
        {
            // Which GPUs render (per machine, as GPURender.setDevices): a
            // menu with a tick per GPU, and the CPU joining them.
            int n = gGpu.DeviceCount();
            if (n > 31) n = 31;
            unsigned full = n > 0 ? ((1u << n) - 1u) : 0u;
            unsigned m = GrDevMask();
            if (m == 0u) m = full;
            HMENU menu = CreatePopupMenu();
            for (int d = 0; d < n; d++)
                AppendMenu(menu, MF_STRING | (((m >> d) & 1u) ? MF_CHECKED : 0), 1 + d, gGpu.MenuName(d).data());
            if (n == 0) AppendMenu(menu, MF_STRING | MF_GRAYED, 100, _T("No GPU found - rendering on the CPU"));
            AppendMenu(menu, MF_SEPARATOR, 0, NULL);
            AppendMenu(menu, MF_STRING | (gDevCpu ? MF_CHECKED : 0) | (n == 0 ? MF_GRAYED : 0), 50,
                       _T("CPU joins the GPUs (work queue)"));
            AppendMenu(menu, MF_STRING | (n == 0 ? MF_GRAYED : 0), 51, _T("All GPUs"));
            RECT rc;
            GetWindowRect(GetDlgItem(hWnd, IDC_GPUS), &rc);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, rc.right, rc.bottom, 0, hWnd, NULL);
            DestroyMenu(menu);
            bool cpu = gDevCpu;
            if (cmd >= 1 && cmd <= n)
            {
                unsigned nm = m ^ (1u << (cmd - 1));
                if (nm != 0u) m = nm;              // keep at least one GPU
            }
            else if (cmd == 50) cpu = !cpu;
            else if (cmd == 51) m = full;
            if (cmd > 0 && n > 0)
            {
                GrSetDevMask(m == full ? 0u : m, cpu);
                dlg->UpdateInfo();
            }
        }
        if (dlg && LOWORD(wParam) == IDC_FORCE_CPU && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->forceCPU = IsDlgButtonChecked(hWnd, IDC_FORCE_CPU) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_GI && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->giEnabled = IsDlgButtonChecked(hWnd, IDC_GI) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_DENOISE && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->denoise = IsDlgButtonChecked(hWnd, IDC_DENOISE) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_BUCKETS && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->bucketsAlways = IsDlgButtonChecked(hWnd, IDC_BUCKETS) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_DOF && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->dofEnabled = IsDlgButtonChecked(hWnd, IDC_DOF) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_CLAY && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->clayRender = IsDlgButtonChecked(hWnd, IDC_CLAY) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_TEXCOMP && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->texCompress = IsDlgButtonChecked(hWnd, IDC_TEXCOMP) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_MBLUR && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->motionBlur = IsDlgButtonChecked(hWnd, IDC_MBLUR) == BST_CHECKED;
        if (dlg && HIWORD(wParam) == BN_CLICKED
            && (LOWORD(wParam) == IDC_PRESET_DRAFT || LOWORD(wParam) == IDC_PRESET_PREVIEW
                || LOWORD(wParam) == IDC_PRESET_FINAL))
        {
            dlg->rend->ApplyPreset(LOWORD(wParam) == IDC_PRESET_DRAFT ? 0 : (LOWORD(wParam) == IDC_PRESET_PREVIEW ? 1 : 2));
            dlg->LoadControls(FALSE);
        }
        if (dlg && LOWORD(wParam) == IDC_CHECK_SCENE && HIWORD(wParam) == BN_CLICKED)
            dlg->CheckScene();
        return TRUE;
    case CC_SPINNER_CHANGE:
        if (dlg)
        {
            ISpinnerControl* spin = reinterpret_cast<ISpinnerControl*>(lParam);
            switch (LOWORD(wParam))
            {
            case IDC_AA_SPIN:    dlg->rend->aaGrid = spin->GetIVal(); break;
            case IDC_DEPTH_SPIN: dlg->rend->maxDepth = spin->GetIVal(); break;
            case IDC_GIB_SPIN:   dlg->rend->giBounces = spin->GetIVal(); break;
            case IDC_GIP_SPIN:   dlg->rend->giPaths = spin->GetIVal(); break;
            case IDC_LS_SPIN:    dlg->rend->lightSamples = spin->GetIVal(); break;
            case IDC_SKY_SPIN:   dlg->rend->skyMult = spin->GetFVal(); break;
            case IDC_NOISE_SPIN: dlg->rend->noiseThresh = spin->GetFVal(); break;
            case IDC_TLIMIT_SPIN: dlg->rend->timeLimit = spin->GetFVal(); break;
            case IDC_TEX_SPIN:   dlg->rend->texLimit = spin->GetIVal(); break;
            case IDC_EXPO_SPIN:  dlg->rend->exposureEV = spin->GetFVal(); break;
            case IDC_DN_SPIN:    dlg->rend->denoiseAmt = spin->GetFVal(); break;
            case IDC_FSTOP_SPIN: dlg->rend->fStop = spin->GetFVal(); break;
            case IDC_SHUTTER_SPIN: dlg->rend->shutter = spin->GetFVal(); break;
            case IDC_AODIST_SPIN: dlg->rend->aoDistance = spin->GetFVal(); break;
            case IDC_BLADES_SPIN: dlg->rend->bladeCount = spin->GetIVal(); break;
            }
        }
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (dlg)
            dlg->ir->RollupMouseMessage(hWnd, msg, wParam, lParam);
        return TRUE;
    default:
        return FALSE;
    }
}

static INT_PTR CALLBACK RealismDlgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GPURenderParamDlg* dlg = reinterpret_cast<GPURenderParamDlg*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtr(hWnd, GWLP_USERDATA, lParam);
        return TRUE;
    case WM_COMMAND:
        if (dlg && HIWORD(wParam) == BN_CLICKED) dlg->RealismChanged(LOWORD(wParam), NULL);
        return TRUE;
    case CC_SPINNER_CHANGE:
        if (dlg) dlg->RealismChanged(LOWORD(wParam), reinterpret_cast<ISpinnerControl*>(lParam));
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (dlg) dlg->ir->RollupMouseMessage(hWnd, msg, wParam, lParam);
        return TRUE;
    default:
        return FALSE;
    }
}

GPURenderParamDlg::GPURenderParamDlg(GPURenderer* r, IRendParams* i, BOOL prog)
    : rend(r), ir(i), hPanel(NULL), hRealism(NULL)
{
    hPanel = ir->AddRollupPage(hInstance, MAKEINTRESOURCE(IDD_GPURENDER_PANEL),
                               PanelDlgProc, GetString(IDS_PANEL_TITLE),
                               reinterpret_cast<LPARAM>(this));
    hRealism = ir->AddRollupPage(hInstance, MAKEINTRESOURCE(IDD_REALISM_PANEL), RealismDlgProc,
                                 _T("GPU Render: Realism"), reinterpret_cast<LPARAM>(this), APPENDROLL_CLOSED);
    rend->activeDlg = this;
    LoadControls(prog);
    UpdateInfo();
}

// Shows the renderer's settings in the panel (also after a preset).
void GPURenderParamDlg::LoadControls(BOOL prog)
{
    LoadRealism(prog);
    if (hPanel)
    {
        CheckDlgButton(hPanel, IDC_FORCE_CPU, rend->forceCPU ? BST_CHECKED : BST_UNCHECKED);
        SetupSpinner(IDC_AA_SPIN, IDC_AA_EDIT, 1, 8, rend->aaGrid, prog);
        SetupSpinner(IDC_DEPTH_SPIN, IDC_DEPTH_EDIT, 0, 16, rend->maxDepth, prog);
        CheckDlgButton(hPanel, IDC_GI, rend->giEnabled ? BST_CHECKED : BST_UNCHECKED);
        SetupSpinner(IDC_GIB_SPIN, IDC_GIB_EDIT, 1, 8, rend->giBounces, prog);
        SetupSpinner(IDC_GIP_SPIN, IDC_GIP_EDIT, 1, 256, rend->giPaths, prog);
        SetupSpinner(IDC_LS_SPIN, IDC_LS_EDIT, 1, 64, rend->lightSamples, prog);
        SetupFloatSpinner(IDC_SKY_SPIN, IDC_SKY_EDIT, 0.0f, 100.0f, rend->skyMult, prog);
        SetupFloatSpinner(IDC_NOISE_SPIN, IDC_NOISE_EDIT, 0.0f, 1.0f, rend->noiseThresh, prog, 0.001f);
        SetupFloatSpinner(IDC_TLIMIT_SPIN, IDC_TLIMIT_EDIT, 0.0f, 100000.0f, rend->timeLimit, prog, 1.0f);
        SetupSpinner(IDC_TEX_SPIN, IDC_TEX_EDIT, 0, 16384, rend->texLimit, prog);
        CheckDlgButton(hPanel, IDC_TEXCOMP, rend->texCompress ? BST_CHECKED : BST_UNCHECKED);
        if (prog) EnableWindow(GetDlgItem(hPanel, IDC_TEXCOMP), FALSE);
        SetupFloatSpinner(IDC_EXPO_SPIN, IDC_EXPO_EDIT, -20.0f, 20.0f, rend->exposureEV, prog, 0.1f);
        CheckDlgButton(hPanel, IDC_DENOISE, rend->denoise ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_DN_SPIN, IDC_DN_EDIT, 0.0f, 1.0f, rend->denoiseAmt, prog, 0.01f);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_DENOISE), FALSE);
        CheckDlgButton(hPanel, IDC_BUCKETS, rend->bucketsAlways ? BST_CHECKED : BST_UNCHECKED);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_BUCKETS), FALSE);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_GI), FALSE);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_FORCE_CPU), FALSE);
        CheckDlgButton(hPanel, IDC_DOF, rend->dofEnabled ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_FSTOP_SPIN, IDC_FSTOP_EDIT, 0.5f, 64.0f, rend->fStop, prog, 0.1f);
        CheckDlgButton(hPanel, IDC_MBLUR, rend->motionBlur ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_SHUTTER_SPIN, IDC_SHUTTER_EDIT, 0.01f, 2.0f, rend->shutter, prog, 0.05f);
        CheckDlgButton(hPanel, IDC_CLAY, rend->clayRender ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_AODIST_SPIN, IDC_AODIST_EDIT, 0.0f, 1000000.0f, rend->aoDistance, prog, 1.0f);
        SetupSpinner(IDC_BLADES_SPIN, IDC_BLADES_EDIT, 0, 16, rend->bladeCount, prog);
        if (prog) EnableWindow(GetDlgItem(hPanel, IDC_CLAY), FALSE);
        if (prog)
        {
            EnableWindow(GetDlgItem(hPanel, IDC_DOF), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_MBLUR), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_PRESET_DRAFT), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_PRESET_PREVIEW), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_PRESET_FINAL), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_CHECK_SCENE), FALSE);
        }
    }
}

// Check scene: runs the export through the normal render path (with the
// active viewport and the render size) but stops before tracing, then
// shows what would be skipped and how much GPU memory the scene needs.
void GPURenderParamDlg::CheckScene()
{
    Interface* ip = GetCOREInterface();
    if (ip->GetProductionRenderer() != rend)
    {
        MessageBox(hPanel, _T("Set GPU Render as the production renderer first."), _T("GPU Render"), MB_OK);
        return;
    }
    int w = ip->GetRendWidth(), h = ip->GetRendHeight();
    if (w <= 0 || h <= 0) { w = 640; h = 480; }
    BitmapInfo bi;
    bi.SetWidth(w);
    bi.SetHeight(h);
    bi.SetType(BMM_TRUE_32);
    bi.SetFlags(MAP_HAS_ALPHA);
    Bitmap* bm = TheManager->Create(&bi);
    if (!bm) return;
    ViewExp* vpt = ip->GetActiveViewport();
    INode* cam = vpt ? vpt->GetViewCamera() : NULL;
    rend->checkOnly = true;
    rend->checkReport = _T("");
    if (ip->OpenCurRenderer(cam, vpt, RENDTYPE_NORMAL, w, h))
    {
        ip->CurRendererRenderFrame(ip->GetTime(), bm);
        ip->CloseCurRenderer();
    }
    rend->checkOnly = false;
    if (vpt) ip->ReleaseViewport(vpt);
    bm->DeleteThis();
    MessageBox(hPanel, rend->checkReport.Length() > 0 ? rend->checkReport.data() : _T("The scene check did not run."),
               _T("GPU Render: scene check"), MB_OK | MB_ICONINFORMATION);
}

GPURenderParamDlg::~GPURenderParamDlg()
{
    if (rend && rend->activeDlg == this)
        rend->activeDlg = NULL;
    if (hPanel)
        ir->DeleteRollupPage(hPanel);
    if (hRealism)
        ir->DeleteRollupPage(hRealism);
}

void GPURenderParamDlg::UpdateInfo()
{
    if (!hPanel)
        return;
    SetDlgItemText(hPanel, IDC_DEVICE, gGpu.Describe(GrDevMask()).data());

    const ExportStats& st = gLast.stats;
    TSTR s;
    if (!gLast.valid)
        s = _T("Nothing rendered yet.");
    else
        s.printf(_T("%d objects, %d tris, %d mtls, %d maps%s, %d lights%s%s\nexport %.2fs, trace %.2fs on %s"),
                 st.objects, st.faces, st.materials, st.textures,
                 st.envMap ? _T(" (+env)") : _T(""), st.lights,
                 st.defaultLights ? _T(" (default)") : _T(""),
                 st.failedMaps ? _T(", SOME MAPS SKIPPED") : _T(""),
                 gLast.exportMs / 1000.0f, gLast.traceMs / 1000.0f, gLast.device.data());
    if (gLast.valid && st.instances > 0)
    {
        TSTR inst;
        inst.printf(_T(" (%d instances of %d meshes)"), st.instances, st.meshes);
        s += inst;
    }
    if (gLast.memInfo.Length() > 0)
    {
        s += _T("\n");
        s += gLast.memInfo;
    }
    if (gLast.error.Length() > 0)
    {
        s += _T("\n");
        s += gLast.error;
    }
    SetDlgItemText(hPanel, IDC_INFO, s.data());
}

RendParamDlg* GPURenderer::CreateParamDialog(IRendParams* ir, BOOL prog)
{
    return new GPURenderParamDlg(this, ir, prog);
}

//---------------------------------------------------------------------
// Open / Render / Close
//---------------------------------------------------------------------
// Max's renderers call RenderBegin on everything in the scene before
// rendering and RenderEnd afterwards: objects and modifiers switch to their
// render state then (TurboSmooth / MeshSmooth render iterations, Hair and
// Fur's geometry, particle render counts, ...). Not done for ActiveShade.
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

static void GrRenderState(INode* scene, TimeValue t, bool begin, ULONG flags = 0)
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
        if (m.model == RT_MODEL_PBR && (m.roughness > 0.05f || rtSlotOn(m.roughMap)))
            return true;
    }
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
    const ULONG ours = BMM_CHAN_Z | BMM_CHAN_MTL_ID | BMM_CHAN_NODE_ID | BMM_CHAN_COVERAGE;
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
    GrLog(_T("G-buffer for render effects:%s%s%s%s filled in %.2fs"), nb ? _T(" Object ID") : _T(""),
          mb ? _T(" Material ID") : _T(""), zb ? _T(" Z") : _T(""), cb ? _T(" coverage") : _T(""),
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
                    const float* v = &aov[(p * RT_AOV_COUNT + a) * 3];
                    c.r = v[0]; c.g = v[1]; c.b = v[2];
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
        view = *vp;
    else if (!ViewFromCameraNode(viewNode, t, fullW, view))
        view = viewParams;

    GrLogOpen();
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
    in.shutter      = motionBlur ? (shutter < 0.01f ? 0.01f : (shutter > 2.0f ? 2.0f : shutter)) : 0.0f;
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
        data.motionBlur = lastStats.moving > 0 ? 1 : 0;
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
                data.motionBlur = 1;
                GrLog(_T("Motion blur: the camera moves %.1f units during the shutter"), rtLength(c0.trans - c1.trans));
            }
        }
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
    // Realism options (see the option table).
    data.sampler = lowNoise ? 1 : 0;
    if (lowNoise) GrLog(_T("Low-noise sampling on"));
    data.cloudCover = 0.0f;
    if (cloudCover > 0.0f && cloudTop > cloudBase + 1.0f)
    {
        data.cloudCover = cloudCover > 1.0f ? 1.0f : cloudCover;
        data.cloudBase = cloudBase; data.cloudTop = cloudTop;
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
        GrLog(_T("Clouds: %.0f%% cover, %.0f to %.0f m (1 unit = %.4g m), sun %s"), data.cloudCover * 100.0f, cloudBase, cloudTop,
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
    bool multiPath = giEnabled || glossy || data.motionBlur || data.aoDist > 0.0f;
    data.pathsPerSample = multiPath ? (giPaths < 1 ? 1 : giPaths) : 1;
    data.lightSamples = lightSamples < 1 ? 1 : lightSamples;
    data.lightPicks = lightPicks < 0 ? 0 : lightPicks;
    if (data.lightPicks > 0 && (int)data.lights.size() > 2 * data.lightPicks)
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
        if (clampBounce && multiPath)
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
    std::vector<float> aov(needAov ? (size_t)width * height * RT_AOV_COUNT * 3 : 0, 0.0f);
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
    // Max's exposure control (Rendering > Environment > Exposure Control).
    ToneOperator* tone = RP.pToneOp;
    if (tone && tone->TestAFlag(A_TONEOP_DISABLED)) tone = NULL;
    if (tone)
    {
        Interval iv = FOREVER;
        tone->Update(t, iv);
        mon.tone = tone;
        mon.toneBG = tone->GetProcessBackground();
        mon.mrp = mrPhoto;
        mon.cam = data.cam;
        TSTR cls;
        tone->GetClassName(cls);
        GrLog(_T("Exposure control: %s (physical scale %.0f%s)"), cls.data(), tone->GetPhysicalUnit(t),
              mon.toneBG ? _T(", background too") : _T(""));
    }

    bool aborted = false;
    bool done = false;
    double pathsTaken = 0.0;
    const unsigned devMask = GrDevMask();
    std::vector<int> beUsed;
    std::vector<unsigned> beMask;
    const int nBe = (!forceCPU && gGpu.Available()) ? gGpu.Split(devMask, beUsed, beMask) : 0;
    // The queue: GPUs on several back ends, the CPU joining, or asked for.
    const bool useQueue = nBe > 0 && (nBe > 1 || gDevCpu || workQueue);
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
    else if (nBe == 1)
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
        int r = gGpu.RenderOn(beUsed[0], beMask[0], scene, width, height, aa, noiseThresh, opt, &rgba[0], GpuProgress, &mon, err, gs);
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
                const int dn[] = { RT_AOV_DIFFUSE, RT_AOV_SPECULAR, RT_AOV_REFLECT, RT_AOV_REFRACT, RT_AOV_LIGHTING, RT_AOV_AO };
                for (int k = 0; k < 6; k++)
                {
                    bool wanted = false;
                    for (size_t e = 0; e < elems.size(); e++) wanted = wanted || ElementAov(elems[e].kind) == dn[k];
                    if (!wanted) continue;
                    const size_t np = (size_t)width * height;
                    for (size_t p = 0; p < np; p++)
                    {
                        const float* a = &aov[(p * RT_AOV_COUNT + dn[k]) * 3];
                        tmp[p * 4 + 0] = a[0]; tmp[p * 4 + 1] = a[1]; tmp[p * 4 + 2] = a[2]; tmp[p * 4 + 3] = 1.0f;
                    }
                    TSTR e2;
                    if (!(onGpu && gGpu.Denoise(&tmp[0], guide, denoiseAmt, e2)))
                        DenoiseImage(&tmp[0], guide, denoiseAmt);
                    for (size_t p = 0; p < np; p++)
                    {
                        float* a = &aov[(p * RT_AOV_COUNT + dn[k]) * 3];
                        a[0] = tmp[p * 4 + 0]; a[1] = tmp[p * 4 + 1]; a[2] = tmp[p * 4 + 2];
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

    // Image effects (bloom, glare, lens, grain, filmic curve) on the finished
    // linear image, before Max's exposure control (filmic only without one).
    if (whole && (bloom > 0.0f || glare > 0.0f || chromatic != 0.0f || distortion != 0.0f || grain > 0.0f || (filmic && !tone)))
    {
        DWORD tp = GetTickCount();
        PostFxSettings pfx;
        pfx.bloom = bloom; pfx.bloomSize = bloomSize; pfx.glare = glare; pfx.glareSpikes = glareSpikes;
        pfx.glareAngle = glareAngle; pfx.chromatic = chromatic; pfx.distortion = distortion;
        pfx.grain = grain; pfx.filmic = (filmic && !tone) ? 1 : 0; pfx.seed = (unsigned int)t * 2654435761U + 17u;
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
    if (tone && whole)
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

    if (!elems.empty() && whole)
        WriteElements(elems, scene, data, aov, rgba, width, height, aa, outX, outY, t);
    if (whole)
        WriteGBuffer(tobm, scene, data, width, height, aa, outX, outY, t);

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

//---------------------------------------------------------------------
// Save / load
//---------------------------------------------------------------------
#define CHUNK_FORCE_CPU 0x0100
#define CHUNK_AA_GRID   0x0110
#define CHUNK_MAX_DEPTH 0x0120
#define CHUNK_GI        0x0130
#define CHUNK_GI_BOUNCE 0x0140
#define CHUNK_GI_PATHS  0x0150
#define CHUNK_LIGHT_SMP 0x0160
#define CHUNK_SKY_MULT  0x0170
#define CHUNK_NOISE     0x0180
#define CHUNK_TEX_LIMIT 0x0190
#define CHUNK_BUCKETS   0x01A0
#define CHUNK_EXPOSURE  0x01B0
#define CHUNK_DENOISE   0x01C0
#define CHUNK_DN_AMT    0x01D0
#define CHUNK_DOF       0x01E0
#define CHUNK_FSTOP     0x01F0
#define CHUNK_MBLUR     0x0200
#define CHUNK_SHUTTER   0x0210
#define CHUNK_TEXCOMP   0x0220
#define CHUNK_CLAY      0x0230
#define CHUNK_AODIST    0x0240
#define CHUNK_BLADES    0x0250
#define CHUNK_TLIMIT    0x0260
#define CHUNK_LPICKS    0x0270
#define CHUNK_CAUSTICS  0x0280
#define CHUNK_CPHOTONS  0x0290
#define CHUNK_CRADIUS   0x02A0
#define CHUNK_POSTFX    0x02B0      // image effects: 8 floats + 2 ints
#define CHUNK_REALISM   0x02C0      // roulette, aerial, medium: 6 floats + 2 ints
#define CHUNK_REALISM2  0x02D0      // sampling, clamp, clouds: 6 floats + 4 ints

static void SaveInt(ISave* isave, USHORT id, int v)
{
    ULONG nb;
    isave->BeginChunk(id);
    isave->Write(&v, sizeof(v), &nb);
    isave->EndChunk();
}

IOResult GPURenderer::Save(ISave* isave)
{
    SaveInt(isave, CHUNK_FORCE_CPU, forceCPU);
    SaveInt(isave, CHUNK_AA_GRID, aaGrid);
    SaveInt(isave, CHUNK_MAX_DEPTH, maxDepth);
    SaveInt(isave, CHUNK_GI, giEnabled);
    SaveInt(isave, CHUNK_GI_BOUNCE, giBounces);
    SaveInt(isave, CHUNK_GI_PATHS, giPaths);
    SaveInt(isave, CHUNK_LIGHT_SMP, lightSamples);
    SaveInt(isave, CHUNK_LPICKS, lightPicks);
    SaveInt(isave, CHUNK_CAUSTICS, caustics);
    SaveInt(isave, CHUNK_CPHOTONS, causticPhotons);
    {
        ULONG nb;
        float pf[8] = { bloom, bloomSize, glare, glareAngle, chromatic, distortion, grain, 0.0f };
        int pi[2] = { glareSpikes, filmic };
        isave->BeginChunk(CHUNK_POSTFX);
        isave->Write(pf, sizeof(pf), &nb);
        isave->Write(pi, sizeof(pi), &nb);
        isave->EndChunk();
    }
    {
        ULONG nb;
        float rf[6] = { aerialDist, mediumDensity, mediumAlbedo, mediumG, mediumMaxDist, 0.0f };
        int ri[2] = { giMaxBounces, 0 };
        isave->BeginChunk(CHUNK_REALISM);
        isave->Write(rf, sizeof(rf), &nb);
        isave->Write(ri, sizeof(ri), &nb);
        isave->EndChunk();
        float cf[6] = { cloudCover, cloudBase, cloudTop, cloudSize, cloudDensity, 0.0f };
        int ci[4] = { lowNoise, clampBounce, cloudSeed, 0 };
        isave->BeginChunk(CHUNK_REALISM2);
        isave->Write(cf, sizeof(cf), &nb);
        isave->Write(ci, sizeof(ci), &nb);
        isave->EndChunk();
    }
    {
        ULONG nb;
        isave->BeginChunk(CHUNK_CRADIUS);
        isave->Write(&causticRadius, sizeof(causticRadius), &nb);
        isave->EndChunk();
    }
    SaveInt(isave, CHUNK_TEX_LIMIT, texLimit);
    SaveInt(isave, CHUNK_BUCKETS, bucketsAlways);
    SaveInt(isave, CHUNK_DENOISE, denoise);
    SaveInt(isave, CHUNK_DOF, dofEnabled);
    SaveInt(isave, CHUNK_MBLUR, motionBlur);
    SaveInt(isave, CHUNK_TEXCOMP, texCompress);
    SaveInt(isave, CHUNK_CLAY, clayRender);
    SaveInt(isave, CHUNK_BLADES, bladeCount);
    {
        ULONG nb;
        isave->BeginChunk(CHUNK_SKY_MULT);
        isave->Write(&skyMult, sizeof(skyMult), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_NOISE);
        isave->Write(&noiseThresh, sizeof(noiseThresh), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_TLIMIT);
        isave->Write(&timeLimit, sizeof(timeLimit), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_EXPOSURE);
        isave->Write(&exposureEV, sizeof(exposureEV), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_DN_AMT);
        isave->Write(&denoiseAmt, sizeof(denoiseAmt), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_FSTOP);
        isave->Write(&fStop, sizeof(fStop), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_SHUTTER);
        isave->Write(&shutter, sizeof(shutter), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_AODIST);
        isave->Write(&aoDistance, sizeof(aoDistance), &nb);
        isave->EndChunk();
    }
    return IO_OK;
}

IOResult GPURenderer::Load(ILoad* iload)
{
    ULONG nb;
    IOResult res;
    while (IO_OK == (res = iload->OpenChunk()))
    {
        int v = 0;
        switch (iload->CurChunkID())
        {
        case CHUNK_FORCE_CPU: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) forceCPU = v; break;
        case CHUNK_AA_GRID:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) aaGrid = v; break;
        case CHUNK_MAX_DEPTH: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) maxDepth = v; break;
        case CHUNK_GI:        if (iload->Read(&v, sizeof(v), &nb) == IO_OK) giEnabled = v; break;
        case CHUNK_GI_BOUNCE: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) giBounces = v; break;
        case CHUNK_GI_PATHS:  if (iload->Read(&v, sizeof(v), &nb) == IO_OK) giPaths = v; break;
        case CHUNK_LIGHT_SMP: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) lightSamples = v; break;
        case CHUNK_LPICKS:    if (iload->Read(&v, sizeof(v), &nb) == IO_OK) lightPicks = v; break;
        case CHUNK_CAUSTICS:  if (iload->Read(&v, sizeof(v), &nb) == IO_OK) caustics = v; break;
        case CHUNK_CPHOTONS:  if (iload->Read(&v, sizeof(v), &nb) == IO_OK) causticPhotons = v; break;
        case CHUNK_CRADIUS:   iload->Read(&causticRadius, sizeof(causticRadius), &nb); break;
        case CHUNK_POSTFX:
        {
            float pf[8];
            int pi[2];
            if (iload->Read(pf, sizeof(pf), &nb) == IO_OK && iload->Read(pi, sizeof(pi), &nb) == IO_OK)
            {
                bloom = pf[0]; bloomSize = pf[1]; glare = pf[2]; glareAngle = pf[3];
                chromatic = pf[4]; distortion = pf[5]; grain = pf[6];
                glareSpikes = pi[0]; filmic = pi[1];
            }
            break;
        }
        case CHUNK_REALISM2:
        {
            float cf[6];
            int ci[4];
            if (iload->Read(cf, sizeof(cf), &nb) == IO_OK && iload->Read(ci, sizeof(ci), &nb) == IO_OK)
            {
                cloudCover = cf[0]; cloudBase = cf[1]; cloudTop = cf[2]; cloudSize = cf[3]; cloudDensity = cf[4];
                lowNoise = ci[0]; clampBounce = ci[1]; cloudSeed = ci[2];
            }
            break;
        }
        case CHUNK_REALISM:
        {
            float rf[6];
            int ri[2];
            if (iload->Read(rf, sizeof(rf), &nb) == IO_OK && iload->Read(ri, sizeof(ri), &nb) == IO_OK)
            {
                aerialDist = rf[0]; mediumDensity = rf[1]; mediumAlbedo = rf[2]; mediumG = rf[3];
                mediumMaxDist = rf[4]; giMaxBounces = ri[0];
            }
            break;
        }
        case CHUNK_SKY_MULT:  iload->Read(&skyMult, sizeof(skyMult), &nb); break;
        case CHUNK_NOISE:     iload->Read(&noiseThresh, sizeof(noiseThresh), &nb); break;
        case CHUNK_TLIMIT:    iload->Read(&timeLimit, sizeof(timeLimit), &nb); break;
        case CHUNK_TEX_LIMIT: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) texLimit = v; break;
        case CHUNK_BUCKETS:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) bucketsAlways = v; break;
        case CHUNK_EXPOSURE:  iload->Read(&exposureEV, sizeof(exposureEV), &nb); break;
        case CHUNK_DENOISE:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) denoise = v; break;
        case CHUNK_DN_AMT:    iload->Read(&denoiseAmt, sizeof(denoiseAmt), &nb); break;
        case CHUNK_DOF:       if (iload->Read(&v, sizeof(v), &nb) == IO_OK) dofEnabled = v; break;
        case CHUNK_FSTOP:     iload->Read(&fStop, sizeof(fStop), &nb); break;
        case CHUNK_MBLUR:     if (iload->Read(&v, sizeof(v), &nb) == IO_OK) motionBlur = v; break;
        case CHUNK_TEXCOMP:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) texCompress = v; break;
        case CHUNK_CLAY:      if (iload->Read(&v, sizeof(v), &nb) == IO_OK) clayRender = v; break;
        case CHUNK_AODIST:    iload->Read(&aoDistance, sizeof(aoDistance), &nb); break;
        case CHUNK_BLADES:    if (iload->Read(&v, sizeof(v), &nb) == IO_OK) bladeCount = v; break;
        case CHUNK_SHUTTER:   iload->Read(&shutter, sizeof(shutter), &nb); break;
        }
        iload->CloseChunk();
    }
    return IO_OK;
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
// ActiveShade (interactive rendering). Max asks the renderer for
// IInteractiveRender; while a session is open GPU Render watches the
// scene (references to every node: moves, object, modifier, material and
// light edits), the time and the viewport's view, and re-renders: first a
// quick pass (1 sample per pixel, 1 path, denoised), then, once nothing
// changes, a pass with the panel's settings. Renders run on Max's main
// thread from a 100 ms timer. Not watched: Environment / exposure /
// render settings - use ActiveShade's render button after changing those.
//---------------------------------------------------------------------
// ActiveShade activity log: %TEMP%\gpurender_activeshade.txt, one line per
// event (what asked for an update, each pass and how long it took).
static void GrIrNote(const TCHAR* fmt, ...)
{
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 40) return;
    _tcscat(path, _T("gpurender_activeshade.txt"));
    FILE* f = _tfopen(path, _T("a"));
    if (!f) return;
    _ftprintf(f, _T("%10u "), GetTickCount());
    va_list a;
    va_start(a, fmt);
    _vftprintf(f, fmt, a);
    va_end(a);
    _ftprintf(f, _T("\n"));
    fclose(f);
}

class GrSceneWatch : public ReferenceMaker
{
public:
    // Every node, then every material on them (a material edit does not
    // reach the node's dependents).
    std::vector<RefTargetHandle> nodes;
    bool* dirty;
    bool* restale;
    const bool* busy;
    GrSceneWatch(bool* d, bool* r, const bool* b) : dirty(d), restale(r), busy(b) {}
    ~GrSceneWatch() { DeleteAllRefs(); }
    int NumRefs() { return (int)nodes.size(); }
    RefTargetHandle GetReference(int i) { return i >= 0 && i < (int)nodes.size() ? nodes[i] : NULL; }
    void SetReference(int i, RefTargetHandle r) { if (i >= 0 && i < (int)nodes.size()) nodes[i] = r; }
    RefResult NotifyRefChanged(Interval, RefTargetHandle target, PartID& part, RefMessage msg)
    {
        if (*busy) return REF_SUCCEED;           // our own export touching the scene
        // Object cache: a node whose shape (or mapping) changed is exported again.
        if (msg == REFMSG_CHANGE && target && target->SuperClassID() == BASENODE_CLASS_ID
            && (part & (PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR | PART_DISP_APPROX)))
            gGeomDirty.insert(static_cast<INode*>(target));
        if (msg == REFMSG_TARGET_DELETED || msg == REFMSG_SUBANIM_STRUCTURE_CHANGED) gGeomDirtyAll = true;
        if (msg == REFMSG_CHANGE && (part & ~(PART_DISPLAY | PART_SELECT)) == 0) return REF_SUCCEED;
        if (msg == REFMSG_CHANGE || msg == REFMSG_TARGET_DELETED || msg == REFMSG_NODE_MATERIAL_CHANGED
            || msg == REFMSG_SUBANIM_STRUCTURE_CHANGED || msg == REFMSG_NODE_RENDERING_PROP_CHANGED)
        {
            if (!*dirty) GrIrNote(_T("change: message 0x%x, part 0x%x"), (unsigned)msg, (unsigned)part);
            *dirty = true;
        }
        if (msg == REFMSG_NODE_MATERIAL_CHANGED) *restale = true;   // watch the new material
        return REF_SUCCEED;
    }
    static void Collect(INode* n, std::vector<INode*>& all)
    {
        for (int i = 0; n && i < n->NumberOfChildren(); i++)
        {
            all.push_back(n->GetChildNode(i));
            Collect(n->GetChildNode(i), all);
        }
    }
    void Watch(INode* root)
    {
        DeleteAllRefs();
        std::vector<INode*> all;
        Collect(root, all);
        std::vector<RefTargetHandle> refs(all.begin(), all.end());
        for (size_t i = 0; i < all.size(); i++)
        {
            Mtl* m = all[i]->GetMtl();
            if (m && std::find(refs.begin() + all.size(), refs.end(), (RefTargetHandle)m) == refs.end()) refs.push_back(m);
        }
        nodes.assign(refs.size(), (RefTargetHandle)NULL);
        for (size_t i = 0; i < refs.size(); i++) ReplaceReference((int)i, refs[i]);
    }
};

class GrIRender : public IInteractiveRender, public RedrawViewsCallback
{
public:
    GPURenderer* rend;
    HWND owner;
    IIRenderMgr* mgr;
    Bitmap* bmp;
    INode* scene;
    bool useViewNode;
    INode* viewNode;
    ViewExp* vpt;
    Box2 region;
    std::vector<DefaultLight> defl;
    IRenderProgressCallback* prog;
    GrSceneWatch* watch;
    bool dirty, refine, busy, restale, session;
    UINT_PTR timer;
    DWORD doneAt;                 // when the last pass finished
    Matrix3 lastTM; float lastFov; BOOL lastPersp; TimeValue lastT;
    static GrIRender* sActive;    // the open session (the timer finds it)

    GrIRender(GPURenderer* r) : rend(r), owner(NULL), mgr(NULL), bmp(NULL), scene(NULL), useViewNode(false),
        viewNode(NULL), vpt(NULL), prog(NULL), watch(NULL), dirty(false), refine(false), busy(false),
        restale(false), session(false), timer(0), doneAt(0), lastTM(1), lastFov(0.0f), lastPersp(TRUE), lastT(0) {}
    ~GrIRender() { EndSession(); }

    void BeginSession()
    {
        if (session) return;
        session = true;
        sActive = this;
        watch = new GrSceneWatch(&dirty, &restale, &busy);
        GeomCacheClear();
        restale = true; dirty = true;
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_ADDED_NODE);
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_POST_DELETED_NODE);
        RegisterNotification(NodesChanged, this, NOTIFY_FILE_POST_OPEN);
        RegisterNotification(NodesChanged, this, NOTIFY_SYSTEM_POST_RESET);
        GetCOREInterface()->RegisterRedrawViewsCallback(this);
        timer = SetTimer(NULL, 0, 100, TimerProc);
    }
    void EndSession()
    {
        if (!session) return;
        session = false;
        if (timer) KillTimer(NULL, timer);
        timer = 0;
        GetCOREInterface()->UnRegisterRedrawViewsCallback(this);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_ADDED_NODE);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_POST_DELETED_NODE);
        UnRegisterNotification(NodesChanged, this, NOTIFY_FILE_POST_OPEN);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SYSTEM_POST_RESET);
        delete watch;
        watch = NULL;
        RtBvhCacheClear();
        GeomCacheClear();
        rend->kept = RtSceneData(); rend->keptValid = false;
        if (sActive == this) sActive = NULL;
    }
    static void NodesChanged(void* param, NotifyInfo*)
    {
        GrIRender* ir = static_cast<GrIRender*>(param);
        if (!ir->dirty) GrIrNote(_T("change: objects added or deleted"));
        ir->restale = true; ir->dirty = true;
        gGeomDirtyAll = true;
    }
    static void CALLBACK TimerProc(HWND, UINT, UINT_PTR, DWORD)
    {
        if (sActive) sActive->Tick();
    }
    // Viewport redraws: the view or the time may have changed.
    void proc(Interface* ip)
    {
        if (busy || !session) return;
        TimeValue t = ip->GetTime();
        // Time: objects whose shape is animated are read again (the cache
        // checks each object's validity); transforms are always read.
        if (t != lastT) { lastT = t; dirty = true; GrIrNote(_T("change: time")); }
        if (useViewNode || !vpt) return;
        Matrix3 tm; vpt->GetAffineTM(tm);
        BOOL persp = vpt->IsPerspView();
        float fov = vpt->GetFOV();
        if (!(tm == lastTM) || persp != lastPersp || fov != lastFov) { lastTM = tm; lastPersp = persp; lastFov = fov; dirty = true; GrIrNote(_T("change: view")); }
    }
    void Tick()
    {
        if (busy || !session || !bmp || !scene) return;
        if (restale && watch) { busy = true; watch->Watch(scene); busy = false; restale = false; }
        if (dirty) { dirty = false; DoRender(true); refine = true; }
        // The full pass waits half a second, so the quick pass is shown and
        // Max takes input first (another change means another quick pass).
        else if (refine && GetTickCount() - doneAt > 500) { refine = false; DoRender(false); }
    }
    void DoRender(bool quick)
    {
        busy = true;
        Interface* ip = GetCOREInterface();
        TimeValue t = ip->GetTime();
        lastT = t;
        RendParams rp;
        rp.rendType = RENDTYPE_NORMAL;
        rp.width = bmp->Width(); rp.height = bmp->Height();
        rp.frameDur = GetTicksPerFrame();
        rp.envMap = ip->GetUseEnvironmentMap() ? ip->GetEnvironmentMap() : NULL;
        ToneOperatorInterface* toi = static_cast<ToneOperatorInterface*>(GetCOREInterface(TONE_OPERATOR_INTERFACE));
        rp.pToneOp = toi ? toi->GetToneOperator() : NULL;
        FrameRendParams frp;
        Interval iv = FOREVER;
        Point3 amb = ip->GetAmbient(t, iv), bg = ip->GetBackGround(t, iv);
        frp.ambient = Color(amb.x, amb.y, amb.z);
        frp.background = Color(bg.x, bg.y, bg.z);
        frp.regxmin = 0; frp.regymin = 0; frp.regxmax = rp.width - 1; frp.regymax = rp.height - 1;
        frp.blowupCenter = Point2(0.5f, 0.5f); frp.blowupFactor = Point2(1.0f, 1.0f);
        INode* vnode = useViewNode ? viewNode : NULL;
        ViewParams vp;
        bool haveVp = false;
        if (!vnode && vpt)
        {
            vpt->GetAffineTM(vp.affineTM);
            vp.prevAffineTM = vp.affineTM;
            vp.hither = 0.0f; vp.yon = 1e30f; vp.distance = 1.0f;
            vp.nearRange = 0.0f; vp.farRange = 1e30f;
            vp.fov = vpt->GetFOV();
            if (vpt->IsPerspView()) { vp.projType = PROJ_PERSPECTIVE; vp.zoom = 1.0f; }
            else
            {
                // Parallel: the viewport's width in world units, from its
                // left and right edges (GetVPWorldWidth isn't that).
                GraphicsWindow* gw = vpt->getGW();
                int w = gw ? gw->getWinSizeX() : 400, h = gw ? gw->getWinSizeY() : 300;
                IPoint2 a(0, h / 2), b(w, h / 2);
                float ww = Length(vpt->MapScreenToView(b, -1.0f) - vpt->MapScreenToView(a, -1.0f));
                vp.projType = PROJ_PARALLEL;
                vp.zoom = (ww > 0.0f ? ww : 400.0f) / 400.0f;    // Max's VIEW_DEFAULT_WIDTH
            }
            lastTM = vp.affineTM; lastPersp = vpt->IsPerspView(); lastFov = vp.fov;
            haveVp = true;
        }
        // Quick pass: the panel's settings, cut down.
        int aa = rend->aaGrid, paths = rend->giPaths, ls = rend->lightSamples;
        float noise = rend->noiseThresh; BOOL dn = rend->denoise;
        if (quick) { rend->aaGrid = 1; rend->giPaths = 1; rend->lightSamples = 1; rend->noiseThresh = 0.0f; rend->denoise = TRUE; }
        rend->sceneNode = scene;
        rend->viewNode = vnode;
        rend->RP = rp;
        rend->defLights = defl;
        rend->history = TemporalHistory();
        if (haveVp) rend->viewParams = vp;
        rend->keepExport = true;
        rend->reuseExport = !quick;      // the full pass follows a quick pass of the same scene
        if (prog) prog->SetIRenderTitle(quick ? _T("GPU Render ActiveShade (quick)") : _T("GPU Render ActiveShade"));
        // No progress callback: ActiveShade's own one swallows the keys and
        // clicks made while rendering (they reach Max afterwards instead).
        DWORD t0 = GetTickCount();
        GrIrNote(_T("%s pass: start (%d x %d)"), quick ? _T("quick") : _T("full"), rp.width, rp.height);
        // Max's notifications around the pass, as Scanline's ActiveShade sends them
        // (Hair and Fur builds its hairs then); changes they cause are ignored (busy).
        BroadcastNotification(NOTIFY_PRE_RENDER, (void*)&rp);
        rend->Render(t, bmp, frp, owner, NULL, haveVp ? &vp : NULL);
        BroadcastNotification(NOTIFY_POST_RENDER);
        GrIrNote(_T("%s pass: rendered in %u ms (export %u, trace %u)"), quick ? _T("quick") : _T("full"),
                 GetTickCount() - t0, rend->lastExportMs, rend->lastTraceMs);
        if (quick)
        {
            // Keep the quick pass's log (the full pass overwrites gpurender_log.txt).
            TCHAR a[MAX_PATH], b[MAX_PATH];
            DWORD n = GetTempPath(MAX_PATH, a);
            if (n > 0 && n < MAX_PATH - 40)
            {
                _tcscpy(b, a);
                _tcscat(a, _T("gpurender_log.txt"));
                _tcscat(b, _T("gpurender_log_activeshade_quick.txt"));
                CopyFile(a, b, FALSE);
            }
        }
        rend->aaGrid = aa; rend->giPaths = paths; rend->lightSamples = ls; rend->noiseThresh = noise; rend->denoise = dn;
        rend->history = TemporalHistory();
        rend->keepExport = rend->reuseExport = false;
        if (!quick) { rend->kept = RtSceneData(); rend->keptValid = false; }   // free it
        if (mgr)
        {
            mgr->UpdateDisplay();
            if (mgr->GetHWnd()) UpdateWindow(mgr->GetHWnd());
        }
        doneAt = GetTickCount();
        GrIrNote(_T("  shown (%u ms after the start)"), doneAt - t0);
        busy = false;
    }

    void SetOwnerWnd(HWND h) { owner = h; }
    HWND GetOwnerWnd() const { return owner; }
    void SetIIRenderMgr(IIRenderMgr* m) { mgr = m; }
    IIRenderMgr* GetIIRenderMgr(IIRenderMgr*) const { return mgr; }
    void SetBitmap(Bitmap* b) { bmp = b; dirty = true; }
    Bitmap* GetBitmap(Bitmap*) const { return bmp; }
    void SetSceneINode(INode* n) { scene = n; restale = true; dirty = true; }
    INode* GetSceneINode() const { return scene; }
    void SetUseViewINode(bool b) { useViewNode = b; dirty = true; }
    bool GetUseViewINode() const { return useViewNode; }
    void SetViewINode(INode* n) { viewNode = n; dirty = true; }
    INode* GetViewINode() const { return viewNode; }
    void SetViewExp(ViewExp* v) { vpt = v; dirty = true; }
    ViewExp* GetViewExp() const { return vpt; }
    void SetRegion(const Box2& r) { region = r; }
    const Box2& GetRegion() const { return region; }
    void SetDefaultLights(DefaultLight* l, int n) { defl.assign(l, l + (l ? n : 0)); }
    const DefaultLight* GetDefaultLights(int& n) const { n = (int)defl.size(); return defl.empty() ? NULL : &defl[0]; }
    void SetProgressCallback(IRenderProgressCallback* p) { prog = p; }
    const IRenderProgressCallback* GetProgressCallback() const { return prog; }
    // Max's render button: render now (quick, then the full pass).
    void Render(Bitmap* b)
    {
        if (b) bmp = b;
        if (busy || !bmp || !scene) { dirty = true; return; }
        if (restale && watch) { busy = true; watch->Watch(scene); busy = false; restale = false; }
        dirty = false;
        DoRender(true);
        refine = true;
    }
    ULONG GetNodeHandle(int, int) { return 0; }
    bool GetScreenBBox(Box2&, INode*) { return false; }
    ActionTableId GetActionTableId() { return 0; }
    ActionCallback* GetActionCallback() { return NULL; }
    // Only while a pass runs: a pending update must not block a normal
    // render (Max refuses it as "possible recursion").
    BOOL IsRendering() { return busy; }
};
GrIRender* GrIRender::sActive = NULL;

void* GrIRenderInterface(GPURenderer* r, GrIRender*& ir)
{
    if (!ir) ir = new GrIRender(r);
    return static_cast<IInteractiveRender*>(ir);
}
void GrIRenderDelete(GrIRender* ir) { delete ir; }

//---------------------------------------------------------------------
// MAXScript access to the panel settings: a core interface "GPURender".
//   GPURender.setOption "gi" true      -- sets the current renderer's option
//   GPURender.getOption "gi"           -- its value (on/off as 1/0)
//   GPURender.optionNames()            -- all names
//   GPURender.setFogMap 1 1 someMap    -- Fog #1's colour (1) or opacity (2)
//                                         map, which MAXScript cannot set
// Works on the current production renderer when it is GPU Render.
//---------------------------------------------------------------------
struct GrOption
{
    const TCHAR* name;
    int   GPURenderer::* i;     // int / BOOL setting, or NULL
    float GPURenderer::* f;     // float setting, or NULL
    float lo, hi;               // the panel's limits
};

static const GrOption kGrOptions[] =
{
    { _T("renderOnCPU"),      &GPURenderer::forceCPU,      NULL, 0, 1 },
    { _T("antialiasing"),     &GPURenderer::aaGrid,        NULL, 1, 8 },
    { _T("maxDepth"),         &GPURenderer::maxDepth,      NULL, 0, 16 },
    { _T("areaLightSamples"), &GPURenderer::lightSamples,  NULL, 1, 64 },
    { _T("manyLightPicks"),   &GPURenderer::lightPicks,    NULL, 0, 64 },
    { _T("wavefront"),        &GPURenderer::wavefront,     NULL, 0, 1 },
    { _T("workQueue"),        &GPURenderer::workQueue,     NULL, 0, 1 },
    { _T("caustics"),         &GPURenderer::caustics,      NULL, 0, 1 },
    { _T("causticPhotons"),   &GPURenderer::causticPhotons, NULL, 10000, 50000000 },
    { _T("causticRadius"),    NULL, &GPURenderer::causticRadius, 0, 1000000 },
    { _T("gi"),               &GPURenderer::giEnabled,     NULL, 0, 1 },
    { _T("giBounces"),        &GPURenderer::giBounces,     NULL, 1, 8 },
    { _T("giPaths"),          &GPURenderer::giPaths,       NULL, 1, 256 },
    { _T("skyMultiplier"),    NULL, &GPURenderer::skyMult,       0, 100 },
    { _T("noiseThreshold"),   NULL, &GPURenderer::noiseThresh,   0, 1 },
    { _T("timeLimit"),        NULL, &GPURenderer::timeLimit,     0, 100000 },
    { _T("maxTextureSize"),   &GPURenderer::texLimit,      NULL, 0, 16384 },
    { _T("compressTextures"), &GPURenderer::texCompress,   NULL, 0, 1 },
    { _T("bucketsAlways"),    &GPURenderer::bucketsAlways, NULL, 0, 1 },
    { _T("exposure"),         NULL, &GPURenderer::exposureEV,    -20, 20 },
    { _T("denoise"),          &GPURenderer::denoise,       NULL, 0, 1 },
    { _T("denoiseStrength"),  NULL, &GPURenderer::denoiseAmt,    0, 1 },
    { _T("dof"),              &GPURenderer::dofEnabled,    NULL, 0, 1 },
    { _T("fStop"),            NULL, &GPURenderer::fStop,         0.5f, 64 },
    { _T("apertureBlades"),   &GPURenderer::bladeCount,    NULL, 0, 16 },
    { _T("motionBlur"),       &GPURenderer::motionBlur,    NULL, 0, 1 },
    { _T("shutter"),          NULL, &GPURenderer::shutter,       0.01f, 2 },
    { _T("clay"),             &GPURenderer::clayRender,    NULL, 0, 1 },
    { _T("aoDistance"),       NULL, &GPURenderer::aoDistance,    0, 1000000 },
    { _T("bloom"),            NULL, &GPURenderer::bloom,         0, 0.5f },
    { _T("bloomSize"),        NULL, &GPURenderer::bloomSize,     0.1f, 10 },
    { _T("glare"),            NULL, &GPURenderer::glare,         0, 0.5f },
    { _T("glareSpikes"),      &GPURenderer::glareSpikes,   NULL, 2, 16 },
    { _T("glareAngle"),       NULL, &GPURenderer::glareAngle,    -180, 180 },
    { _T("chromaticAberration"), NULL, &GPURenderer::chromatic,  -0.05f, 0.05f },
    { _T("lensDistortion"),   NULL, &GPURenderer::distortion,    -0.5f, 0.5f },
    { _T("filmGrain"),        NULL, &GPURenderer::grain,         0, 1 },
    { _T("filmic"),           &GPURenderer::filmic,        NULL, 0, 1 },
    { _T("giMaxBounces"),     &GPURenderer::giMaxBounces,  NULL, 0, 32 },
    { _T("aerialDistance"),   NULL, &GPURenderer::aerialDist,    0, 10000000 },
    { _T("mediumDensity"),    NULL, &GPURenderer::mediumDensity, 0, 10 },
    { _T("mediumAlbedo"),     NULL, &GPURenderer::mediumAlbedo,  0, 1 },
    { _T("mediumAnisotropy"), NULL, &GPURenderer::mediumG,       -0.95f, 0.95f },
    { _T("mediumDistance"),   NULL, &GPURenderer::mediumMaxDist, 0, 10000000 },
    { _T("lowNoiseSampling"), &GPURenderer::lowNoise,      NULL, 0, 1 },
    { _T("clampBounceOnly"),  &GPURenderer::clampBounce,   NULL, 0, 1 },
    { _T("cloudCover"),       NULL, &GPURenderer::cloudCover,    0, 1 },
    { _T("cloudBase"),        NULL, &GPURenderer::cloudBase,     0, 20000 },
    { _T("cloudTop"),         NULL, &GPURenderer::cloudTop,      10, 25000 },
    { _T("cloudSize"),        NULL, &GPURenderer::cloudSize,     50, 50000 },
    { _T("cloudDensity"),     NULL, &GPURenderer::cloudDensity,  0.01f, 10 },
    { _T("cloudSeed"),        &GPURenderer::cloudSeed,     NULL, 0, 1000 },
};

static GPURenderer* CurrentGpuRenderer()
{
    Renderer* r = GetCOREInterface()->GetCurrentRenderer();
    return (r && r->ClassID() == GPURENDER_CLASS_ID) ? static_cast<GPURenderer*>(r) : NULL;
}

static const GrOption* FindOption(const TCHAR* name)
{
    for (int k = 0; k < sizeof(kGrOptions) / sizeof(kGrOptions[0]); k++)
        if (name && _tcsicmp(name, kGrOptions[k].name) == 0) return &kGrOptions[k];
    return NULL;
}

// The realism rollup: each control edits the MAXScript option of that name;
// the panel shows value x mul (percent, haze per 1000 units).
struct GrRealismItem { int id, edit; const TCHAR* option; float mul, scale; };   // edit 0: check box
static const GrRealismItem kRealism[] =
{
    { IDC_R_FILMIC, 0, _T("filmic"), 1.0f, 1.0f },
    { IDC_R_BLOOM_SPIN, IDC_R_BLOOM_EDIT, _T("bloom"), 100.0f, 0.1f },
    { IDC_R_BLSIZE_SPIN, IDC_R_BLSIZE_EDIT, _T("bloomSize"), 1.0f, 0.05f },
    { IDC_R_GLARE_SPIN, IDC_R_GLARE_EDIT, _T("glare"), 100.0f, 0.1f },
    { IDC_R_GLSPIKE_SPIN, IDC_R_GLSPIKE_EDIT, _T("glareSpikes"), 1.0f, 1.0f },
    { IDC_R_GLANG_SPIN, IDC_R_GLANG_EDIT, _T("glareAngle"), 1.0f, 1.0f },
    { IDC_R_GRAIN_SPIN, IDC_R_GRAIN_EDIT, _T("filmGrain"), 100.0f, 1.0f },
    { IDC_R_CHROM_SPIN, IDC_R_CHROM_EDIT, _T("chromaticAberration"), 100.0f, 0.01f },
    { IDC_R_DISTORT_SPIN, IDC_R_DISTORT_EDIT, _T("lensDistortion"), 100.0f, 0.1f },
    { IDC_R_LDS, 0, _T("lowNoiseSampling"), 1.0f, 1.0f },
    { IDC_R_CLAMPI, 0, _T("clampBounceOnly"), 1.0f, 1.0f },
    { IDC_R_CAUST, 0, _T("caustics"), 1.0f, 1.0f },
    { IDC_R_MAXB_SPIN, IDC_R_MAXB_EDIT, _T("giMaxBounces"), 1.0f, 1.0f },
    { IDC_R_AERIAL_SPIN, IDC_R_AERIAL_EDIT, _T("aerialDistance"), 1.0f, 10.0f },
    { IDC_R_HAZE_SPIN, IDC_R_HAZE_EDIT, _T("mediumDensity"), 1000.0f, 0.01f },
    { IDC_R_HAZEALB_SPIN, IDC_R_HAZEALB_EDIT, _T("mediumAlbedo"), 1.0f, 0.01f },
    { IDC_R_HAZEG_SPIN, IDC_R_HAZEG_EDIT, _T("mediumAnisotropy"), 1.0f, 0.01f },
    { IDC_R_HAZED_SPIN, IDC_R_HAZED_EDIT, _T("mediumDistance"), 1.0f, 10.0f },
    { IDC_R_CCOVER_SPIN, IDC_R_CCOVER_EDIT, _T("cloudCover"), 100.0f, 1.0f },
    { IDC_R_CDENS_SPIN, IDC_R_CDENS_EDIT, _T("cloudDensity"), 1.0f, 0.05f },
    { IDC_R_CBASE_SPIN, IDC_R_CBASE_EDIT, _T("cloudBase"), 1.0f, 10.0f },
    { IDC_R_CTOP_SPIN, IDC_R_CTOP_EDIT, _T("cloudTop"), 1.0f, 10.0f },
    { IDC_R_CSIZE_SPIN, IDC_R_CSIZE_EDIT, _T("cloudSize"), 1.0f, 10.0f },
    { IDC_R_CSEED_SPIN, IDC_R_CSEED_EDIT, _T("cloudSeed"), 1.0f, 1.0f },
};
static const int kNumRealism = sizeof(kRealism) / sizeof(kRealism[0]);

void GPURenderParamDlg::LoadRealism(BOOL prog)
{
    if (!hRealism) return;
    for (int k = 0; k < kNumRealism; k++)
    {
        const GrRealismItem& it = kRealism[k];
        const GrOption* o = FindOption(it.option);
        if (!o) continue;
        if (it.edit == 0)
        {
            CheckDlgButton(hRealism, it.id, rend->*(o->i) ? BST_CHECKED : BST_UNCHECKED);
            if (prog) EnableWindow(GetDlgItem(hRealism, it.id), FALSE);
            continue;
        }
        ISpinnerControl* spin = GetISpinner(GetDlgItem(hRealism, it.id));
        if (!spin) continue;
        spin->LinkToEdit(GetDlgItem(hRealism, it.edit), o->i ? EDITTYPE_INT : EDITTYPE_FLOAT);
        if (o->i)
        {
            spin->SetLimits((int)o->lo, (int)o->hi, FALSE);
            spin->SetValue(rend->*(o->i), FALSE);
        }
        else
        {
            spin->SetLimits(o->lo * it.mul, o->hi * it.mul, FALSE);
            spin->SetScale(it.scale);
            spin->SetValue(rend->*(o->f) * it.mul, FALSE);
        }
        if (prog) spin->Disable();
        ReleaseISpinner(spin);
    }
}

void GPURenderParamDlg::RealismChanged(int id, ISpinnerControl* spin)
{
    for (int k = 0; k < kNumRealism; k++)
    {
        const GrRealismItem& it = kRealism[k];
        if (it.id != id || (it.edit == 0) != (spin == NULL)) continue;
        const GrOption* o = FindOption(it.option);
        if (!o) return;
        if (!spin)     rend->*(o->i) = IsDlgButtonChecked(hRealism, id) == BST_CHECKED;
        else if (o->i) rend->*(o->i) = spin->GetIVal();
        else           rend->*(o->f) = spin->GetFVal() / it.mul;
        return;
    }
}

#define GPURENDER_FP_ID Interface_ID(0x6b2e41d7, 0x19a35c08)

class GPURenderFP : public FPStaticInterface
{
public:
    DECLARE_DESCRIPTOR(GPURenderFP)
    enum { fn_set, fn_get, fn_names, fn_fogmap, fn_listdev, fn_setdev, fn_getdev, fn_savescene, fn_report };
    BEGIN_FUNCTION_MAP
        FN_2(fn_set, TYPE_BOOL, SetOption, TYPE_STRING, TYPE_FLOAT)
        FN_1(fn_get, TYPE_FLOAT, GetOption, TYPE_STRING)
        FN_0(fn_names, TYPE_TSTR_BV, OptionNames)
        FN_3(fn_fogmap, TYPE_BOOL, SetFogMap, TYPE_INT, TYPE_INT, TYPE_TEXMAP)
        FN_0(fn_listdev, TYPE_TSTR_BV, ListDevices)
        FN_1(fn_setdev, TYPE_BOOL, SetDevices, TYPE_STRING)
        FN_0(fn_getdev, TYPE_TSTR_BV, GetDevices)
        FN_1(fn_savescene, TYPE_BOOL, SaveScene, TYPE_STRING)
        FN_0(fn_report, TYPE_TSTR_BV, DeviceReport)
    END_FUNCTION_MAP

    // Fog (Environment > Atmosphere, 1-based index): which 1 = colour map,
    // 2 = opacity map; undefined clears it. Turns the map's Use option on/off.
    BOOL SetFogMap(int index, int which, Texmap* map)
    {
        Interface* ip = GetCOREInterface();
        if (index < 1 || index > ip->NumAtmospheric()) return FALSE;
        Atmospheric* a = ip->GetAtmospheric(index - 1);
        if (!a || a->ClassID() != Class_ID(FOG_CLASS_ID, 0)) return FALSE;
        StdFog* f = static_cast<StdFog*>(a);
        if (which == 1) { f->SetColorMap(map); f->SetUseMap(map != NULL); }
        else if (which == 2) { f->SetOpacMap(map); f->SetUseOpac(map != NULL); }
        else return FALSE;
        return TRUE;
    }

    // GPUs (per machine, all renderer instances): listDevices() = a line per
    // installed GPU; setDevices "all" | "0,2"; getDevices() = "all" or "0,2".
    TSTR ListDevices() { return gGpu.List(GrDevMask()); }
    BOOL SetDevices(TCHAR* text)
    {
        unsigned m = 0u;
        bool c = false;
        if (!GrParseDevices(text, m, c)) return FALSE;
        int n = gGpu.DeviceCount();
        if (m != 0u && (n <= 0 || (m & (n >= 32 ? 0xffffffffu : ((1u << n) - 1u))) != m)) return FALSE;   // only installed GPUs
        GrSetDevMask(m, c);
        return TRUE;
    }
    TSTR GetDevices() { return GrDevText(GrDevMask(), gDevCpu); }

    BOOL SaveScene(TCHAR* path) { gSaveScenePath = path ? path : _T(""); return TRUE; }

    // A report for bug reports: Windows, driver, GPUs and back ends, and a
    // benchmark render of gpurender_bench.grs (next to the plugin) on each
    // GPU. Also written to %TEMP%\gpurender_report.txt.
    TSTR DeviceReport()
    {
        TSTR r, one;
        OSVERSIONINFOEX os;
        memset(&os, 0, sizeof(os));
        os.dwOSVersionInfoSize = sizeof(os);
        GetVersionEx((OSVERSIONINFO*)&os);
        GrRealVersion(os);
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int cuda = grsDriverCuda();
        r = _T("GPU Render device report\n");
        one.printf(_T("Windows %d.%d build %d %s, %d CPU cores\n"), (int)os.dwMajorVersion, (int)os.dwMinorVersion,
                   (int)os.dwBuildNumber, os.szCSDVersion, (int)si.dwNumberOfProcessors);
        r += one;
        if (cuda) one.printf(_T("NVIDIA driver: supports CUDA %d.%d\n"), cuda / 1000, (cuda % 1000) / 10);
        else one = _T("NVIDIA driver: none found\n");
        r += one;
        one.printf(_T("Interface version %d; GPUs used: %s\n\n"), GRC_API_VERSION, GrDevText(GrDevMask(), gDevCpu).data());
        r += one;
        r += gGpu.List(GrDevMask());
        TSTR bench = GrPluginDir() + _T("gpurender_bench.grs");
        GrsFile f;
        const char* e = grsLoad(GrNarrow(bench.data()).c_str(), f);
        if (e) one.printf(_T("\nBenchmark: %s: %hs\n"), bench.data(), e);
        else one.printf(_T("\nBenchmark (gpurender_bench.grs, %d x %d, AA %d), each GPU alone:\n"),
                        f.set.width, f.set.height, f.set.aa);
        r += one;
        for (int d = 0; !e && d < gGpu.DeviceCount(); d++)
            r += gGpu.Bench(d, f);
        TCHAR tmp[MAX_PATH];
        GetTempPath(MAX_PATH, tmp);
        TSTR out = TSTR(tmp) + _T("gpurender_report.txt");
        FILE* fp = _tfopen(out.data(), _T("w"));
        if (fp) { _fputts(r.data(), fp); fclose(fp); }
        return r;
    }

    // False if GPU Render isn't the current renderer or the name is unknown.
    BOOL SetOption(TCHAR* name, float value)
    {
        GPURenderer* r = CurrentGpuRenderer();
        const GrOption* o = FindOption(name);
        if (!r || !o) return FALSE;
        value = value < o->lo ? o->lo : (value > o->hi ? o->hi : value);
        if (o->i) r->*(o->i) = (int)floorf(value + 0.5f);
        else      r->*(o->f) = value;
        if (r->activeDlg) r->activeDlg->LoadControls(FALSE);
        return TRUE;
    }
    float GetOption(TCHAR* name)
    {
        GPURenderer* r = CurrentGpuRenderer();
        const GrOption* o = FindOption(name);
        if (!r || !o) return 0.0f;
        return o->i ? (float)(r->*(o->i)) : r->*(o->f);
    }
    TSTR OptionNames()
    {
        TSTR s;
        for (int k = 0; k < sizeof(kGrOptions) / sizeof(kGrOptions[0]); k++)
        {
            if (k) s += _T(" ");
            s += kGrOptions[k].name;
        }
        return s;
    }
};

static GPURenderFP gGPURenderFP(
    GPURENDER_FP_ID, _T("GPURender"), 0, NULL, FP_CORE,
    GPURenderFP::fn_set, _T("setOption"), 0, TYPE_BOOL, 0, 2,
        _T("name"), 0, TYPE_STRING,
        _T("value"), 0, TYPE_FLOAT,
    GPURenderFP::fn_get, _T("getOption"), 0, TYPE_FLOAT, 0, 1,
        _T("name"), 0, TYPE_STRING,
    GPURenderFP::fn_names, _T("optionNames"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_fogmap, _T("setFogMap"), 0, TYPE_BOOL, 0, 3,
        _T("index"), 0, TYPE_INT,
        _T("which"), 0, TYPE_INT,
        _T("map"), 0, TYPE_TEXMAP,
    GPURenderFP::fn_listdev, _T("listDevices"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_setdev, _T("setDevices"), 0, TYPE_BOOL, 0, 1,
        _T("devices"), 0, TYPE_STRING,
    GPURenderFP::fn_getdev, _T("getDevices"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_savescene, _T("saveScene"), 0, TYPE_BOOL, 0, 1,
        _T("file"), 0, TYPE_STRING,
    GPURenderFP::fn_report, _T("deviceReport"), 0, TYPE_TSTR_BV, 0, 0,
    end);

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
