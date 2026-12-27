/**********************************************************************
    grtest.exe - renders a GPU Render scene file (.grs) with a back-end
    DLL, without 3ds Max. For testing the CUDA back ends on any Windows PC
    with an NVIDIA card, and for device reports.

      grtest scene.grs [--dll gpurender_cuda12.dll] [--gpu N] [--out image.ppm]
          Renders the scene (all GPUs of the DLL, or GPU N of it) and prints
          the time, mean brightness and an image checksum.
      grtest scene.grs --sweep [--dll X] [--gpu N]
          Renders the scene with each thread block shape (GR_BLOCK) and
          prints the times: per-generation tuning (phase 4). Send the
          result with the GPU's name to fill the tuning table.
      grtest --report [scene.grs]
          Windows, driver, every back end next to grtest.exe and its GPUs, and
          the scene (default gpurender_bench.grs) rendered on each GPU alone
          by each back end that can run it.

    The DLLs and the scene file must come from the same GPU Render build.
 **********************************************************************/
#include <windows.h>
#include <stdio.h>
#include <string>
#include "grscene.h"
#include "remote.h"

struct Backend
{
    const char* file;
    HMODULE module;
    GrcDeviceInfoFn fnInfo;
    GrcRenderFn fnRender;
    int devices;
    std::string status;
};

static std::string ExeDir()
{
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    while (n > 0 && path[n - 1] != '\\') n--;
    path[n] = 0;
    return path;
}

static Backend LoadBackend(const char* file)
{
    Backend b;
    b.file = file; b.module = NULL; b.fnInfo = NULL; b.fnRender = NULL; b.devices = 0;
    std::string path = strchr(file, '\\') || strchr(file, '/') ? std::string(file) : ExeDir() + file;
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) { b.status = "not found"; return b; }
    b.module = LoadLibraryExA(path.c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!b.module)
    {
        char m[64];
        sprintf(m, "failed to load (error %u)", (unsigned)GetLastError());
        b.status = m;
        return b;
    }
    GrcApiVersionFn fnVersion = (GrcApiVersionFn)GetProcAddress(b.module, "grcApiVersion");
    GrcDeviceCountFn fnCount = (GrcDeviceCountFn)GetProcAddress(b.module, "grcDeviceCount");
    GrcLayoutFn fnLayout = (GrcLayoutFn)GetProcAddress(b.module, "grcLayout");
    b.fnInfo = (GrcDeviceInfoFn)GetProcAddress(b.module, "grcDeviceInfo");
    b.fnRender = (GrcRenderFn)GetProcAddress(b.module, "grcRender");
    unsigned mine[GRC_LAYOUT_COUNT], theirs[GRC_LAYOUT_COUNT];
    grcLayoutSizes(mine);
    memset(theirs, 0, sizeof(theirs));
    if (!fnVersion || !fnCount || !fnLayout || !b.fnInfo || !b.fnRender || fnVersion() != GRC_API_VERSION
        || fnLayout(theirs, GRC_LAYOUT_COUNT) != GRC_LAYOUT_COUNT || memcmp(mine, theirs, sizeof(mine)) != 0)
    {
        b.status = "wrong version (not from this build)";
        b.fnRender = NULL;
        return b;
    }
    b.devices = fnCount();
    b.status = b.devices > 0 ? "ok" : "no GPU it can use (or the driver is too old for it)";
    return b;
}

static void WritePpm(const char* path, const float* rgba, int w, int h)
{
    FILE* f = fopen(path, "wb");
    if (!f) { printf("Can't write %s\n", path); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int c = 0; c < 3; c++)
        {
            float v = rgba[i * 4 + c];
            v = v <= 0.0f ? 0.0f : (v >= 1.0f ? 1.0f : v);
            fputc((int)(255.0 * pow((double)v, 1.0 / 2.2) + 0.5), f);
        }
    fclose(f);
}

// Renders; prints one line. Returns false on an error. seconds: the time.
static bool Render(const Backend& b, unsigned mask, const char* what, const GrsFile& f, const char* out,
                   double* seconds = NULL)
{
    GrcOptions o;
    memset(&o, 0, sizeof(o));
    o.bucketMode = f.set.bucketMode; o.bucketRows = f.set.bucketRows;
    o.wavefront = f.set.wavefront; o.timeLimit = f.set.timeLimit;
    o.deviceMask = mask;
    std::vector<float> rgba((size_t)f.set.width * f.set.height * 4, 0.0f);
    GrcRenderStats st;
    memset(&st, 0, sizeof(st));
    char err[512] = { 0 };
    LARGE_INTEGER q0, q1, fq;
    QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&q0);
    int r = b.fnRender(&f.scene, f.set.width, f.set.height, f.set.aa, f.set.noise, &o, &rgba[0], NULL, NULL,
                       err, sizeof(err), &st);
    QueryPerformanceCounter(&q1);
    if (r != GRC_OK) { printf("%s: failed: %s\n", what, err); return false; }
    if (seconds) *seconds = (double)(q1.QuadPart - q0.QuadPart) / fq.QuadPart;
    double mean = 0.0;
    unsigned sum = grsChecksum(&rgba[0], f.set.width, f.set.height, mean);
    if (st.level > 0) printf("(program %d) ", st.level);
    if (st.optix > 0) printf("(OptiX) ");
    if (st.optixFailed > 0) printf("(OptiX failed: %s) ", err);
    printf("%s: %.2f s, mean %.4f, checksum %08x\n", what, (double)(q1.QuadPart - q0.QuadPart) / fq.QuadPart, mean, sum);
    if (out) WritePpm(out, &rgba[0], f.set.width, f.set.height);
    return true;
}

