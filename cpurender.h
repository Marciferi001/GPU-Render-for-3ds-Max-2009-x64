/**********************************************************************
    cpurender.h - multithreaded CPU reference renderer
 **********************************************************************/
#ifndef GPURENDER_CPURENDER_H
#define GPURENDER_CPURENDER_H

#include "rtcore.h"

// Callback invoked on the calling thread roughly every 100 ms while
// rendering. Return false to abort.
class CpuRenderMonitor
{
public:
    virtual ~CpuRenderMonitor() {}
    // rgba: width*height*4 floats. rowDone[y] != 0 once row y is final.
    virtual bool Update(const float* rgba, const unsigned char* rowDone, int rowsDone) = 0;
};

struct CpuRenderResult
{
    bool aborted;
    bool crashed;       // an exception was caught in a worker thread
    int  threads;
};

// The plugin's work queue (as GrcNextBandFn in grc_api.h): fills [*y0, *y1)
// with the next band of rows; 0 when none is left. Must be thread-safe.
typedef int (__cdecl *CpuNextBandFn)(void* user, int* y0, int* y1);

// Renders the scene into rgba (width*height*4 floats, row 0 = top), and
// the render elements into aov (width*height*RT_AOV_COUNT*3) if not NULL.
// With nextBand, only the bands it hands out (other back ends render the
// rest at the same time); rowsDone then counts this renderer's rows.
CpuRenderResult CpuRender(const RtScene& scene, int width, int height, int aaGrid,
                          float* rgba, CpuRenderMonitor* monitor, float* aov = NULL,
                          CpuNextBandFn nextBand = NULL, void* bandUser = NULL, int maxThreads = 0);

#endif
