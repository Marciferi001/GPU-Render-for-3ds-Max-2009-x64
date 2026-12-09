/**********************************************************************
    denoise.cpp - edge-aware a-trous denoiser (see denoise.h)
 **********************************************************************/
#include <math.h>
#include <string.h>
#include <vector>
#include <algorithm>
#include "denoise.h"

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#endif

//---------------------------------------------------------------------
// Parallel loop over rows
//---------------------------------------------------------------------
struct RowTask
{
    virtual ~RowTask() {}
    virtual void Row(int y) = 0;
};

#ifdef _WIN32
struct RowJob { RowTask* task; int rows; volatile LONG next; };
static unsigned __stdcall RowWorker(void* arg)
{
    RowJob& j = *static_cast<RowJob*>(arg);
    for (;;)
    {
        LONG y = InterlockedIncrement(&j.next) - 1;
        if (y >= j.rows) break;
        j.task->Row((int)y);
    }
    return 0;
}
#endif

static void ParallelRows(RowTask& task, int rows)
{
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors;
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    RowJob job;
    job.task = &task; job.rows = rows; job.next = 0;
    std::vector<HANDLE> th;
    for (int i = 0; i < n; i++)
    {
        HANDLE h = (HANDLE)_beginthreadex(NULL, 0, RowWorker, &job, 0, NULL);
        if (h) th.push_back(h);
    }
    if (th.empty()) { for (int y = 0; y < rows; y++) task.Row(y); return; }
    WaitForMultipleObjects((DWORD)th.size(), &th[0], TRUE, INFINITE);
    for (size_t i = 0; i < th.size(); i++) CloseHandle(th[i]);
#else
    for (int y = 0; y < rows; y++) task.Row(y);
#endif
}

//---------------------------------------------------------------------
// Guide images
//---------------------------------------------------------------------
// Is this surface a near-perfect mirror or clear glass? Then the guide
// should describe what is seen through it.
static int SpecularKind(const RtMaterial& m)
{
    // 0 = no, 1 = mirror (reflect), 2 = clear (pass through)
    switch (m.model)
    {
    case RT_MODEL_STANDARD:
        if (m.refractAmt > 0.7f) return 2;
        if (m.reflectAmt > 0.7f) return 1;
        break;
    case RT_MODEL_PBR:
        if (m.roughness < 0.15f && m.transmission > 0.7f && m.metallic < 0.5f) return 2;
        if (m.roughness < 0.15f && m.metallic > 0.8f) return 1;
        break;
    }
    return 0;
}

// What one guide ray sees: the first surface that is not a mirror or
// clear glass (its normal, distance and texture colour).
static bool GuideSample(const RtScene& sc, RtVec3 o, RtVec3 d, RtVec3& N, float& travelled, RtVec3& alb,
                        float time)
{
    travelled = 0.0f;
    N = rtV(0, 0, 0); alb = rtV(1, 1, 1);
    for (int bounce = 0; bounce < 4; bounce++)
    {
        RtHit h;
        if (!rtTrace(sc, o, d, RT_INF, false, h, time)) return false;
        const RtTri& tr = sc.tris[h.tri];
        const RtMaterial& m = sc.materials[tr.material];
        RtVec3 P = o + d * h.t;
        travelled += h.t;
        RtVec3 e1, e2, n0, n1, n2;
        int obj;
        rtHitGeometry(sc, h, e1, e2, n0, n1, n2, obj);
        RtVec3 Ng = rtNormalize(rtCross(e1, e2));
        if (rtDot(Ng, d) > 0.0f) Ng = -Ng;
        float w = 1.0f - h.u - h.v;
        RtVec3 n = rtNormalize(n0 * w + n1 * h.u + n2 * h.v);
        if (rtDot(n, Ng) < 0.0f) n = -n;
        RtSurface sf;
        rtMakeSurface(sc, h, d, Ng, 0.0f, sf);
        sf.P = P; sf.N = n; sf.V = -d;
        n = rtBumpNormal(sc, m, sf, n);
        if (rtSlotOn(m.normalMap)) n = rtNormalMapN(sc, m, sf, n);

        int kind = bounce < 3 ? SpecularKind(m) : 0;
        if (kind == 1)
        {
            d = d - n * (2.0f * rtDot(d, n));
            o = P + Ng * sc.eps;
            continue;
        }
        if (kind == 2)
        {
            o = P - Ng * sc.eps;     // straight on: good enough for a guide
            continue;
        }
        N = n;
        RtVec3 base = rtDiffuseColor(sc, m, sf);
        if (m.model == RT_MODEL_PBR) base = base * (1.0f - rtClamp01(m.metallic));
        // Very dark albedo: don't divide by it (noise would blow up).
        alb = rtLuminance(base) > 0.03f ? base : rtV(1, 1, 1);
        return true;
    }
    return false;
}

