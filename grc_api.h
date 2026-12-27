/**********************************************************************
    grc_api.h - interface between the Max plugin and the CUDA DLL

    The plugin (VS2005) loads gpurender_cuda.dll (CUDA 8 + VS2015) at
    runtime. Only plain C types and the POD structs from rtcore.h cross
    this boundary, so the two compilers' runtimes never mix.
 **********************************************************************/
#ifndef GRC_API_H
#define GRC_API_H

#include <stddef.h>
#include "rtcore.h"

#define GRC_API_VERSION 40  // 40: RtScene::fogs as an array, firePts; 39: RtMatExtra (RtMaterial::extra), 360 degree camera; 38: materials made of two, Matte/Shadow, wire, light lists / projectors / motion, RtScene::numAov, outlines; 37: voxel volumes, light tree, GrcOptions::state, GrcRenderStats::level; 36: RtScene indirectClamp, sampler, clouds, RtMaterial::priority; 35: RtScene GI roulette / aerial / medium, RtMaterial sheen, coat, SSS, dispersion; 34: RtScene sun disc, RtMaterial::noShadow; 33: GrcDeviceInfo PCI address, grcLayout, several back-end DLLs; 32: GrcOptions::nextBand (plugin's work queue); 31: GrcOptions::deviceMask; 30: caustics (RtScene::photons); 29: wavefront, lightPicks, compact BVH / normals
// The back ends (one per CUDA toolkit), oldest first; the plugin loads every
// one it finds next to itself and gives each GPU to the newest with native
// code for it. ccMin..ccMax = compute capabilities (x 10) with native code.
#define GRC_DLL_CUDA8   "gpurender_cuda8.dll"    // CUDA 8:  Fermi .. Maxwell (20 .. 52; Pascal through PTX)
#define GRC_DLL_CUDA11  "gpurender_cuda11.dll"   // CUDA 11: Kepler 3.5 .. Ampere (35 .. 86)
#define GRC_DLL_CUDA12  "gpurender_cuda12.dll"   // CUDA 12: Maxwell .. Blackwell (50 .. 120)
#define GRC_DLL_OPTIX   "gpurender_optix.dll"    // CUDA 12 + OptiX 9.0: Turing .. Blackwell (75 .. 120), RT cores
#define GRC_DLL_LEGACY  "gpurender_cuda.dll"     // 2.0's name for the CUDA 8 DLL

struct GrcDeviceInfo
{
    char   name[128];
    int    ccMajor, ccMinor;
    int    multiprocessors;
    size_t memBytes;
    int    pciDomain, pciBus, pciDevice;   // the same card seen by several back ends
};

// Called on the thread that called grcRender, about every 100 ms.
// rgba: width*height*4 floats (the current, progressively refined image).
// rowDone[y]: a version number, changed whenever row y's pixels in rgba
// changed (0 = nothing yet). rowsDone: progress, 0..height.
// Return 0 to abort.

struct GrcRenderStats
{
    double totalSamples;    // pixel-samples without adaptive stopping
    double samplesTaken;    // pixel-samples actually rendered
    int    buckets;         // 0: whole frame progressive; else number of row bands
    int    bandRows;        // rows per band (bucket mode)
    double sceneMB;         // scene data per GPU
    double frameMB;         // frame buffers per GPU
    double freeMB;          // smallest free GPU memory before the render
    int    timedOut;        // 1: stopped at the time limit
    int    optix;           // GPUs whose hit search ran on OptiX (RT cores; gpurender_optix.dll)
    int    optixFailed;     // GPUs where OptiX couldn't start (err says why); they used CUDA
    int    gpuReset;        // GPUs that an earlier failed render had left unusable, reset first
    int    level;           // the program used: 0 full, 1 without the 2.1+ features, 2 simple (rtSceneLevel)
};

// Render options.
// The plugin's work queue (several back ends rendering one image): fills
// [*y0, *y1) with the next band of rows to render; returns 0 when none is
// left. Called from the back end's worker threads, so it must be thread-safe.
typedef int (__cdecl *GrcNextBandFn)(void* user, int* y0, int* y1);

