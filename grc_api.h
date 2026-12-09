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

#define GRC_API_VERSION 30  // 30: caustics (RtScene::photons); 29: wavefront, lightPicks, compact BVH / normals
#define GRC_DLL_NAME "gpurender_cuda.dll"

struct GrcDeviceInfo
{
    char   name[128];
    int    ccMajor, ccMinor;
    int    multiprocessors;
    size_t memBytes;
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
};

// Render options.
struct GrcOptions
{
    int    bucketMode;      // 0 = automatic (by memory), 1 = always buckets
    int    bucketRows;      // rows per band in bucket mode (0 = automatic)
    float* aov;             // render elements out: width*height*RT_AOV_COUNT*3 floats
                            // (rtcore.h RT_AOV_*), averaged per pixel; NULL = none
    float  timeLimit;       // seconds of tracing, then every pixel stops (0 = no limit)
    int    wavefront;       // 1 = wavefront mode (small kernels per ray stage), 0 = one kernel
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

#endif