// The real Windows version (GetVersionEx says 6.2 on Windows 10/11 to
// programs without a manifest for them).
static void GrRealVersion(OSVERSIONINFOEXA& os)
{
    typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOEXW*);
    RtlGetVersionFn fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOEXW w;
    memset(&w, 0, sizeof(w));
    w.dwOSVersionInfoSize = sizeof(w);
    if (fn && fn(&w) == 0)
    {
        os.dwMajorVersion = w.dwMajorVersion; os.dwMinorVersion = w.dwMinorVersion; os.dwBuildNumber = w.dwBuildNumber;
        WideCharToMultiByte(CP_ACP, 0, w.szCSDVersion, -1, os.szCSDVersion, sizeof(os.szCSDVersion), NULL, NULL);
    }
}

static const char* kDlls[] = { GRC_DLL_CUDA8, GRC_DLL_CUDA11, GRC_DLL_CUDA12, GRC_DLL_OPTIX };
static const int kNumDlls = 4;

static int Report(const char* scenePath)
{
    OSVERSIONINFOEXA os;
    memset(&os, 0, sizeof(os));
    os.dwOSVersionInfoSize = sizeof(os);
#pragma warning(suppress: 4996)
    GetVersionExA((OSVERSIONINFOA*)&os);
    GrRealVersion(os);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int cuda = grsDriverCuda();
    printf("GPU Render device report (grtest)\n");
    printf("Windows %d.%d build %d %s, %d CPU cores\n", (int)os.dwMajorVersion, (int)os.dwMinorVersion,
           (int)os.dwBuildNumber, os.szCSDVersion, (int)si.dwNumberOfProcessors);
    if (cuda) printf("NVIDIA driver: supports CUDA %d.%d\n", cuda / 1000, (cuda % 1000) / 10);
    else printf("NVIDIA driver: none found\n");
    printf("Interface version %d\n\n", GRC_API_VERSION);

    std::vector<Backend> be;
    for (int k = 0; k < kNumDlls; k++)
    {
        be.push_back(LoadBackend(kDlls[k]));
        const Backend& b = be.back();
        printf("%s: %s\n", b.file, b.status.c_str());
        for (int d = 0; d < b.devices; d++)
        {
            GrcDeviceInfo i;
            memset(&i, 0, sizeof(i));
            if (!b.fnInfo(d, &i)) continue;
            printf("  %d: %s, compute %d.%d, %d MB, PCI %d:%d:%d\n", d, i.name, i.ccMajor, i.ccMinor,
                   (int)(i.memBytes >> 20), i.pciDomain, i.pciBus, i.pciDevice);
        }
    }

    GrsFile f;
    const char* e = grsLoad(scenePath, f);
    if (e) { printf("\nBenchmark: %s: %s\n", scenePath, e); return 1; }
    printf("\nBenchmark (%s, %d x %d, AA %d), each GPU alone:\n", scenePath, f.set.width, f.set.height, f.set.aa);
    for (size_t k = 0; k < be.size(); k++)
        for (int d = 0; d < be[k].devices; d++)
        {
            GrcDeviceInfo i;
            memset(&i, 0, sizeof(i));
            be[k].fnInfo(d, &i);
            char what[256];
            sprintf(what, "%s GPU %d %s", be[k].file, d, i.name);
            Render(be[k], 1u << d, what, f, NULL);
        }
    return 0;
}

