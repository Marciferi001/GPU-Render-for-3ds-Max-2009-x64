/**********************************************************************
    rtbuild.cpp - BVH construction (binned SAH)
 **********************************************************************/
#include <string.h>
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include "rtbuild.h"

namespace {

// Binary BVH node used while building (converted to RtBVHNode after).
struct BinNode
{
    RtVec3 bmin;
    int    first;
    RtVec3 bmax;
    int    count;
};

struct BuildTri
{
    RtVec3 bmin, bmax, centroid;
};

struct Bin
{
    RtVec3 bmin, bmax;
    int count;
    Bin() : count(0) { bmin = rtV(RT_INF, RT_INF, RT_INF); bmax = rtV(-RT_INF, -RT_INF, -RT_INF); }
};

inline float Area(RtVec3 mn, RtVec3 mx)
{
    RtVec3 e = mx - mn;
    if (e.x < 0.0f || e.y < 0.0f || e.z < 0.0f) return 0.0f;
    return 2.0f * (e.x * e.y + e.y * e.z + e.z * e.x);
}

inline float Axis(RtVec3 v, int a) { return a == 0 ? v.x : (a == 1 ? v.y : v.z); }

const int kBins = 16;
const int kMaxLeaf = 4;

struct Builder
{
    std::vector<BuildTri>&  bt;
    std::vector<int>&       idx;
    std::vector<BinNode>& nodes;

    Builder(std::vector<BuildTri>& b, std::vector<int>& i, std::vector<BinNode>& n)
        : bt(b), idx(i), nodes(n) {}

    void Bounds(int first, int count, RtVec3& bmin, RtVec3& bmax, RtVec3& cmin, RtVec3& cmax)
    {
        bmin = cmin = rtV(RT_INF, RT_INF, RT_INF);
        bmax = cmax = rtV(-RT_INF, -RT_INF, -RT_INF);
        for (int i = first; i < first + count; i++)
        {
            const BuildTri& t = bt[idx[i]];
            bmin = rtVMin(bmin, t.bmin); bmax = rtVMax(bmax, t.bmax);
            cmin = rtVMin(cmin, t.centroid); cmax = rtVMax(cmax, t.centroid);
        }
    }

    // Builds the subtree for idx[first..first+count) into nodes[nodeIndex].
    // Iterative via an explicit work list to avoid deep recursion.
    void Build()
    {
        struct Work { int node, first, count; };
        std::vector<Work> work;
        nodes.clear();
        nodes.reserve(idx.size() * 2 / kMaxLeaf + 2);
        nodes.push_back(BinNode());
        Work w0 = { 0, 0, (int)idx.size() };
        work.push_back(w0);

        while (!work.empty())
        {
            Work w = work.back();
            work.pop_back();

            RtVec3 bmin, bmax, cmin, cmax;
            Bounds(w.first, w.count, bmin, bmax, cmin, cmax);
            BinNode& n = nodes[w.node];
            n.bmin = bmin; n.bmax = bmax;

            int split = -1;
            if (w.count > kMaxLeaf)
                split = FindSplit(w.first, w.count, cmin, cmax, Area(bmin, bmax));

            if (split < 0)
            {
                nodes[w.node].first = w.first;
                nodes[w.node].count = w.count;
                continue;
            }

            int left = (int)nodes.size();
            nodes.push_back(BinNode());
            nodes.push_back(BinNode());
            nodes[w.node].first = left;
            nodes[w.node].count = 0;

            Work wl = { left,     w.first, split - w.first };
            Work wr = { left + 1, split,   w.first + w.count - split };
            work.push_back(wl);
            work.push_back(wr);
        }
    }

