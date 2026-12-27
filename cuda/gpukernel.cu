/**********************************************************************
    gpukernel.cu - GPU Render CUDA back end (gpurender_cuda.dll)

    Built with CUDA 8.0 + VS2015 for Fermi (sm_20, Quadro 6000).
    Runs the same tracing code as the CPU renderer (rtcore.h) on every
    CUDA device; each device gets a full copy of the scene.

    Rendering is progressive and adaptive:
      - Each device owns an interleaved set of 16-row strips. When the
        frame buffers would not fit in GPU memory (very large images),
        the image is split into row bands ("buckets") instead, and the
        devices take bands from a shared queue.
      - It renders its pixels in passes: 1 sample per pixel first (a
        quick preview of the whole frame), then more per pass.
      - A pixel is clean once its noise estimate is below the threshold;
        an 8 x 8 tile stops only when all its pixels are clean (or have
        all their samples), so a pixel whose first samples happened to
        miss a rare bright light is not left noisy. Flat areas finish
        early and the time goes to noisy ones.
      - With a time limit, every pixel stops after the pass in which the
        time runs out (each has at least one pass).
      - Every launch is sized from the measured speed to take ~50 ms,
        far inside the Windows display-driver timeout (2 s).
 **********************************************************************/
#include <cuda_runtime.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <vector>
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <chrono>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "../grc_api.h"

// The tracing code again without the features most scenes don't use (see
// RT_LEVEL in rtcore.h): AdaptivePass<rt1::RtScene> and <rt2::RtScene> are
// smaller, faster programs. Their RtScene has the same layout as ours.
#define RT_NO_INCLUDES
namespace rt1 {
#undef RTCORE_H
#undef RT_LEVEL
#define RT_LEVEL 1
#include "../rtcore.h"
}
namespace rt2 {
#undef RTCORE_H
#undef RT_LEVEL
#define RT_LEVEL 2
#include "../rtcore.h"
}
#undef RT_LEVEL
#define RT_LEVEL 0
static_assert(sizeof(rt1::RtScene) == sizeof(RtScene) && sizeof(rt2::RtScene) == sizeof(RtScene), "RtScene layout");

#define GRC_EXPORT extern "C" __declspec(dllexport)

static const int kStripRows = 16;

//---------------------------------------------------------------------
// Kernel: one adaptive pass over a segment of a device's rows.
//---------------------------------------------------------------------
#include "pass.h"

template <class Scene>
__global__ void __launch_bounds__(128)
AdaptivePass(Scene s, PassParams p)
{
    grPassPixel(s, p, blockIdx.x * blockDim.x + threadIdx.x, blockIdx.y * blockDim.y + threadIdx.y);
}

// After a pass: an 8 x 8 tile of the device's rows stops only when every
// pixel in it is clean (2) or complete (1); otherwise its clean pixels
// carry on. Counts the pixels still sampling.
__global__ void TileResolve(int width, int nrows, unsigned char* done, int* stillActive)
{
    int x0 = (blockIdx.x * blockDim.x + threadIdx.x) * 8;
    int y0 = (blockIdx.y * blockDim.y + threadIdx.y) * 8;
    if (x0 >= width || y0 >= nrows) return;
    int x1 = x0 + 8 < width ? x0 + 8 : width, y1 = y0 + 8 < nrows ? y0 + 8 : nrows;
    bool open = false;
    for (int y = y0; y < y1 && !open; y++)
        for (int x = x0; x < x1; x++)
            if (done[(size_t)y * width + x] == 0) { open = true; break; }
    int active = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
        {
            unsigned char& d = done[(size_t)y * width + x];
            if (d == 2) d = open ? 0 : 1;
            if (d == 0) active++;
        }
    if (active) atomicAdd(stillActive, active);
}

//---------------------------------------------------------------------
// Wavefront mode (option): the same work as AdaptivePass, split into small
// kernels so the BVH traversal of the rays doesn't share a thread with the
// big shading code (on Fermi that code spills registers to local memory).
// For each sample of a pass: WfGen makes one camera ray per active pixel,
// then WfExtend (nearest hit) and WfShade (rtShadeTask: lighting, and the
// rays the path goes on as, into the other queue) alternate until no ray
// is left; WfFinish adds the samples to the pixels. WfEnd then does
// AdaptivePass's bookkeeping. Per pixel of the segment a slot collects the
// sample's light. Each ray carries its own random sequence (a child's is
// derived from its parent's), so the noise differs from AdaptivePass but
// not its average.
//---------------------------------------------------------------------
struct WfRay
{
    RtRayTask t;
    int slot;
    unsigned int rng;
    float sx, sy, time;
};

struct WfBuffers
{
    WfRay* q[2];
    RtHit* hit;          // per ray of the current queue; tri = -1: missed
    int* counts;         // [0], [1]: queue sizes (may run past cap: rays beyond it are dropped)
    float* slotRes;      // per slot: r, g, b, background seen (escaped)
    float* slotAov;      // per slot: numAov x rgb, or NULL
    int maxSlots, cap;
    struct GrOptix* optix;   // OptiX DLL: the hit search on the RT cores, else NULL
};

struct WfSink
{
    WfRay* q;
    int* count;
    int cap, slot, n;
    float sx, sy, time;
    unsigned int rngBase;
    RtRayTask scratch;
    // __host__ __device__ like rtShadeTask, which calls them (only the
    // device code ever runs).
    __host__ __device__ bool Room() const { return *(volatile int*)count < cap; }
    __host__ __device__ RtRayTask& Push()
    {
#ifdef __CUDA_ARCH__
        int i = atomicAdd(count, 1);
#else
        int i = (*count)++;
#endif
        if (i >= cap) return scratch;
        WfRay& r = q[i];
        r.slot = slot; r.sx = sx; r.sy = sy; r.time = time;
        r.rng = rtHash(rngBase ^ (0x9e3779b9u * (unsigned int)(++n)));
        return r.t;
    }
};

__global__ void WfGen(RtScene s, PassParams p, WfBuffers w, int k)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x;
    int r = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= p.width || r >= p.nrows) return;
    size_t idx = (size_t)(p.r0 + r) * p.width + x;
    int slot = r * p.width + x;
    float* res = w.slotRes + (size_t)slot * 4;
    res[0] = res[1] = res[2] = res[3] = 0.0f;
    if (w.slotAov)
        for (int q = 0; q < s.numAov * 3; q++) w.slotAov[(size_t)slot * s.numAov * 3 + q] = 0.0f;
    if (p.done[idx]) return;
    int n = p.count[idx] + k;
    if (n >= p.total) return;
    int y = p.rowMap[p.r0 + r];
    RtVec3 o, d;
    float sx, sy, time;
    unsigned int seed;
    rtCameraSample(s, x, y, p.aa, n, o, d, sx, sy, seed, time);
    int i = atomicAdd(&w.counts[0], 1);
    if (i >= w.cap) return;
    WfRay& ray = w.q[0][i];
    rtFirstTask(ray.t, o, d, n);
    ray.slot = slot; ray.rng = rtHash(seed); ray.sx = sx; ray.sy = sy; ray.time = time;
}

__global__ void __launch_bounds__(128)
WfExtend(RtScene s, WfBuffers w, int cur, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    const WfRay& r = w.q[cur][i];
    RtHit h;
    if (!rtTrace(s, r.t.o, r.t.d, RT_INF, false, h, r.time)) h.tri = -1;
    w.hit[i] = h;
}

__global__ void __launch_bounds__(128)
WfShade(RtScene s, WfBuffers w, int cur, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    WfRay r = w.q[cur][i];
    RtHit h = w.hit[i];
    RtVec3 result = rtV(0.0f, 0.0f, 0.0f);
    float escaped = 0.0f;
    RtVec3 av[RT_AOV_MAX];
    if (w.slotAov)
        for (int q = 0; q < s.numAov; q++) av[q] = result;
    WfSink sink;
    sink.q = w.q[cur ^ 1]; sink.count = &w.counts[cur ^ 1]; sink.cap = w.cap;
    sink.slot = r.slot; sink.n = 0; sink.sx = r.sx; sink.sy = r.sy; sink.time = r.time; sink.rngBase = r.rng;
    unsigned int rng = r.rng;
    rtShadeTask(s, r.t, h.tri >= 0, h, r.sx, r.sy, r.time, rng, result, escaped, w.slotAov ? av : 0, sink);
    if (s.indirectClamp > 0.0f && r.t.giDepth > 0) result = rtClampBounce(s, result);
    float* res = w.slotRes + (size_t)r.slot * 4;
    if (result.x != 0.0f) atomicAdd(&res[0], result.x);
    if (result.y != 0.0f) atomicAdd(&res[1], result.y);
    if (result.z != 0.0f) atomicAdd(&res[2], result.z);
    if (escaped != 0.0f) atomicAdd(&res[3], escaped);
    if (w.slotAov)
    {
        float* sa = w.slotAov + (size_t)r.slot * s.numAov * 3;
        for (int q = 0; q < s.numAov; q++)
        {
            if (av[q].x != 0.0f) atomicAdd(&sa[q * 3 + 0], av[q].x);
            if (av[q].y != 0.0f) atomicAdd(&sa[q * 3 + 1], av[q].y);
            if (av[q].z != 0.0f) atomicAdd(&sa[q * 3 + 2], av[q].z);
        }
    }
}