static int Run(int argc, char** argv)
{
    const char* scene = NULL;
    const char* dll = NULL;
    const char* out = NULL;
    const char* serve = NULL;     // (internal testing: remote.h)
    int gpu = -1;
    bool report = false, sweep = false;
    int wavefront = -1, aa = 0;
    for (int a = 1; a < argc; a++)
    {
        if (!strcmp(argv[a], "--report")) report = true;
        else if (!strcmp(argv[a], "--sweep")) sweep = true;
        else if (!strcmp(argv[a], "--wavefront")) wavefront = 1;
        else if (!strcmp(argv[a], "--megakernel")) wavefront = 0;
        else if (!strcmp(argv[a], "--serve") && a + 1 < argc) serve = argv[++a];
        else if (!strcmp(argv[a], "--level") && a + 1 < argc) SetEnvironmentVariableA("GR_LEVEL", argv[++a]);
        else if (!strcmp(argv[a], "--aa") && a + 1 < argc) aa = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--dll") && a + 1 < argc) dll = argv[++a];
        else if (!strcmp(argv[a], "--gpu") && a + 1 < argc) gpu = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--out") && a + 1 < argc) out = argv[++a];
        else if (argv[a][0] != '-' && !scene) scene = argv[a];
        else { scene = NULL; report = false; break; }
    }
    std::string bench = ExeDir() + "gpurender_bench.grs";
    if (report) return Report(scene ? scene : bench.c_str());
    if (!scene && !serve)
    {
        printf("grtest scene.grs [--dll gpurender_cuda12.dll] [--gpu N] [--out image.ppm]\n"
               "       [--wavefront | --megakernel] [--aa N]   (override the scene file's settings)\n"
               "       [--level 0|1|2]   (the largest program allowed: 0 full, 1, 2 simple)\n"
               "grtest scene.grs --sweep [--dll X] [--gpu N]\n"
               "grtest --report [scene.grs]\n");
        return 2;
    }

    GrsFile f;
    const char* e = serve ? NULL : grsLoad(scene, f);
    if (e) { printf("%s: %s\n", scene, e); return 1; }
    if (wavefront >= 0) f.set.wavefront = wavefront;
    if (aa > 0) f.set.aa = aa;
    // Without --dll: the newest back end that has a GPU.
    Backend b;
    b.devices = 0;
    if (dll) b = LoadBackend(dll);
    else
        for (int k = kNumDlls - 1; k >= 0 && b.devices <= 0; k--) b = LoadBackend(kDlls[k]);
    if (b.devices <= 0) { printf("%s: %s\n", dll ? dll : "back ends", dll ? b.status.c_str() : "none has a GPU it can use"); return 1; }
    if (serve)
    {
        printf("%s, %d GPU%s\n", b.file, b.devices, b.devices == 1 ? "" : "s");
        grRemoteServe(serve, b.fnRender);
        return 0;
    }
    if (gpu >= b.devices) { printf("%s has no GPU %d\n", b.file, gpu); return 1; }
    char what[256];
    if (gpu >= 0) sprintf(what, "%s GPU %d", b.file, gpu);
    else sprintf(what, "%s, %d GPU%s", b.file, b.devices, b.devices == 1 ? "" : "s");
    printf("%s: %d x %d, AA %d, %s\n", scene, f.set.width, f.set.height, f.set.aa,
           f.set.wavefront ? "wavefront" : "one kernel");
    if (sweep)
    {
        // Thread block shapes (x by y, at most 128 threads); the first is
        // the built-in default for most cards. One warm-up render first.
        static const char* shapes[] = { "32x4", "32x2", "64x2", "16x8", "8x16", "128x1", "16x4", "64x1", "32x1" };
        GrcDeviceInfo i;
        memset(&i, 0, sizeof(i));
        b.fnInfo(gpu >= 0 ? gpu : 0, &i);
        printf("Sweep on %s (compute %d.%d)\n", i.name, i.ccMajor, i.ccMinor);
        unsigned mask = gpu >= 0 ? 1u << gpu : 1u;
        SetEnvironmentVariableA("GR_BLOCK", shapes[0]);
        if (!Render(b, mask, "warm-up", f, NULL)) return 1;
        double best = 0.0, base = 0.0;
        const char* bestShape = shapes[0];
        for (size_t k = 0; k < sizeof(shapes) / sizeof(shapes[0]); k++)
        {
            SetEnvironmentVariableA("GR_BLOCK", shapes[k]);
            char w[64];
            sprintf(w, "block %s", shapes[k]);
            double t = 0.0;
            if (!Render(b, mask, w, f, NULL, &t)) continue;
            if (k == 0) base = t;
            if (best == 0.0 || t < best) { best = t; bestShape = shapes[k]; }
        }
        SetEnvironmentVariableA("GR_BLOCK", NULL);
        if (base > 0.0)
            printf("Best: %s, %.1f%% faster than 32x4 (noise is a few %%: run twice)\n", bestShape, 100.0 * (base - best) / base);
        return 0;
    }
    return Render(b, gpu >= 0 ? 1u << gpu : 0u, what, f, out) ? 0 : 1;
}

// Ends without unloading the back ends: with several CUDA DLLs loaded,
// their runtime's cleanup at process exit can hang (grtest then never
// returns to the caller, e.g. Max's DOSCommand). Everything is written
// by then, so end the process directly.
int main(int argc, char** argv)
{
    int r = Run(argc, argv);
    fflush(stdout);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), (UINT)r);
    return r;
}