    // Returns the partition point, or -1 to make a leaf.
    int FindSplit(int first, int count, RtVec3 cmin, RtVec3 cmax, float parentArea)
    {
        float bestCost = RT_INF;
        int bestAxis = -1, bestBin = -1;

        for (int a = 0; a < 3; a++)
        {
            float lo = Axis(cmin, a), hi = Axis(cmax, a);
            if (hi - lo < 1e-12f) continue;
            float scale = kBins / (hi - lo);

            Bin bins[kBins];
            for (int i = first; i < first + count; i++)
            {
                const BuildTri& t = bt[idx[i]];
                int b = (int)((Axis(t.centroid, a) - lo) * scale);
                if (b >= kBins) b = kBins - 1;
                if (b < 0) b = 0;
                bins[b].count++;
                bins[b].bmin = rtVMin(bins[b].bmin, t.bmin);
                bins[b].bmax = rtVMax(bins[b].bmax, t.bmax);
            }

            float leftArea[kBins - 1];
            int leftCount[kBins - 1];
            RtVec3 mn = rtV(RT_INF, RT_INF, RT_INF), mx = rtV(-RT_INF, -RT_INF, -RT_INF);
            int c = 0;
            for (int i = 0; i < kBins - 1; i++)
            {
                c += bins[i].count;
                if (bins[i].count) { mn = rtVMin(mn, bins[i].bmin); mx = rtVMax(mx, bins[i].bmax); }
                leftArea[i] = Area(mn, mx);
                leftCount[i] = c;
            }
            mn = rtV(RT_INF, RT_INF, RT_INF); mx = rtV(-RT_INF, -RT_INF, -RT_INF);
            c = 0;
            for (int i = kBins - 1; i > 0; i--)
            {
                c += bins[i].count;
                if (bins[i].count) { mn = rtVMin(mn, bins[i].bmin); mx = rtVMax(mx, bins[i].bmax); }
                if (leftCount[i - 1] == 0 || c == 0) continue;
                float cost = leftArea[i - 1] * leftCount[i - 1] + Area(mn, mx) * c;
                if (cost < bestCost) { bestCost = cost; bestAxis = a; bestBin = i; }
            }
        }

        // Leaf if splitting is not cheaper than intersecting everything here.
        if (bestAxis < 0) return count > 64 ? MedianSplit(first, count, cmin, cmax) : -1;
        float leafCost = parentArea * count;
        if (bestCost >= leafCost && count <= 16) return -1;

        float lo = Axis(cmin, bestAxis), hi = Axis(cmax, bestAxis);
        float scale = kBins / (hi - lo);
        int* begin = &idx[0] + first;
        int* end = begin + count;
        std::vector<BuildTri>& b = bt;
        int* mid = std::partition(begin, end, SplitPred(b, bestAxis, lo, scale, bestBin));
        int split = (int)(mid - &idx[0]);
        if (split == first || split == first + count)
            return MedianSplit(first, count, cmin, cmax);
        return split;
    }

    struct SplitPred
    {
        const std::vector<BuildTri>& bt; int axis; float lo, scale; int bin;
        SplitPred(const std::vector<BuildTri>& b, int a, float l, float s, int bn)
            : bt(b), axis(a), lo(l), scale(s), bin(bn) {}
        bool operator()(int i) const
        {
            int b = (int)((Axis(bt[i].centroid, axis) - lo) * scale);
            if (b >= kBins) b = kBins - 1;
            return b < bin;
        }
    };

    struct AxisLess
    {
        const std::vector<BuildTri>& bt; int axis;
        AxisLess(const std::vector<BuildTri>& b, int a) : bt(b), axis(a) {}
        bool operator()(int a, int b) const { return Axis(bt[a].centroid, axis) < Axis(bt[b].centroid, axis); }
    };

    // Fallback for degenerate cases (e.g. many identical centroids).
    int MedianSplit(int first, int count, RtVec3 cmin, RtVec3 cmax)
    {
        RtVec3 e = cmax - cmin;
        int axis = (e.x >= e.y && e.x >= e.z) ? 0 : (e.y >= e.z ? 1 : 2);
        int* begin = &idx[0] + first;
        std::nth_element(begin, begin + count / 2, begin + count, AxisLess(bt, axis));
        return first + count / 2;
    }
};

} // namespace