__global__ void WfFinish(RtScene s, PassParams p, WfBuffers w, int k)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x;
    int r = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= p.width || r >= p.nrows) return;
    size_t idx = (size_t)(p.r0 + r) * p.width + x;
    if (p.done[idx] || p.count[idx] + k >= p.total) return;
    int slot = r * p.width + x;
    const float* res = w.slotRes + (size_t)slot * 4;
    RtVec3 av[RT_AOV_MAX];
    float* aovSum = 0;
    if (p.aov && w.slotAov)
    {
        const float* sa = w.slotAov + (size_t)slot * s.numAov * 3;
        for (int q = 0; q < s.numAov; q++) av[q] = rtV(sa[q * 3], sa[q * 3 + 1], sa[q * 3 + 2]);
        aovSum = p.aov + idx * (s.numAov * 3);
    }
    float sm[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    rtAddSample(s, rtV(res[0], res[1], res[2]), rtClamp01(1.0f - res[3]), av, sm, aovSum);
    float* acc = p.accum + idx * 4;
    acc[0] += sm[0]; acc[1] += sm[1]; acc[2] += sm[2]; acc[3] += sm[3];
    float l = 0.3f * sm[0] + 0.59f * sm[1] + 0.11f * sm[2];
    p.lumSq[idx] += l * l;
}

// AdaptivePass's bookkeeping after a pass's samples.
// Test hook: an illegal write, which leaves the device's context broken
// until cudaDeviceReset - as a driver time-out does (see grcRender).
__global__ void GrFault(int* p)
{
    *(volatile int*)p = 1;
}

__global__ void WfEnd(PassParams p)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x;
    int r = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= p.width || r >= p.nrows) return;
    size_t idx = (size_t)(p.r0 + r) * p.width + x;
    if (p.done[idx]) return;
    int n = p.count[idx];
    int e = n + p.chunk < p.total ? n + p.chunk : p.total;
    atomicAdd(p.activeCounter, 1);
    p.count[idx] = e;
    const float* acc = p.accum + idx * 4;
    bool finished = e >= p.total;
    if (!finished && p.threshold > 0.0f && e >= p.minSamples)
    {
        float inv = 1.0f / e;
        float mean = (0.3f * acc[0] + 0.59f * acc[1] + 0.11f * acc[2]) * inv;
        float var = p.lumSq[idx] * inv - mean * mean;
        float se = sqrtf((var > 0.0f ? var : 0.0f) * inv);
        finished = se <= p.threshold * (mean > 0.05f ? mean : 0.05f);
    }
    if (e >= p.total) p.done[idx] = 1;
    else if (finished) p.done[idx] = 2;
}

// The OptiX host side (outside the anonymous namespace below: it includes
// standard headers).
#ifdef GR_OPTIX
#include "optix_host.h"
#endif

//---------------------------------------------------------------------
// Device scene upload
//---------------------------------------------------------------------
namespace {

struct DeviceScene
{
    std::vector<void*> allocs;
    RtScene scene;

    ~DeviceScene()
    {
        for (size_t i = 0; i < allocs.size(); i++)
            cudaFree(allocs[i]);
    }

    template <class T>
    bool Upload(const T* host, size_t count, const T*& dev)
    {
        dev = NULL;
        if (!host || count == 0) return true;
        void* p = NULL;
        if (cudaMalloc(&p, count * sizeof(T)) != cudaSuccess) return false;
        allocs.push_back(p);
        if (cudaMemcpy(p, host, count * sizeof(T), cudaMemcpyHostToDevice) != cudaSuccess) return false;
        dev = (const T*)p;
        return true;
    }

    bool Build(const RtScene& h)
    {
        scene = h;
        return Upload(h.tris, h.numTris, scene.tris)
            && Upload(h.shade, h.numTris, scene.shade)
            && Upload(h.uvs, h.uvs ? h.numTris : 0, scene.uvs)
            && Upload(h.colors, h.colors ? h.numTris : 0, scene.colors)
            && Upload(h.nodes, h.numNodes, scene.nodes)
            && Upload(h.materials, h.numMaterials, scene.materials)
            && Upload(h.lights, h.numLights, scene.lights)
            && Upload(h.procOps, h.numProcOps, scene.procOps)
            && Upload(h.objects, h.numObjects, scene.objects)
            && Upload(h.instances, h.numInstances, scene.instances)
            && Upload(h.tlas, h.numTlas, scene.tlas)
            && Upload(h.motions, h.numMotions, scene.motions)
            && Upload(h.matExtra, h.numMatExtra, scene.matExtra)
            && Upload(h.fogs, h.numFogs, scene.fogs)
            && Upload(h.firePts, h.numFirePts, scene.firePts)
            && Upload(h.deformTris, h.numDeformTris, scene.deformTris)
            && Upload(h.emitTris, h.numEmit, scene.emitTris)
            && Upload(h.emitCdf, h.numEmit > 0 ? (size_t)h.numEmit + 1 : 0, scene.emitCdf)
            && Upload(h.iesData, h.numIesData, scene.iesData)
            && Upload(h.textures, h.numTextures, scene.textures)
            && Upload(h.texels, h.numTexels, scene.texels)
            && Upload(h.envTexels, h.envTexels ? (size_t)h.envW * h.envH * 3 : 0, scene.envTexels)
            && Upload(h.envMarginal, h.envCdfW > 0 ? (size_t)h.envCdfH + 1 : 0, scene.envMarginal)
            && Upload(h.envConditional, h.envCdfW > 0 ? (size_t)h.envCdfH * (h.envCdfW + 1) : 0,
                      scene.envConditional)
            && Upload(h.photons, h.numPhotons, scene.photons)
            && Upload(h.photonCells, h.numPhotons > 0 ? (size_t)h.photonTable + 1 : 0, scene.photonCells)
            && Upload(h.volumes, h.numVolumes, scene.volumes)
            && Upload(h.volData, h.numVolData, scene.volData)
            && Upload(h.lightTree, h.numLightTree, scene.lightTree)
            && Upload(h.lightDistant, h.numLightDistant, scene.lightDistant)
            && Upload(h.lightMask, h.numLightMask, scene.lightMask);
    }
};

// A copy of (part of) a device's frame buffer for the main thread.
struct Snapshot
{
    std::vector<int> rows;            // image rows, in buffer order
    std::vector<float> accum;         // rgba sums
    std::vector<float> aov;           // render element sums (final snapshots only)
    std::vector<int> count;           // samples per pixel
    std::vector<float> lumSq;         // GrcState: the rest of the state (final snapshots)
    bool final;                       // last snapshot of these rows
};

// Results a device shares with the main thread.
struct DeviceShare
{
    std::mutex lock;
    std::vector<Snapshot> pending;    // not yet composed
    bool finished;                    // worker done
    long long samplesBase;            // pixel-samples of completed bands
    long long samplesDone;            // progress (finished pixels count as complete)
    long long samplesTaken;           // actually rendered, completed bands
    DeviceShare() : finished(false), samplesBase(0), samplesDone(0), samplesTaken(0) {}

