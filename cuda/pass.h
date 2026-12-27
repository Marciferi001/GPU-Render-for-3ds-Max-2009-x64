/**********************************************************************
    pass.h - one adaptive pass of one pixel, shared by the CUDA kernel
    (gpukernel.cu) and the OptiX program (optix_path.cu)
 **********************************************************************/
#ifndef GR_PASS_H
#define GR_PASS_H

struct PassParams
{
    int width, aa, total, chunk, minSamples;
    float threshold;              // 0 = no adaptive stopping
    int r0, nrows;                // segment, in the device's own row numbering
    const int* rowMap;            // own row -> image row
    float* accum;                 // per pixel rgba sums
    float* aov;                   // per pixel render element sums (s.numAov x rgb), or NULL
    float* lumSq;                 // per pixel sum of squared luminance
    int* count;                   // per pixel samples taken
    unsigned char* done;          // per pixel finished flag
    int* activeCounter;           // pixels that took samples in this launch
    int* stillActive;             // pixels not finished after this launch
};

// Pixel (x, row r of the segment) takes its next samples. Scene: RtScene, or that
// of a smaller program (rt1, rt2).
template <class Scene>
__device__ __forceinline__ void grPassPixel(const Scene& s, const PassParams& p, int x, int r)
{
    if (x >= p.width || r >= p.nrows) return;
    int li = p.r0 + r;
    size_t idx = (size_t)li * p.width + x;
    if (p.done[idx]) return;

    int y = p.rowMap[li];
    int n = p.count[idx];
    int e = n + p.chunk < p.total ? n + p.chunk : p.total;
    float* acc = p.accum + idx * 4;
    float a0 = acc[0], a1 = acc[1], a2 = acc[2], a3 = acc[3];
    float sq = p.lumSq[idx];

    float* aovSum = p.aov ? p.aov + idx * (s.numAov * 3) : 0;
    for (int k = n; k < e; k++)
    {
        float sm[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        rtRenderSamples(s, x, y, p.aa, k, k + 1, sm, aovSum);
        a0 += sm[0]; a1 += sm[1]; a2 += sm[2]; a3 += sm[3];
        float l = 0.3f * sm[0] + 0.59f * sm[1] + 0.11f * sm[2];
        sq += l * l;
    }
    atomicAdd(p.activeCounter, 1);
    acc[0] = a0; acc[1] = a1; acc[2] = a2; acc[3] = a3;
    p.lumSq[idx] = sq;
    p.count[idx] = e;

    bool finished = e >= p.total;
    if (!finished && p.threshold > 0.0f && e >= p.minSamples)
    {
        // Standard error of the pixel's mean brightness.
        float inv = 1.0f / e;
        float mean = (0.3f * a0 + 0.59f * a1 + 0.11f * a2) * inv;
        float var = sq * inv - mean * mean;
        float se = sqrtf((var > 0.0f ? var : 0.0f) * inv);
        finished = se <= p.threshold * (mean > 0.05f ? mean : 0.05f);
    }
    if (e >= p.total) p.done[idx] = 1;
    else if (finished) p.done[idx] = 2;           // clean; TileResolve decides
}

#endif
