/**********************************************************************
    cpurender.cpp - multithreaded CPU reference renderer

    Worker threads take rows from a shared counter and trace them with
    the functions in rtcore.h. Only the calling thread talks to Max (via
    the monitor), since the Max SDK is not thread-safe.
 **********************************************************************/
#include <windows.h>
#include <process.h>
#include <vector>
#include "cpurender.h"

namespace {

struct Job
{
    const RtScene* scene;
    int width, height, aa;
    float* rgba;
    float* aov;                   // render elements (RT_AOV_COUNT x rgb per pixel), or NULL
    unsigned char* rowDone;
    volatile LONG nextRow;
    volatile LONG rowsDone;
    volatile LONG abort;
    volatile LONG crashed;
    CpuNextBandFn bandFn;         // the plugin's work queue, or NULL
    void* bandUser;
};

void RenderRow(Job& job, int y)
{
    float* row = job.rgba + (size_t)y * job.width * 4;
    if (!job.aov)
    {
        for (int x = 0; x < job.width; x++)
            rtRenderPixel(*job.scene, x, y, job.aa, row + x * 4);
        return;
    }
    const int na = RT_AOV_COUNT * 3;
    const int n = rtSamplesPerPixel(*job.scene, job.aa);
    const float inv = 1.0f / (float)n;
    for (int x = 0; x < job.width; x++)
    {
        float sum[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float* a = job.aov + ((size_t)y * job.width + x) * na;
        for (int q = 0; q < na; q++) a[q] = 0.0f;
        rtRenderSamples(*job.scene, x, y, job.aa, 0, n, sum, a);
        for (int c = 0; c < 4; c++) row[x * 4 + c] = sum[c] * inv;
        for (int q = 0; q < na; q++) a[q] *= inv;
    }
}

unsigned __stdcall Worker(void* arg)
{
    Job& job = *static_cast<Job*>(arg);
    try
    {
        for (;;)
        {
            if (job.abort) break;
            if (job.bandFn)
            {
                int y0 = 0, y1 = 0;
                if (!job.bandFn(job.bandUser, &y0, &y1)) break;
                for (int y = y0 < 0 ? 0 : y0; y < y1 && y < job.height && !job.abort; y++)
                {
                    RenderRow(job, y);
                    job.rowDone[y] = 1;
                    InterlockedIncrement(&job.rowsDone);
                }
                continue;
            }
            LONG y = InterlockedIncrement(&job.nextRow) - 1;
            if (y >= job.height) break;
            RenderRow(job, (int)y);
            job.rowDone[y] = 1;
            InterlockedIncrement(&job.rowsDone);
        }
    }
    catch (...)
    {
        // With /EHa this also catches access violations, so a bug in the
        // tracer stops the render instead of taking down 3ds Max.
        InterlockedExchange(&job.crashed, 1);
        InterlockedExchange(&job.abort, 1);
    }
    return 0;
}

} // namespace

CpuRenderResult CpuRender(const RtScene& scene, int width, int height, int aaGrid,
                          float* rgba, CpuRenderMonitor* monitor, float* aov,
                          CpuNextBandFn nextBand, void* bandUser, int maxThreads)
{
    CpuRenderResult res;
    res.aborted = false;
    res.crashed = false;

    std::vector<unsigned char> rowDone(height, 0);

    Job job;
    job.scene = &scene;
    job.width = width;
    job.height = height;
    job.aa = aaGrid < 1 ? 1 : aaGrid;
    job.rgba = rgba;
    job.aov = aov;
    job.rowDone = &rowDone[0];
    job.nextRow = 0;
    job.rowsDone = 0;
    job.abort = 0;
    job.crashed = 0;
    job.bandFn = nextBand;
    job.bandUser = bandUser;

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors;
    if (maxThreads > 0 && n > maxThreads) n = maxThreads;
    if (n < 1) n = 1;
    if (n > MAXIMUM_WAIT_OBJECTS) n = MAXIMUM_WAIT_OBJECTS;
    res.threads = n;

    std::vector<HANDLE> threads;
    for (int i = 0; i < n; i++)
    {
        HANDLE h = (HANDLE)_beginthreadex(NULL, 0, Worker, &job, 0, NULL);
        if (h) threads.push_back(h);
    }
    if (threads.empty())
    {
        // Could not start threads: render on this one.
        Worker(&job);
    }
    else
    {
        for (;;)
        {
            DWORD r = WaitForMultipleObjects((DWORD)threads.size(), &threads[0], TRUE, 100);
            bool finished = (r != WAIT_TIMEOUT);
            if (monitor && !monitor->Update(rgba, &rowDone[0], (int)job.rowsDone))
            {
                InterlockedExchange(&job.abort, 1);
                res.aborted = true;
            }
            if (finished) break;
        }
        for (size_t i = 0; i < threads.size(); i++)
            CloseHandle(threads[i]);
    }

    if (monitor)
        monitor->Update(rgba, &rowDone[0], (int)job.rowsDone);

    res.crashed = job.crashed != 0;
    if (res.crashed) res.aborted = true;
    return res;
}