    // Queues a snapshot. A non-final snapshot replaces an older non-final
    // one of the same rows (only the latest view of a band matters).
    void Push(Snapshot& s)
    {
        std::lock_guard<std::mutex> l(lock);
        if (!pending.empty() && !pending.back().final && pending.back().rows == s.rows)
            pending.pop_back();
        pending.push_back(Snapshot());
        pending.back().rows.swap(s.rows);
        pending.back().accum.swap(s.accum);
        pending.back().count.swap(s.count);
        pending.back().aov.swap(s.aov);
        pending.back().lumSq.swap(s.lumSq);
        pending.back().final = s.final;
    }
};

typedef std::chrono::high_resolution_clock Clock;

struct Job
{
    const RtScene* scene;
    int width, height, aa, total;
    float threshold;
    float timeLimit;              // seconds, 0 = none
    Clock::time_point start;
    std::atomic<bool> timedOut;
    float* aovOut;                // render elements (width*height*numAov*3), or NULL
    bool wavefront;               // GrcOptions::wavefront
    GrcState* state;              // stop and go on later, or NULL
    int level;                    // the program: 0 full, 1, 2 (rtSceneLevel)
    int devices;
    std::vector<int> devIds;       // CUDA device of each worker (the selected ones)
    std::vector<DeviceShare*> shares;
    std::vector<std::vector<int> > ownRows;   // progressive mode: interleaved strips per device
    bool buckets;
    int bandRows, numBands;
    std::atomic<int> nextBand;
    GrcNextBandFn bandFn;         // the plugin's work queue, or NULL
    void* bandUser;
    std::atomic<bool> abort;
    std::mutex errLock;
    std::string error;
    std::atomic<int> optixUsed;   // devices whose hit search ran on OptiX
    std::atomic<int> optixFailed; // ... that tried and couldn't
    std::string optixError;