struct GuideTask : RowTask
{
    const RtScene* s;
    DenoiseGuide* g;
    void Row(int y)
    {
        const RtScene& sc = *s;
        // With depth of field or motion blur, average several points on
        // the lens / times in the shutter so the guide is as blurred as the
        // image (else blurred edges stay sharp).
        const int lensSamples = (sc.cam.lensRadius > 0.0f || sc.motionBlur) ? 8 : 1;
        for (int x = 0; x < g->w; x++)
        {
            size_t i = (size_t)y * g->w + x;
            RtVec3 Nsum = rtV(0, 0, 0), albSum = rtV(0, 0, 0);
            float depthSum = 0.0f;
            int hits = 0;
            unsigned int rng = rtHash((unsigned int)(y * 65537 + x) ^ 0x51ed270bu);
            for (int k = 0; k < lensSamples; k++)
            {
                float lu = 0.5f, lv = 0.5f, time = 0.5f;
                if (lensSamples > 1) { lu = (k + rtRand(rng)) / lensSamples; lv = rtRand(rng); }
                if (sc.motionBlur) time = (k + rtRand(rng)) / lensSamples;
                RtVec3 o, d, N, alb;
                float travelled;
                rtCameraRay(sc.cam, x + 0.5f, y + 0.5f, o, d, lu, lv, time);
                if (GuideSample(sc, o, d, N, travelled, alb, time))
                {
                    Nsum = Nsum + N; albSum = albSum + alb; depthSum += travelled; hits++;
                }
            }
            RtVec3 N = rtV(0, 0, 0), alb = rtV(1, 1, 1);
            if (hits > 0)
            {
                float l = rtLength(Nsum);
                N = l > 1e-6f ? Nsum * (1.0f / l) : rtV(0, 0, 0);
                alb = albSum * (1.0f / hits);
            }
            g->normal[i * 3 + 0] = N.x; g->normal[i * 3 + 1] = N.y; g->normal[i * 3 + 2] = N.z;
            g->depth[i] = hits > 0 ? depthSum / hits : -1.0f;
            g->albedo[i * 3 + 0] = rtMaxf(alb.x, 0.02f);
            g->albedo[i * 3 + 1] = rtMaxf(alb.y, 0.02f);
            g->albedo[i * 3 + 2] = rtMaxf(alb.z, 0.02f);
        }
    }
};

void DenoiseComputeGuide(const RtScene& s, int width, int height, DenoiseGuide& g)
{
    g.w = width; g.h = height;
    size_t n = (size_t)width * height;
    g.normal.assign(n * 3, 0.0f);
    g.depth.assign(n, -1.0f);
    g.albedo.assign(n * 3, 1.0f);
    GuideTask t;
    t.s = &s; t.g = &g;
    ParallelRows(t, height);
}

