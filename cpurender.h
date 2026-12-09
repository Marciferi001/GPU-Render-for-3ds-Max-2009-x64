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

// Renders the scene into rgba (width*height*4 floats, row 0 = top), and
// the render elements into aov (width*height*RT_AOV_COUNT*3) if not NULL.
CpuRenderResult CpuRender(const RtScene& scene, int width, int height, int aaGrid,
                          float* rgba, CpuRenderMonitor* monitor, float* aov = NULL);

#endif
