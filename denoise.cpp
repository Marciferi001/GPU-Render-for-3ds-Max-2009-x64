/**********************************************************************
    denoise.cpp - edge-aware a-trous denoiser (see denoise.h)
 **********************************************************************/
#include <math.h>
#include <string.h>
#include <vector>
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
    case RT_MODEL_VRAY:
        if (m.refrGloss > 0.9f && rtLuminance(m.refrColor) > 0.7f) return 2;
        if (m.reflGloss > 0.9f && rtLuminance(m.reflColor) > 0.7f && !m.fresnel) return 1;
        break;
    }
    return 0;
}

struct GuideTask : RowTask
{
    const RtScene* s;
    DenoiseGuide* g;
    void Row(int y)
    {
        const RtScene& sc = *s;
        for (int x = 0; x < g->w; x++)
        {
            size_t i = (size_t)y * g->w + x;
            RtVec3 o, d;
            rtCameraRay(sc.cam, x + 0.5f, y + 0.5f, o, d);
            float travelled = 0.0f;
            bool found = false;
            RtVec3 N = rtV(0, 0, 0), alb = rtV(1, 1, 1);
            for (int bounce = 0; bounce < 4; bounce++)
            {
                RtHit h;
                if (!rtTrace(sc, o, d, RT_INF, false, h)) break;
                const RtTri& tr = sc.tris[h.tri];
                const RtMaterial* mp = &sc.materials[tr.material];
                if (mp->model == RT_MODEL_BLEND) mp = &sc.materials[mp->blendSub[0]];
                const RtMaterial& m = *mp;
                RtVec3 P = o + d * h.t;
                travelled += h.t;
                RtVec3 Ng = rtNormalize(rtCross(tr.e1, tr.e2));
                if (rtDot(Ng, d) > 0.0f) Ng = -Ng;
                const RtTriShade& sh = sc.shade[h.tri];
                float w = 1.0f - h.u - h.v;
                RtVec3 n = rtNormalize(sh.n0 * w + sh.n1 * h.u + sh.n2 * h.v);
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
                found = true;
                break;
            }
            g->normal[i * 3 + 0] = N.x; g->normal[i * 3 + 1] = N.y; g->normal[i * 3 + 2] = N.z;
            g->depth[i] = found ? travelled : -1.0f;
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