    void Fail(int device, const char* what, cudaError_t e)
    {
        std::lock_guard<std::mutex> lock(errLock);
        if (error.empty())
        {
            char buf[512];
            cudaDeviceProp prop;
            const int id = device >= 0 && device < (int)devIds.size() ? devIds[device] : device;
            const char* name = (cudaGetDeviceProperties(&prop, id) == cudaSuccess) ? prop.name : "?";
            _snprintf(buf, sizeof(buf), "GPU %d (%s): %s failed: %s", id, name, what,
                      e == cudaSuccess ? "unknown" : cudaGetErrorString(e));
            buf[sizeof(buf) - 1] = 0;
            error = buf;
        }
        abort = true;
    }
};

template <class T>
static bool DevAlloc(std::vector<void*>& allocs, T*& p, size_t count)
{
    p = NULL;
    if (cudaMalloc((void**)&p, (count ? count : 1) * sizeof(T)) != cudaSuccess) return false;
    allocs.push_back(p);
    return cudaMemset(p, 0, (count ? count : 1) * sizeof(T)) == cudaSuccess;
}


// Device memory per pixel of frame buffer: accum (16) + lumSq (4) + count (4) + done (1),
// plus the render elements when they are wanted.
static const size_t kBytesPerPixel = 25;

// Bytes the scene takes on a device.
static size_t SceneBytes(const RtScene& h)
{
    size_t b = 0;
    b += (size_t)h.numTris * (sizeof(RtTri) + sizeof(RtTriShade));
    if (h.uvs) b += (size_t)h.numTris * sizeof(RtTriUV);
    if (h.colors) b += (size_t)h.numTris * sizeof(RtTriColor);
    b += (size_t)h.numNodes * sizeof(RtCNode);
    b += (size_t)h.numMaterials * sizeof(RtMaterial);
    b += (size_t)h.numLights * sizeof(RtLight);
    b += (size_t)h.numProcOps * sizeof(RtProcOp) + (size_t)h.numObjects * sizeof(RtObject);
    b += (size_t)h.numInstances * sizeof(RtInstance) + (size_t)h.numTlas * sizeof(RtCNode);
    b += (size_t)h.numMotions * sizeof(RtInstMotion);
    b += (size_t)h.numMatExtra * sizeof(RtMatExtra);
    b += (size_t)h.numFogs * sizeof(RtFog) + (size_t)h.numFirePts * sizeof(RtVec3);
    b += (size_t)h.numDeformTris * sizeof(RtTri);
    b += (size_t)h.numEmit * (sizeof(int) + sizeof(float)) + (size_t)h.numIesData * sizeof(float);
    b += (size_t)h.numTextures * sizeof(RtTexture);
    b += (size_t)h.numTexels * sizeof(unsigned int);
    if (h.envTexels) b += (size_t)h.envW * h.envH * 3 * sizeof(float);
    if (h.numPhotons > 0) b += (size_t)h.numPhotons * sizeof(RtPhoton) + ((size_t)h.photonTable + 1) * sizeof(int);
    b += (size_t)h.numVolumes * sizeof(RtVolume) + (size_t)h.numVolData;
    b += (size_t)h.numLightTree * sizeof(RtLightNode) + (size_t)h.numLightDistant * sizeof(int) + (size_t)h.numLightMask * sizeof(int);
    if (h.envCdfW > 0) b += ((size_t)h.envCdfH + 1 + (size_t)h.envCdfH * (h.envCdfW + 1)) * sizeof(float);
    return b;
}

// Frame buffers on one device, reused for each band.
struct FrameBuffers
{
    int* dRowMap; float* dAccum; float* dLumSq; int* dCount; unsigned char* dDone; int* dCounters;
    float* dAov;                  // NULL without render elements
    WfBuffers* wf;                // wavefront mode, else NULL
    struct GrOptix* path;         // OptiX DLL: the whole path tracer on the RT cores, else NULL
};

// One segment's pass in wavefront mode (see WfGen).
static cudaError_t WavefrontPass(DeviceScene& ds, const PassParams& p, WfBuffers& w, dim3 grid, dim3 block)
{
    for (int k = 0; k < p.chunk; k++)
    {
        cudaMemset(w.counts, 0, 2 * sizeof(int));
        WfGen<<<grid, block>>>(ds.scene, p, w, k);
        int cur = 0;
        for (int iter = 0; iter < 512; iter++)
        {
            int n = 0;
            cudaError_t e = cudaMemcpy(&n, w.counts + cur, sizeof(int), cudaMemcpyDeviceToHost);
            if (e != cudaSuccess) return e;
            if (n > w.cap) n = w.cap;
            if (n <= 0) break;
            cudaMemset(w.counts + (cur ^ 1), 0, sizeof(int));
            int nb = (n + 127) / 128;
#ifdef GR_OPTIX
            if (w.optix)
            {
                e = w.optix->Extend(w, cur, n);
                if (e != cudaSuccess) return e;
            }
            else
#endif
            WfExtend<<<nb, 128>>>(ds.scene, w, cur, n);
            WfShade<<<nb, 128>>>(ds.scene, w, cur, n);
            cur ^= 1;
        }
        WfFinish<<<grid, block>>>(ds.scene, p, w, k);
    }
    WfEnd<<<grid, block>>>(p);
    return cudaGetLastError();
}

// Renders a set of image rows to completion (adaptive, progressive),
// sharing snapshots along the way. Returns false on error or abort.
// Per-generation tuning: the thread block of the path-tracing kernel
// (x across the row, y rows). Measured with "grtest scene.grs --sweep";
// a result that beats the default by more than a few percent goes here.
// GR_BLOCK=XxY in the environment overrides it (that is what --sweep sets).
struct GenTuning { int ccMajor; int bx, by; };
static const GenTuning kTuning[] = {
    { 2, 32, 4 },   // Fermi (Quadro 6000: 32x4 measured, 2.0)
    { 3, 32, 4 },   // Kepler
    { 5, 32, 4 },   // Maxwell
    { 6, 32, 4 },   // Pascal
    { 7, 32, 4 },   // Volta, Turing
    { 8, 32, 4 },   // Ampere, Ada
    { 9, 32, 4 },   // Hopper
    { 10, 32, 4 },  // Blackwell
    { 12, 32, 4 },  // Blackwell (RTX 50)
};

static dim3 TunedBlock(int devId)
{
    char v[32] = { 0 };
    int bx = 0, by = 0;
    if (GetEnvironmentVariableA("GR_BLOCK", v, sizeof(v)) > 0 && sscanf(v, "%dx%d", &bx, &by) == 2
        && bx >= 8 && by >= 1 && bx * by <= 128 && bx * by % 32 == 0)   // kernels are built for 128 threads
        return dim3(bx, by);
    int major = 0;
    cudaDeviceGetAttribute(&major, cudaDevAttrComputeCapabilityMajor, devId);
    dim3 b(32, 4);
    for (size_t k = 0; k < sizeof(kTuning) / sizeof(kTuning[0]); k++)
        if (kTuning[k].ccMajor <= major) b = dim3(kTuning[k].bx, kTuning[k].by);
    return b;
}

static bool RenderRows(Job* job, int device, DeviceScene& ds, FrameBuffers& fb,
                       const std::vector<int>& rows, double& rate)
{
    const size_t kAovFloats = (size_t)job->scene->numAov * 3;     // per pixel
    DeviceShare& share = *job->shares[device];
    const int width = job->width;
    const int nOwned = (int)rows.size();
    const size_t nPix = (size_t)nOwned * width;
    cudaError_t e;

    cudaMemcpy(fb.dRowMap, &rows[0], nOwned * sizeof(int), cudaMemcpyHostToDevice);
    cudaMemset(fb.dAccum, 0, nPix * 4 * sizeof(float));
    cudaMemset(fb.dLumSq, 0, nPix * sizeof(float));
    cudaMemset(fb.dCount, 0, nPix * sizeof(int));
    cudaMemset(fb.dDone, 0, nPix);
    if (fb.dAov) cudaMemset(fb.dAov, 0, nPix * kAovFloats * sizeof(float));
    if (job->state && job->state->loaded)
    {
        // Go on from an earlier, stopped render.
        const GrcState& st = *job->state;
        std::vector<float> a(nPix * 4), l(nPix), av(fb.dAov ? nPix * kAovFloats : 0);
        std::vector<int> c(nPix);
        std::vector<unsigned char> dn(nPix);
        for (int r = 0; r < nOwned; r++)
        {
            size_t src = (size_t)rows[r] * width, dst = (size_t)r * width;
            memcpy(&a[dst * 4], st.accum + src * 4, width * 4 * sizeof(float));
            memcpy(&l[dst], st.lumSq + src, width * sizeof(float));
            if (fb.dAov) memcpy(&av[dst * kAovFloats], st.aov + src * kAovFloats, width * kAovFloats * sizeof(float));
            for (int x = 0; x < width; x++)
            {
                int k = st.count[src + x];
                dn[dst + x] = k < 0 ? 1 : 0;
                c[dst + x] = k < 0 ? -1 - k : k;
            }
        }
        e = cudaMemcpy(fb.dAccum, &a[0], nPix * 4 * sizeof(float), cudaMemcpyHostToDevice);
        if (e == cudaSuccess) e = cudaMemcpy(fb.dLumSq, &l[0], nPix * sizeof(float), cudaMemcpyHostToDevice);
        if (e == cudaSuccess) e = cudaMemcpy(fb.dCount, &c[0], nPix * sizeof(int), cudaMemcpyHostToDevice);
        if (e == cudaSuccess) e = cudaMemcpy(fb.dDone, &dn[0], nPix, cudaMemcpyHostToDevice);
        if (e == cudaSuccess && fb.dAov) e = cudaMemcpy(fb.dAov, &av[0], nPix * kAovFloats * sizeof(float), cudaMemcpyHostToDevice);
        if (e != cudaSuccess) { job->Fail(device, "uploading the saved render", e); return false; }
    }

    PassParams p;
    p.width = width; p.aa = job->aa; p.total = job->total;
    p.threshold = job->threshold;
    p.minSamples = job->total / 8 > 8 ? job->total / 8 : (job->total < 8 ? job->total : 8);
    p.aov = fb.dAov;
    p.rowMap = fb.dRowMap; p.accum = fb.dAccum; p.lumSq = fb.dLumSq; p.count = fb.dCount; p.done = fb.dDone;
    p.activeCounter = fb.dCounters; p.stillActive = fb.dCounters + 1;

    // A GPU that also drives a screen has a watchdog (Windows TDR, about
    // 2 s per launch): keep its launches shorter and smaller.
    int watchdog = 0;
    cudaDeviceGetAttribute(&watchdog, cudaDevAttrKernelExecTimeout, job->devIds[device]);
    const double targetMs = watchdog ? 25.0 : 50.0;
    const int maxChunk = watchdog ? 4 : 16;
    const dim3 block = TunedBlock(job->devIds[device]);
    // Threads that fill the GPU (Fermi: 1536 per SM). A launch smaller than
    // this leaves cores idle, so it measures a lower rate, so the next one
    // would be smaller still: slow scenes got stuck at one row per launch,
    // 4-7x slower. Below it more pixels cost hardly any extra time, so
    // launches grow until they fill the GPU or take 5 x targetMs.
    int numSm = 0;
    cudaDeviceGetAttribute(&numSm, cudaDevAttrMultiProcessorCount, job->devIds[device]);
    const double fillPixels = 1536.0 * (numSm > 0 ? numSm : 14);
    int chunk = 1;                   // samples per pixel this pass
    Clock::time_point lastSnap = Clock::now();
    Snapshot snap;
    std::vector<unsigned char> hDone;
    bool finished = false;
    double prevWork = 0.0;           // pixel-samples of the previous launch
    double lastMs = 0.0;             // ... how long it took
    int prevRows = 1;                // ... and its rows

    // (With a state to keep, a stop still goes through once to save it.)
    while (!finished && (!job->abort || (job->state && job->error.empty())))
    {
        // One pass over all rows, in segments of about targetMs.
        int counters[2] = { 0, 0 };
        cudaMemset(fb.dCounters + 1, 0, sizeof(int));
        for (int r0 = 0; r0 < nOwned && !job->abort; )
        {
            // Size assuming every pixel in the segment is still active
            // (the worst case), growing at most 2x per launch.
            int nrows;
            if (rate <= 0.0) nrows = 1;
            else
            {
                double fit = targetMs * rate / ((double)width * chunk);
                double fill = fillPixels / width;
                if (fit < fill)
                {
                    double grow = lastMs < 5.0 * targetMs ? 2.0 * prevRows : prevRows;
                    if (grow > fill) grow = fill;
                    if (fit < grow) fit = grow;
                }
                double cap = prevWork > 0.0 ? 2.0 * prevWork / ((double)width * chunk) : fit;
                if (fit > cap) fit = cap;
                nrows = fit < 1.0 ? 1 : (int)fit;
                // Whole blocks: the rows of a part-filled one cost nothing.
                nrows = (nrows + block.y - 1) / block.y * block.y;
            }
            prevRows = nrows;
            // Wavefront: always fill the queues. Each launch is one bounce, so
            // the 50 ms sizing isn't needed, and small segments (GI makes the
            // measured rate low) leave the GPU idle between host syncs.
            if (fb.wf) nrows = fb.wf->maxSlots / width > 0 ? fb.wf->maxSlots / width : 1;
            if (nrows > nOwned - r0) nrows = nOwned - r0;

            p.r0 = r0; p.nrows = nrows; p.chunk = chunk;
            cudaMemset(fb.dCounters, 0, sizeof(int));
            dim3 grid((width + block.x - 1) / block.x, (nrows + block.y - 1) / block.y);
            Clock::time_point t0 = Clock::now();
            if (fb.wf) e = WavefrontPass(ds, p, *fb.wf, grid, block);
#ifdef GR_OPTIX
            else if (fb.path) e = fb.path->Path(p, job->level);
#endif
            else
            {
                if (job->level >= 2) AdaptivePass<rt2::RtScene><<<grid, block>>>(*(const rt2::RtScene*)&ds.scene, p);
                else if (job->level == 1) AdaptivePass<rt1::RtScene><<<grid, block>>>(*(const rt1::RtScene*)&ds.scene, p);
                else AdaptivePass<RtScene><<<grid, block>>>(ds.scene, p);
                e = cudaGetLastError();
            }
            if (e == cudaSuccess) e = cudaDeviceSynchronize();
            if (e != cudaSuccess) { job->Fail(device, "rendering", e); return false; }
            double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            cudaMemcpy(counters, fb.dCounters, sizeof(int), cudaMemcpyDeviceToHost);

            double work = (double)counters[0] * chunk;
            if (counters[0] > 0)
            {
                double r = work / (ms > 0.01 ? ms : 0.01);
                rate = rate > 0.0 ? (r < 2.0 * rate ? r : 2.0 * rate) : r;
            }
            prevWork = (double)prevRows * width * chunk;   // (not the cut-off last segment)
            lastMs = ms;
            r0 += nrows;
        }
        // Stopped: only a render that may go on later still needs its state.
        const bool stopping = job->abort;
        if (stopping && (!job->state || !job->error.empty())) return false;
        {
            dim3 tb(16, 8);
            dim3 tg(((width + 7) / 8 + tb.x - 1) / tb.x, ((nOwned + 7) / 8 + tb.y - 1) / tb.y);
            TileResolve<<<tg, tb>>>(width, nOwned, fb.dDone, fb.dCounters + 1);
            e = cudaGetLastError();
            if (e == cudaSuccess) e = cudaDeviceSynchronize();
            if (e != cudaSuccess) { job->Fail(device, "rendering", e); return false; }
        }
        cudaMemcpy(&counters[1], fb.dCounters + 1, sizeof(int), cudaMemcpyDeviceToHost);
        finished = counters[1] == 0 || stopping;
        if (!finished && job->timeLimit > 0.0f
            && std::chrono::duration<double>(Clock::now() - job->start).count() > job->timeLimit)
        {
            job->timedOut = true;
            finished = true;
        }

        // Bigger passes once the preview is up.
        chunk = chunk * 2 > maxChunk ? maxChunk : chunk * 2;

        // Share a snapshot for the display (not too often: it's a copy
        // of the whole buffer), and always at the end.
        double sinceSnap = std::chrono::duration<double, std::milli>(Clock::now() - lastSnap).count();
        if (finished || sinceSnap > 700.0)
        {
            snap.rows = rows;
            snap.accum.resize(nPix * 4); snap.count.resize(nPix); hDone.resize(nPix);
            e = cudaMemcpy(&snap.accum[0], fb.dAccum, nPix * 4 * sizeof(float), cudaMemcpyDeviceToHost);
            if (e == cudaSuccess) e = cudaMemcpy(&snap.count[0], fb.dCount, nPix * sizeof(int), cudaMemcpyDeviceToHost);
            if (e == cudaSuccess) e = cudaMemcpy(&hDone[0], fb.dDone, nPix, cudaMemcpyDeviceToHost);
            snap.aov.clear();
            if (e == cudaSuccess && finished && fb.dAov)
            {
                snap.aov.resize(nPix * kAovFloats);
                e = cudaMemcpy(&snap.aov[0], fb.dAov, nPix * kAovFloats * sizeof(float), cudaMemcpyDeviceToHost);
            }
            snap.lumSq.clear();
            if (e == cudaSuccess && finished && job->state)
            {
                snap.lumSq.resize(nPix);
                e = cudaMemcpy(&snap.lumSq[0], fb.dLumSq, nPix * sizeof(float), cudaMemcpyDeviceToHost);
                for (size_t i = 0; i < nPix; i++)
                    if (hDone[i]) snap.count[i] = -1 - snap.count[i];       // (as GrcState::count)
            }
            if (e != cudaSuccess) { job->Fail(device, "reading back the image", e); return false; }
            long long done = 0, taken = 0;
            for (size_t i = 0; i < nPix; i++)
            {
                int k = snap.count[i] < 0 ? -1 - snap.count[i] : snap.count[i];
                done += hDone[i] ? job->total : k;
                taken += k;
            }
            snap.final = finished;
            {
                std::lock_guard<std::mutex> l(share.lock);
                share.samplesDone = share.samplesBase + done;
                if (finished)
                {
                    share.samplesBase += (long long)nPix * job->total;
                    share.samplesTaken += taken;
                }
            }
            share.Push(snap);
            lastSnap = Clock::now();
        }
    }
    return !job->abort;
}

// One host thread per device.
void DeviceWorker(Job* job, int device)
{
    const size_t kAovFloats = (size_t)job->scene->numAov * 3;     // per pixel
    DeviceShare& share = *job->shares[device];
    struct Done { DeviceShare& s; ~Done() { std::lock_guard<std::mutex> l(s.lock); s.finished = true; } } done = { share };

    cudaError_t e = cudaSetDevice(job->devIds[device]);
    if (e != cudaSuccess) { job->Fail(device, "cudaSetDevice", e); return; }

    // The kernel spills registers to local memory; on Fermi that is
    // cached in L1, so give L1 the larger share (48 KB).
    cudaFuncSetCacheConfig(AdaptivePass<RtScene>, cudaFuncCachePreferL1);
    cudaFuncSetCacheConfig(AdaptivePass<rt1::RtScene>, cudaFuncCachePreferL1);
    cudaFuncSetCacheConfig(AdaptivePass<rt2::RtScene>, cudaFuncCachePreferL1);
    cudaFuncSetCacheConfig(WfExtend, cudaFuncCachePreferL1);
    cudaFuncSetCacheConfig(WfShade, cudaFuncCachePreferL1);
    // The ambient-occlusion map traces shadow rays from inside map
    // evaluation, which shadow rays also call (cut-out maps), so the compiler
    // cannot size the stack: give each thread room for that extra nesting.
    cudaDeviceSetLimit(cudaLimitStackSize, 8192);

    DeviceScene ds;
    if (!ds.Build(*job->scene)) { job->Fail(device, "uploading the scene (out of GPU memory?)", cudaGetLastError()); return; }

    const int width = job->width;
    int maxRows = job->buckets ? job->bandRows : (int)job->ownRows[device].size();
    if (maxRows <= 0) return;
    const size_t nPix = (size_t)maxRows * width;

    std::vector<void*> allocs;
    struct Cleanup { std::vector<void*>& a; ~Cleanup() { for (size_t i = 0; i < a.size(); i++) cudaFree(a[i]); } } cleanup = { allocs };
    FrameBuffers fb;
    fb.dAov = NULL;
    if (!DevAlloc(allocs, fb.dRowMap, maxRows) || !DevAlloc(allocs, fb.dAccum, nPix * 4) ||
        !DevAlloc(allocs, fb.dLumSq, nPix) || !DevAlloc(allocs, fb.dCount, nPix) ||
        !DevAlloc(allocs, fb.dDone, nPix) || !DevAlloc(allocs, fb.dCounters, 2) ||
        (job->aovOut && !DevAlloc(allocs, fb.dAov, nPix * kAovFloats)))
    {
        job->Fail(device, "allocating the frame buffers (out of GPU memory?)", cudaGetLastError());
        return;
    }
    fb.wf = NULL;
    fb.path = NULL;
    WfBuffers wfb;
    if (job->wavefront)
    {
        // Slots for up to 256k pixels a segment; queues of twice that (GI
        // off, mirrors and glass branch).
        size_t slots = nPix < 262144 ? nPix : 262144;
        if (slots < (size_t)width) slots = width;
        wfb.maxSlots = (int)slots;
        wfb.cap = (int)(2 * slots);
        wfb.slotAov = NULL;
        wfb.optix = NULL;
        if (!DevAlloc(allocs, wfb.q[0], (size_t)wfb.cap) || !DevAlloc(allocs, wfb.q[1], (size_t)wfb.cap) ||
            !DevAlloc(allocs, wfb.hit, (size_t)wfb.cap) || !DevAlloc(allocs, wfb.counts, 2) ||
            !DevAlloc(allocs, wfb.slotRes, slots * 4) ||
            (job->aovOut && !DevAlloc(allocs, wfb.slotAov, slots * kAovFloats)))
        {
            job->Fail(device, "allocating the wavefront queues (out of GPU memory?)", cudaGetLastError());
            return;
        }
        fb.wf = &wfb;
    }
#ifdef GR_OPTIX
    GrOptix optix;                   // after the buffers: destroyed first
    {
        // (GR_OPTIX_OFF=1 in the environment: the CUDA programs, to compare.)
        char off[4] = { 0 };
        const bool use = GetEnvironmentVariableA("GR_OPTIX_OFF", off, sizeof(off)) == 0 || off[0] != '1';
        if (use && optix.Init(*job->scene) && (fb.wf || optix.InitPath(ds.scene, *job->scene)))
        {
            if (fb.wf) wfb.optix = &optix; else fb.path = &optix;
            job->optixUsed++;
        }
        else if (!optix.error.empty())
        {
            job->optixFailed++;
            std::lock_guard<std::mutex> l(job->errLock);
            job->optixError = optix.error;
        }
    }
#endif

    double rate = 0.0;               // active pixel-samples per ms, kept across bands
    if (!job->buckets)
    {
        RenderRows(job, device, ds, fb, job->ownRows[device], rate);
        return;
    }

    // Bucket mode: take row bands from the shared queue until none are left.
    std::vector<int> rows;
    for (;;)
    {
        int y0, y1;
        if (job->bandFn)
        {
            if (job->abort || !job->bandFn(job->bandUser, &y0, &y1)) break;
            if (y0 < 0) y0 = 0;
            if (y1 > job->height) y1 = job->height;
            if (y1 - y0 > job->bandRows) y1 = y0 + job->bandRows;
            if (y1 <= y0) continue;
        }
        else
        {
            int b = job->nextBand++;
            if (b >= job->numBands || job->abort) break;
            y0 = b * job->bandRows;
            y1 = y0 + job->bandRows < job->height ? y0 + job->bandRows : job->height;
        }
        rows.clear();
        for (int y = y0; y < y1; y++) rows.push_back(y);
        if (!RenderRows(job, device, ds, fb, rows, rate)) break;
    }
}

} // namespace