void RtSceneData::BuildBVH()
{
    nodes.clear();
    const int n = (int)tris.size();
    if (n == 0) return;

    std::vector<BuildTri> bt(n);
    std::vector<int> idx(n);
    RtVec3 smin = rtV(RT_INF, RT_INF, RT_INF), smax = rtV(-RT_INF, -RT_INF, -RT_INF);
    for (int i = 0; i < n; i++)
    {
        const RtTri& t = tris[i];
        RtVec3 v1 = t.v0 + t.e1, v2 = t.v0 + t.e2;
        bt[i].bmin = rtVMin(t.v0, rtVMin(v1, v2));
        bt[i].bmax = rtVMax(t.v0, rtVMax(v1, v2));
        bt[i].centroid = (t.v0 + v1 + v2) * (1.0f / 3.0f);
        smin = rtVMin(smin, bt[i].bmin);
        smax = rtVMax(smax, bt[i].bmax);
        idx[i] = i;
    }

    std::vector<BinNode> bin;
    Builder b(bt, idx, bin);
    b.Build();

    // Convert to nodes that hold both children's bounds.
    nodes.clear();
    if (bin[0].count > 0)
    {
        // Whole scene in one leaf.
        RtBVHNode r;
        r.lmin = bin[0].bmin; r.lmax = bin[0].bmax; r.left = bin[0].first; r.lcount = bin[0].count;
        r.rmin = r.rmax = rtV(0.0f, 0.0f, 0.0f); r.right = -1; r.rcount = 0;
        nodes.push_back(r);
    }
    else
    {
        std::vector<int> newIndex(bin.size(), -1);
        std::vector<int> queue;
        newIndex[0] = 0;
        nodes.resize(1);
        queue.push_back(0);
        for (size_t q = 0; q < queue.size(); q++)
        {
            const BinNode& bn = bin[queue[q]];
            int c[2] = { bn.first, bn.first + 1 };
            int idxs[2], counts[2];
            for (int k = 0; k < 2; k++)
            {
                const BinNode& ch = bin[c[k]];
                if (ch.count > 0)
                {
                    idxs[k] = ch.first;
                    counts[k] = ch.count;
                }
                else
                {
                    newIndex[c[k]] = (int)nodes.size();
                    nodes.push_back(RtBVHNode());
                    queue.push_back(c[k]);
                    idxs[k] = newIndex[c[k]];
                    counts[k] = 0;
                }
            }
            RtBVHNode& out = nodes[newIndex[queue[q]]];
            out.lmin = bin[c[0]].bmin; out.lmax = bin[c[0]].bmax; out.left = idxs[0]; out.lcount = counts[0];
            out.rmin = bin[c[1]].bmin; out.rmax = bin[c[1]].bmax; out.right = idxs[1]; out.rcount = counts[1];
        }
    }

    // Reorder triangle data into BVH leaf order.
    std::vector<RtTri> t2(n);
    std::vector<RtTriShade> s2(n);
    std::vector<RtTriUV> u2(n);
    std::vector<RtTriColor> c2(colors.empty() ? 0 : n);
    for (int i = 0; i < n; i++)
    {
        t2[i] = tris[idx[i]];
        s2[i] = shade[idx[i]];
        u2[i] = uvs[idx[i]];
        if (!colors.empty()) c2[i] = colors[idx[i]];
    }
    tris.swap(t2);
    shade.swap(s2);
    uvs.swap(u2);
    colors.swap(c2);

    float diag = rtLength(smax - smin);
    eps = rtMaxf(diag * 1e-5f, 1e-5f);
}