//---------------------------------------------------------------------
// A-trous filter
//---------------------------------------------------------------------
static inline float Lum(const float* c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

// Local variance of brightness in a 3x3 window (the noise estimate).
struct VarTask : RowTask
{
    const float* col; float* var; int w, h;
    void Row(int y)
    {
        for (int x = 0; x < w; x++)
        {
            float s = 0.0f, s2 = 0.0f; int n = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                {
                    int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    float l = Lum(&col[((size_t)yy * w + xx) * 3]);
                    s += l; s2 += l * l; n++;
                }
            float m = s / n;
            var[(size_t)y * w + x] = s2 / n - m * m > 0.0f ? s2 / n - m * m : 0.0f;
        }
    }
};

struct AtrousTask : RowTask
{
    const float* in; float* out;
    const float* varIn; float* varOut;
    const DenoiseGuide* g;
    const float* dgrad;      // depth change per pixel
    int step;
    void Row(int y)
    {
        static const float k[5] = { 1.0f / 16, 1.0f / 4, 3.0f / 8, 1.0f / 4, 1.0f / 16 };
        const int w = g->w, h = g->h;
        const float sigmaL = 4.0f, sigmaZ = 1.0f;     // normal weight: (N.N')^64
        float distTab[25];
        for (int jj = 0; jj < 5; jj++)
            for (int ii = 0; ii < 5; ii++)
                distTab[ii * 5 + jj] = sqrtf((float)((ii - 2) * (ii - 2) + (jj - 2) * (jj - 2)));
        for (int x = 0; x < w; x++)
        {
            size_t p = (size_t)y * w + x;
            float zp = g->depth[p];
            const float* np = &g->normal[p * 3];
            const float* ap = &g->albedo[p * 3];
            float lp = Lum(&in[p * 3]);

            // Noise level around p (variance blurred a little first).
            float vsum = 0.0f, vw = 0.0f;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                {
                    int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    float kk = (dx == 0 ? 0.5f : 0.25f) * (dy == 0 ? 0.5f : 0.25f);
                    vsum += varIn[(size_t)yy * w + xx] * kk; vw += kk;
                }
            float sd = sqrtf(vsum / vw);
            float lumScale = 1.0f / (sigmaL * sd + 1e-4f);

            float sum[3] = { 0, 0, 0 }, wsum = 0.0f, var = 0.0f;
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
                        float zq = g->depth[q];
                        if ((zp < 0.0f) != (zq < 0.0f)) continue;           // surface vs background
                        // All edge-stopping terms as one exponent (one expf per tap).
                        float e = fabsf(lp - Lum(&in[q * 3])) * lumScale;
                        if (zp >= 0.0f)
                        {
                            const float* nq = &g->normal[q * 3];
                            float nd = np[0] * nq[0] + np[1] * nq[1] + np[2] * nq[2];
                            if (nd <= 0.0f) continue;
                            // nd^64 by squaring
                            nd *= nd; nd *= nd; nd *= nd; nd *= nd; nd *= nd; nd *= nd;
                            wgt *= nd;
                            e += fabsf(zp - zq) / (sigmaZ * dgrad[p] * distTab[(i + 2) * 5 + (j + 2)] * step + 1e-3f * zp + 1e-6f);
                            const float* aq = &g->albedo[q * 3];
                            float da = fabsf(ap[0] - aq[0]) + fabsf(ap[1] - aq[1]) + fabsf(ap[2] - aq[2]);
                            e += da * da * 20.0f;
                        }
                        if (e > 30.0f) continue;
                        wgt *= expf(-e);
                    }
                    sum[0] += in[q * 3 + 0] * wgt;
                    sum[1] += in[q * 3 + 1] * wgt;
                    sum[2] += in[q * 3 + 2] * wgt;
                    var += varIn[q] * wgt * wgt;
                    wsum += wgt;
                }
            }
            if (wsum <= 0.0f) wsum = 1.0f;
            out[p * 3 + 0] = sum[0] / wsum;
            out[p * 3 + 1] = sum[1] / wsum;
            out[p * 3 + 2] = sum[2] / wsum;
            varOut[p] = var / (wsum * wsum);
        }
    }
};

struct GradTask : RowTask
{
    const DenoiseGuide* g; float* grad;
    void Row(int y)
    {
        const int w = g->w, h = g->h;
        for (int x = 0; x < w; x++)
        {
            size_t p = (size_t)y * w + x;
            float z = g->depth[p], m = 0.0f;
            if (z >= 0.0f)
            {
                const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
                for (int k = 0; k < 4; k++)
                {
                    int xx = x + dx[k], yy = y + dy[k];
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    float zq = g->depth[(size_t)yy * w + xx];
                    if (zq < 0.0f) continue;
                    float d = fabsf(zq - z);
                    if (d > m && d < 0.1f * z) m = d;      // ignore jumps to other objects
                }
            }
            grad[p] = m;
        }
    }
};