//---------------------------------------------------------------------
// Exports
//---------------------------------------------------------------------
GRC_EXPORT int __cdecl grcApiVersion()
{
    return GRC_API_VERSION;
}

GRC_EXPORT int __cdecl grcDeviceCount()
{
    int n = 0;
    if (cudaGetDeviceCount(&n) != cudaSuccess) return 0;
    return n;
}

GRC_EXPORT int __cdecl grcDeviceInfo(int index, GrcDeviceInfo* out)
{
    cudaDeviceProp p;
    if (!out || cudaGetDeviceProperties(&p, index) != cudaSuccess) return 0;
    memset(out, 0, sizeof(*out));
    strncpy(out->name, p.name, sizeof(out->name) - 1);
    out->ccMajor = p.major;
    out->ccMinor = p.minor;
    out->multiprocessors = p.multiProcessorCount;
    out->memBytes = p.totalGlobalMem;
    out->pciDomain = p.pciDomainID;
    out->pciBus = p.pciBusID;
    out->pciDevice = p.pciDeviceID;
    return 1;
}

GRC_EXPORT int __cdecl grcLayout(unsigned* out, int n)
{
    unsigned s[GRC_LAYOUT_COUNT];
    grcLayoutSizes(s);
    for (int i = 0; i < n && i < GRC_LAYOUT_COUNT; i++) out[i] = s[i];
    return GRC_LAYOUT_COUNT;
}