RtScene RtSceneData::View() const
{
    RtScene s;
    s.tris       = tris.empty() ? 0 : &tris[0];
    s.shade      = shade.empty() ? 0 : &shade[0];
    s.uvs        = uvs.empty() ? 0 : &uvs[0];
    s.colors     = colors.empty() ? 0 : &colors[0];
    s.envMode    = envMode;
    s.envTexels  = envTexels.empty() ? 0 : &envTexels[0];
    s.envW       = envW;
    s.envH       = envH;
    s.envMarginal    = envMarginal.empty() ? 0 : &envMarginal[0];
    s.envConditional = envConditional.empty() ? 0 : &envConditional[0];
    s.envCdfW    = envMarginal.empty() ? 0 : envCdfW;
    s.envCdfH    = envMarginal.empty() ? 0 : envCdfH;
    s.giEnabled  = giEnabled;
    s.giBounces  = giBounces;
    s.skyMult    = skyMult;
    s.skyColor   = skyColor;
    s.lightSamples   = lightSamples;
    s.pathsPerSample = pathsPerSample;
    s.sampleClamp    = sampleClamp;
    s.aaScale    = aaScale;
    s.maxDepth   = maxDepth;
    s.textures   = textures.empty() ? 0 : &textures[0];
    s.texels     = texels.empty() ? 0 : &texels[0];
    s.nodes      = nodes.empty() ? 0 : &nodes[0];
    s.materials  = materials.empty() ? 0 : &materials[0];
    s.lights     = lights.empty() ? 0 : &lights[0];
    s.procOps    = procOps.empty() ? 0 : &procOps[0];
    s.numProcOps = (int)procOps.size();
    s.objects    = objects.empty() ? 0 : &objects[0];
    s.numObjects = (int)objects.size();
    s.emitTris   = emitTris.empty() ? 0 : &emitTris[0];
    s.emitCdf    = emitCdf.empty() ? 0 : &emitCdf[0];
    s.numEmit    = (int)emitTris.size();
    s.emitTotal  = emitTotal;
    s.iesData    = iesData.empty() ? 0 : &iesData[0];
    s.numIesData = (int)iesData.size();
    s.exposure   = exposure;
    s.vignette   = vignette;
    s.numTris    = (int)tris.size();
    s.numNodes   = (int)nodes.size();
    s.numLights  = (int)lights.size();
    s.numMaterials = (int)materials.size();
    s.numTextures  = (int)textures.size();
    s.numTexels    = (int)texels.size();
    s.ambient    = ambient;
    s.background = background;
    s.eps        = eps;
    s.cam        = cam;
    return s;
}

int RtSceneData::AddTexture(const unsigned int* rgba, int width, int height, int flags)
{
    RtTexture tx;
    memset(&tx, 0, sizeof(tx));
    tx.width = width;
    tx.height = height;
    tx.flags = flags;

    // Level 0.
    tx.offset[0] = (int)texels.size();
    texels.insert(texels.end(), rgba, rgba + (size_t)width * height);
    tx.levels = 1;

    // Box-filtered mips down to 1x1.
    int w = width, h = height;
    while ((w > 1 || h > 1) && tx.levels < RT_MAX_MIPS)
    {
        int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
        int src = tx.offset[tx.levels - 1];
        int dst = (int)texels.size();
        texels.resize(texels.size() + (size_t)nw * nh);
        for (int y = 0; y < nh; y++)
        {
            int y0 = y * 2 < h ? y * 2 : h - 1, y1 = y * 2 + 1 < h ? y * 2 + 1 : h - 1;
            for (int x = 0; x < nw; x++)
            {
                int x0 = x * 2 < w ? x * 2 : w - 1, x1 = x * 2 + 1 < w ? x * 2 + 1 : w - 1;
                unsigned int p[4] = { texels[src + y0 * w + x0], texels[src + y0 * w + x1],
                                      texels[src + y1 * w + x0], texels[src + y1 * w + x1] };
                unsigned int out = 0;
                for (int c = 0; c < 4; c++)
                {
                    unsigned int sum = 0;
                    for (int k = 0; k < 4; k++) sum += (p[k] >> (c * 8)) & 255;
                    out |= ((sum + 2) / 4) << (c * 8);
                }
                texels[dst + y * nw + x] = out;
            }
        }
        tx.offset[tx.levels++] = dst;
        w = nw; h = nh;
    }

    textures.push_back(tx);
    return (int)textures.size() - 1;
}