void DenoiseImage(float* rgba, const DenoiseGuide& g, float strength)
{
    if (strength <= 0.0f) return;
    if (strength > 1.0f) strength = 1.0f;
    const int w = g.w, h = g.h;
    const size_t n = (size_t)w * h;

    // Illumination = colour / albedo.
    std::vector<float> a(n * 3), b(n * 3), va(n), vb(n), grad(n);
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++)
            a[i * 3 + c] = rgba[i * 4 + c] / g.albedo[i * 3 + c];

    GradTask gt; gt.g = &g; gt.grad = &grad[0];
    ParallelRows(gt, h);
    VarTask vt; vt.col = &a[0]; vt.var = &va[0]; vt.w = w; vt.h = h;
    ParallelRows(vt, h);

    float* in = &a[0]; float* out = &b[0];
    float* vin = &va[0]; float* vout = &vb[0];
    for (int it = 0; it < 5; it++)
    {
        AtrousTask t;
        t.in = in; t.out = out; t.varIn = vin; t.varOut = vout;
        t.g = &g; t.dgrad = &grad[0]; t.step = 1 << it;
        ParallelRows(t, h);
        float* tmp = in; in = out; out = tmp;
        tmp = vin; vin = vout; vout = tmp;
    }

    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++)
        {
            float f = in[i * 3 + c] * g.albedo[i * 3 + c];
            rgba[i * 4 + c] = rgba[i * 4 + c] * (1.0f - strength) + f * strength;
        }
}

//---------------------------------------------------------------------
// Render element pass
//---------------------------------------------------------------------
static bool ElementHit(const RtScene& sc, RtVec3 o, RtVec3 d, float& t, int& tag, int& mtl, RtVec3& alb)
{
    float travelled = 0.0f;
    for (int layer = 0; layer < 16; layer++)
    {
        RtHit h;
        if (!rtTrace(sc, o, d, RT_INF, false, h)) return false;
        const RtTri& tr = sc.tris[h.tri];
        const RtMaterial& m = sc.materials[tr.material];
        RtVec3 P = o + d * h.t;
        RtVec3 e1, e2, n0, n1, n2;
        int obj;
        rtHitGeometry(sc, h, e1, e2, n0, n1, n2, obj);
        RtVec3 Ng = rtNormalize(rtCross(e1, e2));
        if (rtDot(Ng, d) > 0.0f) Ng = -Ng;
        float w = 1.0f - h.u - h.v;
        RtVec3 n = rtNormalize(n0 * w + n1 * h.u + n2 * h.v);
        if (rtDot(n, Ng) < 0.0f) n = -n;
        RtSurface sf;
        rtMakeSurface(sc, h, d, Ng, 0.0f, sf);
        sf.P = P; sf.N = n; sf.V = -d;
        if (rtOpacity(sc, m, sf) < 0.5f)
        {
            travelled += h.t;
            o = P - Ng * sc.eps;
            continue;
        }
        t = travelled + h.t;
        tag = h.inst >= 0 ? sc.instances[h.inst].tag : sc.shade[h.tri].tag;
        mtl = tr.material;
        RtVec3 base = rtDiffuseColor(sc, m, sf);
        if (m.model == RT_MODEL_PBR)
            base = base * ((1.0f - rtClamp01(m.metallic)) * (1.0f - rtClamp01(m.transmission)));
        alb = base;
        return true;
    }
    return false;
}

struct ElementTask : RowTask
{
    const RtScene* s;
    ElementPass* e;
    int aa;
    void Row(int y)
    {
        const RtScene& sc = *s;
        RtVec3 view = -sc.cam.row2;          // Max cameras look down their -Z axis
        for (int x = 0; x < e->w; x++)
        {
            size_t i = (size_t)y * e->w + x;
            RtVec3 o, d, alb;
            float t;
            int tag, mtl;
            rtCameraRay(sc.cam, x + 0.5f, y + 0.5f, o, d);
            if (ElementHit(sc, o, d, t, tag, mtl, alb))
            {
                e->z[i] = t * rtDot(d, view);
                e->tag[i] = tag;
                e->mtl[i] = mtl;
            }
            RtVec3 sum = rtV(0.0f, 0.0f, 0.0f);
            int hits = 0;
            for (int j = 0; j < aa; j++)
                for (int k = 0; k < aa; k++)
                {
                    rtCameraRay(sc.cam, x + (k + 0.5f) / aa, y + (j + 0.5f) / aa, o, d);
                    if (ElementHit(sc, o, d, t, tag, mtl, alb)) { sum = sum + alb; hits++; }
                }
            float inv = 1.0f / (aa * aa);
            e->albedo[i * 3 + 0] = sum.x * inv; e->albedo[i * 3 + 1] = sum.y * inv; e->albedo[i * 3 + 2] = sum.z * inv;
            e->cover[i] = hits * inv;
        }
    }
};

