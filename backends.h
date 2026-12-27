/**********************************************************************
    backends.h - the CUDA back ends and the choice of GPUs
 **********************************************************************/
#ifndef GPURENDER_BACKENDS_H
#define GPURENDER_BACKENDS_H

#include "max.h"
#include "bmmlib.h"   // defines BMMExport, then includes bitmap.h
#include "render.h"
#include "resource.h"
#include "export.h"
#include "cpurender.h"
#include "grc_api.h"
#include "grscene.h"
#include "progress.h"
#include "remote.h"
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


extern HINSTANCE hInstance;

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
        if (r != GRC_ERROR)
            GrLog(_T("GPU program: %s"), stats.level >= 2 ? _T("simple (the scene needs no advanced features)")
                  : (stats.level == 1 ? _T("standard") : _T("full")));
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

extern GpuBridge gGpu;

// (backends.cpp)
extern TSTR gSaveScenePath;          // GPURender.saveScene: the next render writes its scene there
extern GrProgress gProgress;         // the kept state of a stopped render
extern bool gDevCpu;                 // the CPU joins the GPUs (work queue)
TSTR GrPluginDir();
std::string GrNarrow(const TCHAR* t);
TSTR GrIniPath();
std::string GrProgressFile();
std::string GrRemoteFolder();
bool GrParseDevices(const TCHAR* text, unsigned& mask, bool& cpu);
unsigned GrDevMask();
TSTR GrDevText(unsigned m, bool cpu);
void GrSetDevMask(unsigned m, bool cpu);
void GrRealVersion(OSVERSIONINFOEX& os);

#endif