void RtSceneData::BuildSkyCdf()
{
    envMarginal.clear();
    envConditional.clear();
    envCdfW = envCdfH = 0;
    if (envMode != RT_ENV_LATLONG || envW <= 0 || envH <= 0) return;

    // Work on a reduced grid (enough to find the sun and bright sky).
    int w = envW > 512 ? 512 : envW;
    int h = envH > 256 ? 256 : envH;
    const float kPi = 3.14159265358979f;
    std::vector<float> f((size_t)w * h);
    for (int y = 0; y < h; y++)
    {
        float v = 1.0f - (y + 0.5f) / h;
        float cosLat = cosf((v - 0.5f) * kPi);
        int y0 = y * envH / h, y1 = (y + 1) * envH / h;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < w; x++)
        {
            int x0 = x * envW / w, x1 = (x + 1) * envW / w;
            if (x1 <= x0) x1 = x0 + 1;
            float sum = 0.0f;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++)
                {
                    const float* p = &envTexels[((size_t)yy * envW + xx) * 3];
                    sum += 0.3f * p[0] + 0.59f * p[1] + 0.11f * p[2];
                }
            float lum = sum / ((y1 - y0) * (x1 - x0));
            // Small floor so dark areas can still be sampled.
            f[(size_t)y * w + x] = (lum + 1e-4f) * cosLat;
        }
    }

    envConditional.resize((size_t)h * (w + 1));
    std::vector<float> rowSum(h);
    for (int y = 0; y < h; y++)
    {
        float* cdf = &envConditional[(size_t)y * (w + 1)];
        cdf[0] = 0.0f;
        for (int x = 0; x < w; x++) cdf[x + 1] = cdf[x] + f[(size_t)y * w + x];
        rowSum[y] = cdf[w];
        if (cdf[w] > 0.0f)
            for (int x = 1; x <= w; x++) cdf[x] /= cdf[w];
        else
            for (int x = 1; x <= w; x++) cdf[x] = (float)x / w;
    }
    envMarginal.resize(h + 1);
    envMarginal[0] = 0.0f;
    for (int y = 0; y < h; y++) envMarginal[y + 1] = envMarginal[y] + rowSum[y];
    float total = envMarginal[h];
    if (total <= 0.0f) { envMarginal.clear(); envConditional.clear(); return; }
    for (int y = 1; y <= h; y++) envMarginal[y] /= total;
    envCdfW = w;
    envCdfH = h;
}