// The state of a whole-frame render, to stop it and go on later: per pixel, in
// image order. count: samples taken, or -1 - samples for a finished pixel.
struct GrcState
{
    float* accum;           // rgba sums, width*height*4
    float* lumSq;           // sums of squared brightness
    int*   count;
    float* aov;             // render element sums (RtScene::numAov*3 a pixel), or NULL
    int    loaded;          // in: 1 = go on from these, 0 = start new
    int    saved;           // out: 1 = filled (also after a stop); 0 = not possible (buckets)
};

struct GrcOptions
{
    int    bucketMode;      // 0 = automatic (by memory), 1 = always buckets
    int    bucketRows;      // rows per band in bucket mode (0 = automatic)
    float* aov;             // render elements out: width*height*RtScene::numAov*3 floats
                            // (rtcore.h RT_AOV_*), averaged per pixel; NULL = none
    float  timeLimit;       // seconds of tracing, then every pixel stops (0 = no limit)
    int    wavefront;       // 1 = wavefront mode (small kernels per ray stage), 0 = one kernel
    unsigned deviceMask;    // bit i set = CUDA device i renders; 0 = all devices
    GrcNextBandFn nextBand; // not NULL: render only the bands this returns (bands of at most
    void*  bandUser;        // bucketRows rows, which must be set), writing just their rows of
                            // rgba and aov; other back ends render the rest at the same time
    GrcState* state;        // not NULL: go on from / keep the state of the render (one back end only)
};
typedef int (__cdecl *GrcProgressFn)(void* user, const float* rgba, const unsigned char* rowDone, int rowsDone);

// grcRender results
#define GRC_OK       1
#define GRC_ABORTED  0
#define GRC_ERROR   -1

typedef int  (__cdecl *GrcApiVersionFn)();
typedef int  (__cdecl *GrcDeviceCountFn)();
typedef int  (__cdecl *GrcDeviceInfoFn)(int index, GrcDeviceInfo* out);
// noiseThreshold: a pixel stops sampling once the standard error of its
// brightness is below this fraction of the brightness (0 = always take
// all samples).
typedef int  (__cdecl *GrcRenderFn)(const RtScene* scene, int width, int height, int aaGrid,
                                    float noiseThreshold, const GrcOptions* options,
                                    float* rgba, GrcProgressFn progress, void* user,
                                    char* err, int errLen, GrcRenderStats* stats);

// Denoises rgba (w*h*4 floats) in place, guided by normal (3/px), depth
// (1/px, -1 = background) and albedo (3/px). GRC_OK or GRC_ERROR.
typedef int  (__cdecl *GrcDenoiseFn)(float* rgba, const float* normal, const float* depth, const float* albedo,
                                     int w, int h, float strength, char* err, int errLen);

// The sizes of the structs that cross the boundary, as this compiler lays
// them out: the plugin (VS2005) refuses a DLL (VS2015 .. VS2022) that
// disagrees, instead of crashing on a mismatched scene.
#define GRC_LAYOUT_COUNT 21
inline void grcLayoutSizes(unsigned* s)
{
    s[0] = sizeof(RtScene);      s[1] = sizeof(RtTri);       s[2] = sizeof(RtTriShade);
    s[3] = sizeof(RtTriUV);      s[4] = sizeof(RtTriColor);  s[5] = sizeof(RtCNode);
    s[6] = sizeof(RtMaterial);   s[7] = sizeof(RtLight);     s[8] = sizeof(RtInstance);
    s[9] = sizeof(RtInstMotion); s[10] = sizeof(RtTexture);  s[11] = sizeof(RtPhoton);
    s[12] = sizeof(RtProcOp);    s[13] = sizeof(RtObject);   s[14] = sizeof(RtFog);
    s[15] = sizeof(GrcOptions);  s[16] = sizeof(GrcDeviceInfo); s[17] = sizeof(GrcRenderStats);
    s[18] = sizeof(RtVolume);    s[19] = sizeof(RtLightNode); s[20] = sizeof(RtMatExtra);
}
// Fills out[0..n) with the DLL's sizes; returns GRC_LAYOUT_COUNT.
typedef int  (__cdecl *GrcLayoutFn)(unsigned* out, int n);

#endif