GRC_EXPORT int __cdecl grcRender(const RtScene* scene, int width, int height, int aaGrid,
                                 float noiseThreshold, const GrcOptions* options,
                                 float* rgba, GrcProgressFn progress, void* user,
                                 char* err, int errLen, GrcRenderStats* stats)
{
    if (err && errLen > 0) err[0] = 0;
    if (stats) memset(stats, 0, sizeof(*stats));
    int devices = grcDeviceCount();
    if (devices <= 0 || !scene || !rgba || width <= 0 || height <= 0)
    {
        if (err && errLen > 0) _snprintf(err, errLen, "No CUDA device available.");
        return GRC_ERROR;
    }

    Job job;
    job.scene = scene;
    job.width = width;
    job.height = height;
    job.aa = aaGrid < 1 ? 1 : aaGrid;
    job.total = rtSamplesPerPixel(*scene, job.aa);
    job.threshold = noiseThreshold > 0.0f ? noiseThreshold : 0.0f;
    job.timeLimit = options && options->timeLimit > 0.0f ? options->timeLimit : 0.0f;
    job.start = Clock::now();
    job.timedOut = false;
    job.aovOut = options ? options->aov : NULL;
    job.wavefront = options && options->wavefront != 0;
    // The smallest program that can draw this scene (GR_LEVEL=0..2 in the
    // environment asks for a bigger one, to compare).
    job.level = rtSceneLevel(*scene, job.aovOut != NULL);
    char lv[8] = { 0 };
    if (GetEnvironmentVariableA("GR_LEVEL", lv, sizeof(lv)) > 0 && lv[0] >= '0' && lv[0] <= '2' && lv[0] - '0' < job.level)
        job.level = lv[0] - '0';
    if (stats) stats->level = job.wavefront ? 0 : job.level;
    job.state = options ? options->state : NULL;
    if (job.state) job.state->saved = 0;
    job.optixUsed = 0; job.optixFailed = 0;
    const size_t kAovFloats = (size_t)scene->numAov * 3;
    const size_t bytesPerPixel = kBytesPerPixel + (job.aovOut ? kAovFloats * sizeof(float) : 0);
    // The selected devices (GrcOptions::deviceMask; 0 = all).
    unsigned mask = options ? options->deviceMask : 0u;
    for (int d = 0; d < devices && d < 32; d++)
        if (mask == 0u || ((mask >> d) & 1u)) job.devIds.push_back(d);
    if (job.devIds.empty())
    {
        if (err && errLen > 0) _snprintf(err, errLen, "None of the selected GPUs is installed.");
        return GRC_ERROR;
    }
    devices = (int)job.devIds.size();
    job.devices = devices;
    job.abort = false;
    job.nextBand = 0;
    job.bandFn = options ? options->nextBand : NULL;
    job.bandUser = options ? options->bandUser : NULL;

    // Memory: the scene goes to every device; the frame buffers must fit
    // in what is left. Whole-frame progressive rendering needs a buffer
    // for each device's share of the image; bucket mode only one band.
    const double MB = 1024.0 * 1024.0;
    size_t sceneBytes = SceneBytes(*scene);
    size_t minFree = (size_t)-1;
    int resets = 0;
    std::string resetInfo;           // what each reset did, for the error message
    for (int d = 0; d < devices; d++)
    {
        size_t fr = 0, tot = 0;
        const int id = job.devIds[d];
        cudaError_t e = cudaSetDevice(id);
        if (e == cudaSuccess) e = cudaMemGetInfo(&fr, &tot);
        if (e != cudaSuccess)
        {
            // Left broken by an earlier failure (e.g. a driver reset after a
            // time-out): reset the device and look again. cudaDeviceReset acts
            // on the current device, so make sure it is this one.
            cudaError_t first = e;
            cudaGetLastError();
            cudaSetDevice(id);
            cudaError_t rr = cudaDeviceReset();
            cudaGetLastError();
            resets++;
            fr = 0;
            e = cudaSetDevice(id);
            if (e == cudaSuccess) e = cudaFree(0);            // a fresh context
            if (e == cudaSuccess) e = cudaMemGetInfo(&fr, &tot);
            if (e != cudaSuccess) fr = 0;
            char b[192];
            _snprintf(b, sizeof(b), " GPU %d: %s; reset: %s; then: %s.", id, cudaGetErrorName(first),
                      cudaGetErrorName(rr), cudaGetErrorName(e));
            resetInfo += b;
        }
        if (fr < minFree) minFree = fr;
    }
    if (stats) stats->gpuReset = resets;
    if (minFree == (size_t)-1) minFree = 0;
    const size_t reserve = 160u * 1024u * 1024u;      // context, kernel stacks, driver
    if (resets > 0 && minFree == 0)
    {
        // Tested on 2 x Quadro 6000 (CUDA 8, driver R390): after a GPU fault
        // the reset succeeds but no new context can be made in this process
        // (cudaErrorDevicesUnavailable) - only restarting Max frees the GPUs.
        if (err && errLen > 0)
            _snprintf(err, errLen, "The GPUs could not be recovered after an earlier GPU failure; restart Max to use them again.%s",
                      resetInfo.c_str());
        return GRC_ERROR;
    }
    if (sceneBytes + reserve + 16u * 1024u * 1024u > minFree)
    {
        if (err && errLen > 0)
            _snprintf(err, errLen, "Scene needs %.0f MB of GPU memory, only %.0f MB free. Lower the texture size limit, or close other programs using the GPU; if it says 0 MB, restart Max.%s",
                      sceneBytes / MB, minFree / MB, resetInfo.c_str());
        return GRC_ERROR;
    }
    // Frame buffers may use up to 60% of what remains, at most 1.5 GB.
    double avail = (double)(minFree - sceneBytes - reserve) * 0.6;
    if (avail > 1536.0 * MB) avail = 1536.0 * MB;

    // Progressive: interleaved 16-row strips, strip k goes to device k % devices.
    job.ownRows.resize(devices);
    for (int y = 0; y < height; y++)
        job.ownRows[(y / kStripRows) % devices].push_back(y);
    size_t maxOwn = 0;
    for (int d = 0; d < devices; d++)
        if (job.ownRows[d].size() > maxOwn) maxOwn = job.ownRows[d].size();
    double progressiveBytes = (double)maxOwn * width * bytesPerPixel;

    int mode = options ? options->bucketMode : 0;
    job.buckets = mode == 1 || progressiveBytes > avail || job.bandFn != NULL;
    if (job.buckets)
    {
        if (job.state && job.state->loaded)
        {
            if (err && errLen > 0) _snprintf(err, errLen, "The saved render cannot go on: this one needs buckets.");
            return GRC_ERROR;
        }
        job.state = NULL;
    }
    if (job.bandFn)
    {
        // The plugin's queue: its band height, which must fit.
        int fitRows = (int)(avail / ((double)width * bytesPerPixel));
        int rows = options->bucketRows;
        if (rows < 1 || rows > fitRows)
        {
            if (err && errLen > 0)
                _snprintf(err, errLen, "Work-queue bands of %d rows do not fit in GPU memory (at most %d).", rows, fitRows);
            return GRC_ERROR;
        }
        job.bandRows = rows;
        job.numBands = 0;             // the plugin knows
    }
    else if (job.buckets)
    {
        // Bands of about a million pixels (or what fits): enough of them
        // that the GPUs stay evenly busy to the end, and the image fills
        // in steadily.
        int fitRows = (int)(avail / ((double)width * bytesPerPixel));
        int rows = options && options->bucketRows > 0 ? options->bucketRows : 1024 * 1024 / width;
        if (rows < 16) rows = 16;
        if (rows > fitRows) rows = fitRows;
        if (rows < 1)
        {
            if (err && errLen > 0)
                _snprintf(err, errLen, "Image is too wide for GPU memory (%d pixels).", width);
            return GRC_ERROR;
        }
        if (rows > height) rows = height;
        job.bandRows = rows;
        job.numBands = (height + rows - 1) / rows;
    }
    else
    {
        job.bandRows = 0;
        job.numBands = 0;
    }
    if (stats)
    {
        stats->buckets = job.buckets ? job.numBands : 0;
        stats->bandRows = job.bandRows;
        stats->sceneMB = sceneBytes / MB;
        stats->frameMB = (job.buckets ? (double)job.bandRows * width * bytesPerPixel : progressiveBytes) / MB;
        stats->freeMB = minFree / MB;
    }

    std::vector<DeviceShare> shares(devices);
    for (int d = 0; d < devices; d++) job.shares.push_back(&shares[d]);

    std::vector<unsigned char> rowVersion(height, 0);
    std::vector<std::thread> threads;
    for (int d = 0; d < devices; d++)
        threads.push_back(std::thread(DeviceWorker, &job, d));

    const long long totalWork = (long long)width * height * job.total;
    Clock::time_point lastCompose = Clock::now();
    bool aborted = false;
    long long samplesDone = 0;
    int stateRows = 0;               // rows whose state has come back
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        bool allFinished = true;
        bool anyPending = false, anyFinal = false;
        samplesDone = 0;
        for (int d = 0; d < devices; d++)
        {
            std::lock_guard<std::mutex> l(shares[d].lock);
            allFinished = allFinished && shares[d].finished;
            anyPending = anyPending || !shares[d].pending.empty();
            for (size_t i = 0; i < shares[d].pending.size(); i++)
                anyFinal = anyFinal || shares[d].pending[i].final;
            samplesDone += shares[d].samplesDone;
        }
        bool stop = allFinished || (job.abort && !job.state);

        // Compose snapshots into the image the caller shows: finished
        // bands right away (their buffers get reused), others every 0.7 s.
        double since = std::chrono::duration<double, std::milli>(Clock::now() - lastCompose).count();
        if (anyPending && (since > 700.0 || stop || anyFinal))
        {
            for (int d = 0; d < devices; d++)
            {
                std::vector<Snapshot> list;
                {
                    std::lock_guard<std::mutex> l(shares[d].lock);
                    list.swap(shares[d].pending);
                }
                for (size_t k = 0; k < list.size(); k++)
                {
                    const Snapshot& sn = list[k];
                    const bool full = job.state && !sn.lumSq.empty();       // the state to keep
                    for (size_t li = 0; li < sn.rows.size(); li++)
                    {
                        int y = sn.rows[li];
                        const float* src = &sn.accum[li * width * 4];
                        const int* cnt = &sn.count[li * width];
                        float* dst = rgba + (size_t)y * width * 4;
                        if (full)
                        {
                            const size_t at = (size_t)y * width;
                            memcpy(job.state->accum + at * 4, src, width * 4 * sizeof(float));
                            memcpy(job.state->lumSq + at, &sn.lumSq[li * width], width * sizeof(float));
                            memcpy(job.state->count + at, cnt, width * sizeof(int));
                            if (job.state->aov && !sn.aov.empty())
                                memcpy(job.state->aov + at * kAovFloats, &sn.aov[li * width * kAovFloats], width * kAovFloats * sizeof(float));
                            stateRows++;
                        }
                        #define GR_INV(n) ((n) > 0 ? 1.0f / (n) : ((n) < -1 ? 1.0f / (-1 - (n)) : 0.0f))
                        for (int x = 0; x < width; x++)
                        {
                            float inv = GR_INV(cnt[x]);
                            dst[x * 4 + 0] = src[x * 4 + 0] * inv;
                            dst[x * 4 + 1] = src[x * 4 + 1] * inv;
                            dst[x * 4 + 2] = src[x * 4 + 2] * inv;
                            dst[x * 4 + 3] = src[x * 4 + 3] * inv;
                        }
                        rowVersion[y] = (unsigned char)(rowVersion[y] == 255 ? 1 : rowVersion[y] + 1);
                        if (job.aovOut && !sn.aov.empty())
                        {
                            const float* as = &sn.aov[li * width * kAovFloats];
                            float* ad = job.aovOut + (size_t)y * width * kAovFloats;
                            for (int x = 0; x < width; x++)
                            {
                                float inv = GR_INV(cnt[x]);
                                for (size_t q = 0; q < kAovFloats; q++)
                                    ad[x * kAovFloats + q] = as[x * kAovFloats + q] * inv;
                            }
                        }
                    }
                }
            }
            lastCompose = Clock::now();
        }

        int progressRows = (int)((double)samplesDone / (double)totalWork * height);
        if (progress && !aborted && !progress(user, rgba, &rowVersion[0], progressRows))
        {
            job.abort = true;
            aborted = true;
        }
        if (stop || (aborted && !job.state))
        {
            // Make sure nothing queued after the last look is lost.
            bool left = false;
            for (int d = 0; d < devices && !left; d++)
            {
                std::lock_guard<std::mutex> l(shares[d].lock);
                left = !shares[d].pending.empty();
            }
            if (left && (!aborted || job.state) && allFinished) continue;
            break;
        }
    }
    for (size_t i = 0; i < threads.size(); i++)
        threads[i].join();
    if (job.state && job.error.empty() && stateRows >= height) job.state->saved = 1;

    if (stats)
    {
        stats->totalSamples = (double)totalWork;
        long long taken = 0;
        for (int d = 0; d < devices; d++) taken += shares[d].samplesTaken;
        stats->samplesTaken = (double)taken;
        stats->timedOut = job.timedOut ? 1 : 0;
        stats->optix = job.optixUsed;
        stats->optixFailed = job.optixFailed;
        if (job.optixFailed && err && errLen > 0)
            _snprintf(err, errLen, "%s", job.optixError.c_str());     // a note: the render itself went on
    }

    if (!job.error.empty())
    {
        // After an error (e.g. a driver reset) the CUDA context is
        // unusable; reset every device so the next render starts clean.
        for (int d = 0; d < devices; d++)
        {
            cudaSetDevice(job.devIds[d]);
            cudaDeviceReset();
        }
        if (err && errLen > 0)
        {
            strncpy(err, job.error.c_str(), errLen - 1);
            err[errLen - 1] = 0;
        }
        return GRC_ERROR;
    }
    // Test hook: GR_TEST_GPU_FAULT=1 in the environment breaks the GPUs
    // after a good render, as a driver time-out does, so the next render's
    // recovery (reset before it, log line) can be tested.
    char fault[8] = { 0 };
    if (GetEnvironmentVariableA("GR_TEST_GPU_FAULT", fault, sizeof(fault)) > 0 && fault[0] == '1')
        for (int d = 0; d < devices; d++)
        {
            cudaSetDevice(job.devIds[d]);
            GrFault<<<1, 1>>>((int*)16);
            cudaDeviceSynchronize();
        }
    return aborted ? GRC_ABORTED : GRC_OK;
}