//---------------------------------------------------------------------
// Texture memory
//---------------------------------------------------------------------
int RtSceneData::LimitTextures(int maxSize, size_t maxTexels, std::vector<std::string>* log)
{
    const int n = (int)textures.size();
    if (n == 0) return 0;
    std::vector<int> skip(n, 0);

    // Size of level 'l' of texture i.
    struct Lv
    {
        static int W(const RtTexture& t, int l) { int w = t.width >> l; return w < 1 ? 1 : w; }
        static int H(const RtTexture& t, int l) { int h = t.height >> l; return h < 1 ? 1 : h; }
        static size_t Texels(const RtTexture& t, int from)
        {
            size_t s = 0;
            for (int l = from; l < t.levels; l++) s += (size_t)W(t, l) * H(t, l);
            return s;
        }
    };

    // 1. The size limit.
    if (maxSize > 0)
        for (int i = 0; i < n; i++)
            while (skip[i] < textures[i].levels - 1 &&
                   (Lv::W(textures[i], skip[i]) > maxSize || Lv::H(textures[i], skip[i]) > maxSize))
                skip[i]++;

    // 2. The memory budget: halve the largest texture until it all fits.
    if (maxTexels > 0)
    {
        for (;;)
        {
            size_t total = 0;
            int biggest = -1;
            size_t bigSize = 0;
            for (int i = 0; i < n; i++)
            {
                size_t t = Lv::Texels(textures[i], skip[i]);
                total += t;
                if (skip[i] < textures[i].levels - 1 && t > bigSize) { bigSize = t; biggest = i; }
            }
            if (total <= maxTexels || biggest < 0 || bigSize <= 64 * 64) break;
            skip[biggest]++;
        }
    }

    int shrunk = 0;
    for (int i = 0; i < n; i++) if (skip[i] > 0) shrunk++;
    if (shrunk == 0) return 0;

    // Rebuild the texel array without the dropped levels.
    std::vector<unsigned int> out;
    size_t keep = 0;
    for (int i = 0; i < n; i++) keep += Lv::Texels(textures[i], skip[i]);
    out.reserve(keep);
    for (int i = 0; i < n; i++)
    {
        RtTexture& t = textures[i];
        int k = skip[i];
        if (k > 0 && log)
        {
            char buf[160];
            sprintf(buf, "texture %d: %d x %d -> %d x %d", i, t.width, t.height, Lv::W(t, k), Lv::H(t, k));
            log->push_back(buf);
        }
        RtTexture nt = t;
        nt.width = Lv::W(t, k);
        nt.height = Lv::H(t, k);
        nt.levels = t.levels - k;
        for (int l = 0; l < nt.levels; l++)
        {
            size_t cnt = (size_t)Lv::W(t, l + k) * Lv::H(t, l + k);
            nt.offset[l] = (int)out.size();
            out.insert(out.end(), texels.begin() + t.offset[l + k], texels.begin() + t.offset[l + k] + cnt);
        }
        for (int l = nt.levels; l < RT_MAX_MIPS; l++) nt.offset[l] = 0;
        t = nt;
    }
    texels.swap(out);
    return shrunk;
}

size_t RtSceneData::GpuBytes() const
{
    size_t b = 0;
    b += tris.size() * (sizeof(RtTri) + sizeof(RtTriShade));
    b += uvs.size() * sizeof(RtTriUV) + colors.size() * sizeof(RtTriColor);
    b += nodes.size() * sizeof(RtBVHNode);
    b += materials.size() * sizeof(RtMaterial) + lights.size() * sizeof(RtLight);
    b += procOps.size() * sizeof(RtProcOp) + objects.size() * sizeof(RtObject);
    b += (emitCdf.size() + iesData.size()) * sizeof(float) + emitTris.size() * sizeof(int);
    b += textures.size() * sizeof(RtTexture) + texels.size() * sizeof(unsigned int);
    b += envTexels.size() * sizeof(float);
    b += (envMarginal.size() + envConditional.size()) * sizeof(float);
    return b;
}

//---------------------------------------------------------------------
// Glowing triangles
//---------------------------------------------------------------------
void RtSceneData::BuildEmitters()
{
    emitTris.clear();
    emitCdf.clear();
    emitTotal = 0.0f;
    std::vector<float> w;
    for (size_t i = 0; i < tris.size(); i++)
    {
        const RtMaterial& m = materials[tris[i].material];
        if (m.model == RT_MODEL_BLEND) continue;
        float level = rtEmitLevel(m);
        if (level <= 0.0f) continue;
        float area = 0.5f * rtLength(rtCross(tris[i].e1, tris[i].e2));
        if (area <= 0.0f) continue;
        emitTris.push_back((int)i);
        w.push_back(area * level);
    }
    if (emitTris.empty()) return;
    // The sampling pdf uses level / emitTotal per unit area, so emitTotal
    // is the sum of area x level (triangle picked with area x level).
    double sum = 0.0;
    for (size_t i = 0; i < w.size(); i++) sum += w[i];
    emitCdf.resize(w.size() + 1);
    emitCdf[0] = 0.0f;
    double acc = 0.0;
    for (size_t i = 0; i < w.size(); i++) { acc += w[i]; emitCdf[i + 1] = (float)(acc / sum); }
    emitCdf[w.size()] = 1.0f;
    emitTotal = (float)sum;
}