void ComputeElementPass(const RtScene& s, int width, int height, int aa, ElementPass& e)
{
    e.w = width; e.h = height;
    size_t n = (size_t)width * height;
    e.z.assign(n, -1.0f);
    e.tag.assign(n, -1);
    e.mtl.assign(n, -1);
    e.albedo.assign(n * 3, 0.0f);
    e.cover.assign(n, 0.0f);
    ElementTask t;
    t.s = &s; t.e = &e; t.aa = aa < 1 ? 1 : (aa > 4 ? 4 : aa);
    ParallelRows(t, height);
}

//---------------------------------------------------------------------
// Temporal filter (animation)
//---------------------------------------------------------------------
// The camera at mid-shutter (as the guide's centre rays see it).
static void CamMid(const RtCamera& c, RtVec3& r0, RtVec3& r1, RtVec3& r2, RtVec3& tr)
{
    r0 = c.row0; r1 = c.row1; r2 = c.row2; tr = c.trans;
    if (c.moving)
    {
        r0 = rtNormalize(r0 + (c.row0b - r0) * 0.5f);
        r1 = rtNormalize(r1 + (c.row1b - r1) * 0.5f);
        r2 = rtNormalize(r2 + (c.row2b - r2) * 0.5f);
        tr = tr + (c.transb - tr) * 0.5f;
    }
}

// Box sum of radius r over a w x h image of 3 floats per pixel (rows,
// then columns; running sums in double so large frames stay exact).
static void BoxSum3(std::vector<float>& v, int w, int h, int r)
{
    std::vector<float> t(v.size());
    for (int y = 0; y < h; y++)
        for (int k = 0; k < 3; k++)
        {
            double s = 0.0;
            for (int x = 0; x <= r && x < w; x++) s += v[((size_t)y * w + x) * 3 + k];
            for (int x = 0; x < w; x++)
            {
                t[((size_t)y * w + x) * 3 + k] = (float)s;
                if (x + r + 1 < w) s += v[((size_t)y * w + x + r + 1) * 3 + k];
                if (x - r >= 0) s -= v[((size_t)y * w + x - r) * 3 + k];
            }
        }
    for (int x = 0; x < w; x++)
        for (int k = 0; k < 3; k++)
        {
            double s = 0.0;
            for (int y = 0; y <= r && y < h; y++) s += t[((size_t)y * w + x) * 3 + k];
            for (int y = 0; y < h; y++)
            {
                v[((size_t)y * w + x) * 3 + k] = (float)s;
                if (y + r + 1 < h) s += t[((size_t)(y + r + 1) * w + x) * 3 + k];
                if (y - r >= 0) s -= t[((size_t)(y - r) * w + x) * 3 + k];
            }
        }
}