//---------------------------------------------------------------------
// Denoiser on the GPU (same filter as denoise.cpp, one device)
//---------------------------------------------------------------------
namespace {

__device__ __forceinline__ float DnLum(const float* c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

__global__ void DnPrep(const float* rgba, const float* albedo, float* col, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    for (int c = 0; c < 3; c++) col[i * 3 + c] = rgba[i * 4 + c] / albedo[i * 3 + c];
}

__global__ void DnGrad(const float* depth, float* grad, int w, int h)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    size_t p = (size_t)y * w + x;
    float z = depth[p], m = 0.0f;
    if (z >= 0.0f)
    {
        const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
        for (int k = 0; k < 4; k++)
        {
            int xx = x + dx[k], yy = y + dy[k];
            if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
            float zq = depth[(size_t)yy * w + xx];
            if (zq < 0.0f) continue;
            float d = fabsf(zq - z);
            if (d > m && d < 0.1f * z) m = d;
        }
    }
    grad[p] = m;
}

__global__ void DnVar(const float* col, float* var, int w, int h)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    float s = 0.0f, s2 = 0.0f; int n = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
        {
            int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
            float l = DnLum(&col[((size_t)yy * w + xx) * 3]);
            s += l; s2 += l * l; n++;
        }
    float m = s / n;
    float v = s2 / n - m * m;
    var[(size_t)y * w + x] = v > 0.0f ? v : 0.0f;
}

__global__ void DnAtrous(const float* in, float* out, const float* varIn, float* varOut,
                         const float* normal, const float* depth, const float* albedo, const float* dgrad,
                         int w, int h, int step)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    const float k[5] = { 1.0f / 16, 1.0f / 4, 3.0f / 8, 1.0f / 4, 1.0f / 16 };
    const float sigmaL = 4.0f, sigmaZ = 1.0f;
    size_t p = (size_t)y * w + x;
    float zp = depth[p];
    float n0 = normal[p * 3], n1 = normal[p * 3 + 1], n2 = normal[p * 3 + 2];
    float a0 = albedo[p * 3], a1 = albedo[p * 3 + 1], a2 = albedo[p * 3 + 2];
    float lp = DnLum(&in[p * 3]);

    float vsum = 0.0f, vw = 0.0f;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
        {
            int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
            float kk = (dx == 0 ? 0.5f : 0.25f) * (dy == 0 ? 0.5f : 0.25f);
            vsum += varIn[(size_t)yy * w + xx] * kk; vw += kk;
        }
    float lumScale = 1.0f / (sigmaL * sqrtf(vsum / vw) + 1e-4f);

    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, wsum = 0.0f, var = 0.0f;
    for (int j = -2; j <= 2; j++)
    {
        int yy = y + j * step;
        if (yy < 0 || yy >= h) continue;
        for (int i = -2; i <= 2; i++)
        {
            int xx = x + i * step;
            if (xx < 0 || xx >= w) continue;
            size_t q = (size_t)yy * w + xx;
            float wgt = k[i + 2] * k[j + 2];
            if (q != p)
            {
                float zq = depth[q];
                if ((zp < 0.0f) != (zq < 0.0f)) continue;
                float e = fabsf(lp - DnLum(&in[q * 3])) * lumScale;
                if (zp >= 0.0f)
                {
                    float nd = n0 * normal[q * 3] + n1 * normal[q * 3 + 1] + n2 * normal[q * 3 + 2];
                    if (nd <= 0.0f) continue;
                    nd *= nd; nd *= nd; nd *= nd; nd *= nd; nd *= nd; nd *= nd;
                    wgt *= nd;
                    float dist = sqrtf((float)(i * i + j * j)) * step;
                    e += fabsf(zp - zq) / (sigmaZ * dgrad[p] * dist + 1e-3f * zp + 1e-6f);
                    float da = fabsf(a0 - albedo[q * 3]) + fabsf(a1 - albedo[q * 3 + 1]) + fabsf(a2 - albedo[q * 3 + 2]);
                    e += da * da * 20.0f;
                }
                if (e > 30.0f) continue;
                wgt *= __expf(-e);
            }
            s0 += in[q * 3] * wgt; s1 += in[q * 3 + 1] * wgt; s2 += in[q * 3 + 2] * wgt;
            var += varIn[q] * wgt * wgt;
            wsum += wgt;
        }
    }
    if (wsum <= 0.0f) wsum = 1.0f;
    out[p * 3] = s0 / wsum; out[p * 3 + 1] = s1 / wsum; out[p * 3 + 2] = s2 / wsum;
    varOut[p] = var / (wsum * wsum);
}

__global__ void DnFinish(float* rgba, const float* col, const float* albedo, float strength, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    for (int c = 0; c < 3; c++)
        rgba[i * 4 + c] = rgba[i * 4 + c] * (1.0f - strength) + col[i * 3 + c] * albedo[i * 3 + c] * strength;
}

} // namespace

// Filters rgba (w*h*4 floats) in place with the guide images. Returns
// GRC_OK, or GRC_ERROR (e.g. not enough memory: the caller uses the CPU).
GRC_EXPORT int __cdecl grcDenoise(float* rgba, const float* normal, const float* depth, const float* albedo,
                                  int w, int h, float strength, char* err, int errLen)
{
    if (err && errLen > 0) err[0] = 0;
    if (w <= 0 || h <= 0 || !rgba) return GRC_ERROR;
    if (cudaSetDevice(0) != cudaSuccess) return GRC_ERROR;
    const size_t n = (size_t)w * h;
    size_t freeB = 0, totB = 0;
    if (cudaMemGetInfo(&freeB, &totB) != cudaSuccess)
    {
        cudaGetLastError();
        cudaDeviceReset();          // left broken by an earlier failure
        cudaSetDevice(0);
        freeB = 0;
        cudaMemGetInfo(&freeB, &totB);
    }
    if (n * 18 * sizeof(float) + (64u << 20) > freeB)
    {
        if (err && errLen > 0) _snprintf(err, errLen, "not enough GPU memory for denoising");
        return GRC_ERROR;
    }
    std::vector<void*> allocs;
    struct Cleanup { std::vector<void*>& a; ~Cleanup() { for (size_t i = 0; i < a.size(); i++) cudaFree(a[i]); } } cleanup = { allocs };
    float *dRgba, *dNrm, *dDepth, *dAlb, *dA, *dB, *dVa, *dVb, *dGrad;
    if (!DevAlloc(allocs, dRgba, n * 4) || !DevAlloc(allocs, dNrm, n * 3) || !DevAlloc(allocs, dDepth, n) ||
        !DevAlloc(allocs, dAlb, n * 3) || !DevAlloc(allocs, dA, n * 3) || !DevAlloc(allocs, dB, n * 3) ||
        !DevAlloc(allocs, dVa, n) || !DevAlloc(allocs, dVb, n) || !DevAlloc(allocs, dGrad, n))
    {
        if (err && errLen > 0) _snprintf(err, errLen, "GPU allocation failed");
        return GRC_ERROR;
    }
    cudaMemcpy(dRgba, rgba, n * 4 * sizeof(float), cudaMemcpyHostToDevice);
    cudaMemcpy(dNrm, normal, n * 3 * sizeof(float), cudaMemcpyHostToDevice);
    cudaMemcpy(dDepth, depth, n * sizeof(float), cudaMemcpyHostToDevice);
    cudaMemcpy(dAlb, albedo, n * 3 * sizeof(float), cudaMemcpyHostToDevice);

    int lin = (int)((n + 255) / 256);
    dim3 b2(16, 16), g2((w + 15) / 16, (h + 15) / 16);
    DnPrep<<<lin, 256>>>(dRgba, dAlb, dA, (int)n);
    DnGrad<<<g2, b2>>>(dDepth, dGrad, w, h);
    DnVar<<<g2, b2>>>(dA, dVa, w, h);
    float *in = dA, *out = dB, *vin = dVa, *vout = dVb;
    for (int it = 0; it < 5; it++)
    {
        DnAtrous<<<g2, b2>>>(in, out, vin, vout, dNrm, dDepth, dAlb, dGrad, w, h, 1 << it);
        float* t = in; in = out; out = t;
        t = vin; vin = vout; vout = t;
    }
    DnFinish<<<lin, 256>>>(dRgba, in, dAlb, strength, (int)n);
    cudaError_t e = cudaGetLastError();
    if (e == cudaSuccess) e = cudaDeviceSynchronize();
    if (e == cudaSuccess) e = cudaMemcpy(rgba, dRgba, n * 4 * sizeof(float), cudaMemcpyDeviceToHost);
    if (e != cudaSuccess)
    {
        if (err && errLen > 0) _snprintf(err, errLen, "%s", cudaGetErrorString(e));
        cleanup.a.clear();          // freed by the reset
        cudaDeviceReset();          // so the next render starts clean
        return GRC_ERROR;
    }
    return GRC_OK;
}