int TemporalFilter(float* rgba, const DenoiseGuide& g, const RtCamera& cam, TemporalHistory& hist)
{
    const int w = g.w, h = g.h;
    const size_t n = (size_t)w * h;
    const float kHistory = 0.6f;       // weight of the previous frames (more lags, gains little)
    int reused = 0, outside = 0, badDepth = 0, badNormal = 0;
    if (hist.w == w && hist.h == h && hist.cam.ortho == cam.ortho)
    {
        RtVec3 p0, p1, p2, pt;
        CamMid(hist.cam, p0, p1, p2, pt);
        std::vector<float> out(rgba, rgba + n * 4);
        // Pass 1 finds each pixel's previous-frame pixel (-1: none); pass 2
        // blends, with the history scaled by how much the light changed
        // around the pixel (15 x 15 neighbourhood: time of day, a dimming
        // lamp): otherwise the previous frame's light drags the image behind.
        std::vector<int> prev(n, -1);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                size_t i = (size_t)y * w + x;
                float d = g.depth[i];
                if (d <= 0.0f) continue;
                RtVec3 o, dir;
                rtCameraRay(cam, x + 0.5f, y + 0.5f, o, dir);
                RtVec3 P = o + dir * d;
                // Into the previous camera.
                RtVec3 q = P - pt;
                RtVec3 c = rtV(rtDot(q, p0), rtDot(q, p1), rtDot(q, p2));
                float sx, sy;
                if (hist.cam.ortho) { sx = hist.cam.cx + hist.cam.xscale * c.x; sy = hist.cam.cy + hist.cam.yscale * c.y; }
                else
                {
                    if (c.z >= -1e-6f) { outside++; continue; }
                    sx = hist.cam.cx + hist.cam.xscale * c.x / c.z;
                    sy = hist.cam.cy + hist.cam.yscale * c.y / c.z;
                }
                int px = (int)floorf(sx), py = (int)floorf(sy);
                if (px < 0 || py < 0 || px >= w || py >= h) { outside++; continue; }
                size_t j = (size_t)py * w + px;
                // Same surface? Depth along the previous ray, and the normal.
                float pd = hist.depth[j];
                float expect = hist.cam.ortho ? -c.z : rtLength(q);
                if (pd <= 0.0f || fabsf(pd - expect) > 0.02f * expect + 1e-4f) { badDepth++; continue; }
                RtVec3 nc = rtV(g.normal[i * 3], g.normal[i * 3 + 1], g.normal[i * 3 + 2]);
                RtVec3 np = rtV(hist.normal[j * 3], hist.normal[j * 3 + 1], hist.normal[j * 3 + 2]);
                if (rtDot(nc, np) < 0.9f) { badNormal++; continue; }
                prev[i] = (int)j;
            }
        // Current and previous light summed over each pixel's neighbourhood
        // (matched pixels only), per channel.
        const int R = 7;
        std::vector<float> sumN(n * 3, 0.0f), sumH(n * 3, 0.0f);
        for (size_t i = 0; i < n; i++)
            if (prev[i] >= 0)
                for (int k = 0; k < 3; k++) { sumN[i * 3 + k] = rgba[i * 4 + k]; sumH[i * 3 + k] = hist.rgba[(size_t)prev[i] * 4 + k]; }
        BoxSum3(sumN, w, h, R);
        BoxSum3(sumH, w, h, R);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                size_t i = (size_t)y * w + x;
                if (prev[i] < 0) continue;
                size_t j = (size_t)prev[i];
                // Local light change per channel; over 2x (or from black):
                // this pixel starts afresh.
                float scale[3];
                bool fresh = false;
                for (int k = 0; k < 3; k++)
                {
                    double sn = sumN[i * 3 + k], sh = sumH[i * 3 + k];
                    if (sh <= 1e-9 && sn <= 1e-9) { scale[k] = 1.0f; continue; }
                    if (sh <= 1e-9) { fresh = true; break; }
                    scale[k] = (float)(sn / sh);
                    if (scale[k] > 2.0f || scale[k] < 0.5f) { fresh = true; break; }
                }
                if (fresh) continue;
                // Clamp the history to the colours around the pixel now.
                float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++)
                    {
                        int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        const float* v = rgba + ((size_t)yy * w + xx) * 4;
                        for (int k = 0; k < 3; k++) { lo[k] = rtMinf(lo[k], v[k]); hi[k] = rtMaxf(hi[k], v[k]); }
                    }
                const float* hv = &hist.rgba[j * 4];
                const float* cv = rgba + i * 4;
                float hc[3];
                for (int k = 0; k < 3; k++)
                {
                    float m = (hi[k] - lo[k]) + 0.05f * rtMaxf(hi[k], 0.0f);   // clamp range, widened
                    hc[k] = rtMinf(rtMaxf(hv[k] * scale[k], lo[k] - m), hi[k] + m);
                }
                // Trust the history less the more it differs from the pixel
                // now (none past 30%): a shadow or edge that moved leaves no
                // ghost, which the neighbourhood clamp alone lets through.
                float lh = hc[0] + hc[1] + hc[2], lc = cv[0] + cv[1] + cv[2];
                float dif = fabsf(lh - lc) / rtMaxf(rtMaxf(lh, lc), 1e-6f);
                float wgt = kHistory * rtMaxf(0.0f, 1.0f - dif / 0.3f);
                for (int k = 0; k < 3; k++)
                    out[i * 4 + k] = cv[k] * (1.0f - wgt) + hc[k] * wgt;
                reused++;
            }
        std::copy(out.begin(), out.end(), rgba);
    }
    hist.outside = outside; hist.badDepth = badDepth; hist.badNormal = badNormal;
    hist.w = w; hist.h = h; hist.cam = cam;
    hist.rgba.assign(rgba, rgba + n * 4);
    hist.depth = g.depth;
    hist.normal = g.normal;
    return reused;
}
