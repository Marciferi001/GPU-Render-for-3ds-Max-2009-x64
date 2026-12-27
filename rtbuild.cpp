/**********************************************************************
    rtbuild.cpp - scene data: BVH construction (binned SAH with spatial
    splits), textures (mips, block compression), sampling tables
 **********************************************************************/
#include <string.h>
#include <algorithm>
#include <map>
#include <math.h>
#include <stdio.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#endif
#include <stdlib.h>
#include "rtbuild.h"
#ifndef _WIN32
#include <thread>
#include <mutex>
#endif

// Runs independent jobs on all CPU cores (largest first is the caller's job).
struct ParallelJob { virtual void Run() = 0; virtual ~ParallelJob() {} };
#ifdef _WIN32
struct ParallelPool { std::vector<ParallelJob*>* jobs; volatile LONG next; };
static unsigned __stdcall ParallelWorker(void* arg)
{
    ParallelPool& p = *static_cast<ParallelPool*>(arg);
    for (;;)
    {
        LONG i = InterlockedIncrement(&p.next) - 1;
        if (i >= (LONG)p.jobs->size()) break;
        (*p.jobs)[i]->Run();
    }
    return 0;
}
#endif
static void RunParallel(std::vector<ParallelJob*>& jobs)
{
    if (jobs.empty()) return;
#ifdef _WIN32
    ParallelPool pool;
    pool.jobs = &jobs; pool.next = 0;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int nt = (int)si.dwNumberOfProcessors;
    if (nt > (int)jobs.size()) nt = (int)jobs.size();
    if (nt > 64) nt = 64;
    std::vector<HANDLE> th;
    for (int i = 0; i < nt; i++)
    {
        HANDLE h = (HANDLE)_beginthreadex(NULL, 0, ParallelWorker, &pool, 0, NULL);
        if (h) th.push_back(h);
    }
    if (th.empty()) ParallelWorker(&pool);
    else
    {
        WaitForMultipleObjects((DWORD)th.size(), &th[0], TRUE, INFINITE);
        for (size_t i = 0; i < th.size(); i++) CloseHandle(th[i]);
    }
#else
    std::vector<std::thread> th;
    size_t next = 0;
    std::mutex* m = new std::mutex;
    unsigned nt = std::thread::hardware_concurrency();
    if (nt < 1) nt = 1;
    for (unsigned i = 0; i < nt && i < jobs.size(); i++)
        th.push_back(std::thread([&]() { for (;;) { size_t k; { std::lock_guard<std::mutex> l(*m); k = next++; }
                                                    if (k >= jobs.size()) break; jobs[k]->Run(); } }));
    for (size_t i = 0; i < th.size(); i++) th[i].join();
    delete m;
#endif
}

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

// Builds a BVH over items (triangles or instances) given by their boxes,
// appends its nodes to 'out' and returns the root's index. Leaves refer to
// items as itemBase + position in idx (idx gives the new item order).
// Converts a built binary tree to RtBVHNodes (each holding both children's
// bounds), appended to 'out'; leaves refer to itemBase + first. Children
// are laid out depth first, next to their parent, for cache locality.
static int ConvertTree(const std::vector<BinNode>& bin, std::vector<RtBVHNode>& out, int itemBase)
{
    int base = (int)out.size();
    if (bin[0].count > 0)
    {
        // Everything in one leaf.
        RtBVHNode r;
        r.lmin = bin[0].bmin; r.lmax = bin[0].bmax; r.left = itemBase + bin[0].first; r.lcount = bin[0].count;
        r.rmin = r.rmax = rtV(0.0f, 0.0f, 0.0f); r.right = -1; r.rcount = 0;
        out.push_back(r);
        return base;
    }
    std::vector<int> newIndex(bin.size(), -1);
    std::vector<int> stack;
    newIndex[0] = base;
    out.push_back(RtBVHNode());
    stack.push_back(0);
    while (!stack.empty())
    {
        int cur = stack.back();
        stack.pop_back();
        const BinNode& bn = bin[cur];
        int interior[2] = { -1, -1 };
        int c[2] = { bn.first, bn.first + 1 };
        int idxs[2], counts[2];
        for (int k = 0; k < 2; k++)
        {
            const BinNode& ch = bin[c[k]];
            if (ch.count > 0)
            {
                idxs[k] = itemBase + ch.first;
                counts[k] = ch.count;
            }
            else
            {
                newIndex[c[k]] = (int)out.size();
                out.push_back(RtBVHNode());
                interior[k] = c[k];
                idxs[k] = newIndex[c[k]];
                counts[k] = 0;
            }
        }
        if (interior[1] >= 0) stack.push_back(interior[1]);
        if (interior[0] >= 0) stack.push_back(interior[0]);
        RtBVHNode& o = out[newIndex[cur]];
        o.lmin = bin[c[0]].bmin; o.lmax = bin[c[0]].bmax; o.left = idxs[0]; o.lcount = counts[0];
        o.rmin = bin[c[1]].bmin; o.rmax = bin[c[1]].bmax; o.right = idxs[1]; o.rcount = counts[1];
    }
    return base;
}

static int BuildTree(std::vector<BuildTri>& bt, std::vector<int>& idx, std::vector<RtBVHNode>& out, int itemBase)
{
    std::vector<BinNode> bin;
    Builder b(bt, idx, bin);
    b.Build();
    return ConvertTree(bin, out, itemBase);
}

//---------------------------------------------------------------------
// Triangle BVH with spatial splits (SBVH, Stich et al. 2009)
//
// Besides splitting by triangle centres, a node may be cut by a plane,
// with triangles crossing it referenced from both sides (each side's box
// clipped to its part). Large or long thin triangles (terrain, walls)
// then no longer make big overlapping boxes. Only opaque, non-glowing
// triangles are split: a shadow ray passing a see-through triangle twice,
// or a light sampled twice, would be wrong. Extra references are capped.
//---------------------------------------------------------------------
namespace {

struct Ref { RtVec3 bmin, bmax; int tri; };

// Spatial splits only for nodes with at least this many references: they
// pay off most near the top of the tree, and the capped duplicates are
// best spent there (tested: 4x faster rays on tilted walls, build ~2 s
// per million triangles).
static const int kSbvhMinRefs = 256;

inline float Comp(RtVec3 v, int a) { return a == 0 ? v.x : (a == 1 ? v.y : v.z); }
inline void SetComp(RtVec3& v, int a, float x) { if (a == 0) v.x = x; else if (a == 1) v.y = x; else v.z = x; }
inline bool BoxEmpty(RtVec3 mn, RtVec3 mx) { return mn.x > mx.x || mn.y > mx.y || mn.z > mx.z; }

// Box of the part of triangle (v0, v1, v2) with lo <= axis <= hi.
static void ClipBox(const RtVec3* v, int axis, float lo, float hi, RtVec3& bmin, RtVec3& bmax)
{
    bmin = rtV(RT_INF, RT_INF, RT_INF); bmax = rtV(-RT_INF, -RT_INF, -RT_INF);
    for (int i = 0; i < 3; i++)
    {
        const RtVec3& p = v[i];
        const RtVec3& q = v[(i + 1) % 3];
        float pa = Comp(p, axis), qa = Comp(q, axis);
        if (pa >= lo && pa <= hi) { bmin = rtVMin(bmin, p); bmax = rtVMax(bmax, p); }
        float planes[2] = { lo, hi };
        for (int k = 0; k < 2; k++)
        {
            float pl = planes[k];
            if ((pa < pl && qa > pl) || (pa > pl && qa < pl))
            {
                float t = (pl - pa) / (qa - pa);
                RtVec3 x = p + (q - p) * t;
                SetComp(x, axis, pl);
                bmin = rtVMin(bmin, x); bmax = rtVMax(bmax, x);
            }
        }
    }
}

struct Sbvh
{
    const RtTri* tris;                        // the range's triangles
    const std::vector<unsigned char>& splittable;
    std::vector<BinNode>& nodes;
    std::vector<int>& order;                  // leaf slots -> triangle (index in the range)
    float minOverlap;
    int dupBudget, dups;

    // Spatial splits only in the top kSpatialDepth levels; below that (or
    // for small nodes) the subtree goes to the faster in-place builder.
    // Below kParallelDepth, large subtrees are built as separate trees on
    // all cores and spliced in (the result does not depend on the timing).
    enum { kObjBins = 32, kSpBins = 32, kMaxLeafRefs = 4, kSpatialDepth = 8, kParallelDepth = 3 };

    Sbvh(const RtTri* t, const std::vector<unsigned char>& sp, std::vector<BinNode>& n, std::vector<int>& o)
        : tris(t), splittable(sp), nodes(n), order(o), minOverlap(0.0f), dupBudget(0), dups(0) {}

    void Verts(int tri, RtVec3* v) const
    {
        const RtTri& t = tris[tri];
        v[0] = t.v0; v[1] = t.v0 + t.e1; v[2] = t.v0 + t.e2;
    }

    struct Work { int node, depth; std::vector<Ref> refs; };

    // A subtree built on its own (another core), then spliced in.
    struct SubJob : ParallelJob
    {
        const Sbvh* parent;
        Work w;
        int budget, dups;
        std::vector<BinNode> nodes;
        std::vector<int> order;
        void Run()
        {
            Sbvh b(parent->tris, parent->splittable, nodes, order);
            b.minOverlap = parent->minOverlap;
            b.dupBudget = budget;
            b.Build(w.refs, w.depth, false);
            dups = b.dups;
        }
    };

    void Build(std::vector<Ref>& all, int startDepth = 0, bool parallel = true)
    {
        nodes.clear();
        order.clear();
        nodes.push_back(BinNode());
        std::vector<Work> stack(1);
        std::vector<SubJob> deferred;
        deferred.reserve(1 << kParallelDepth);   // no copies of refs on growth (no move in VS2005)
        size_t deferredRefs = 0;
        stack[0].node = 0; stack[0].depth = startDepth;
        stack[0].refs.swap(all);
        while (!stack.empty())
        {
            Work w;
            w.node = stack.back().node; w.depth = stack.back().depth;
            w.refs.swap(stack.back().refs);
            stack.pop_back();
            if (parallel && w.depth == kParallelDepth && (int)w.refs.size() >= kSbvhMinRefs)
            {
                deferred.push_back(SubJob());
                SubJob& j = deferred.back();
                j.parent = this; j.w.node = w.node; j.w.depth = w.depth; j.w.refs.swap(w.refs);
                deferredRefs += j.w.refs.size();
                continue;
            }
            if (w.depth >= kSpatialDepth || (int)w.refs.size() < kSbvhMinRefs || dupBudget <= 0)
            {
                ObjectSubtree(w.node, w.refs);
                continue;
            }
            std::vector<Ref> left, right;
            RtVec3 nbmin, nbmax;
            Bounds(w.refs, nbmin, nbmax);
            nodes[w.node].bmin = nbmin; nodes[w.node].bmax = nbmax;
            if (!Split(w.refs, w.depth, nbmin, nbmax, left, right))
            {
                BinNode& n = nodes[w.node];
                n.first = (int)order.size();
                n.count = (int)w.refs.size();
                for (size_t i = 0; i < w.refs.size(); i++) order.push_back(w.refs[i].tri);
                continue;
            }
            int l = (int)nodes.size();
            nodes.push_back(BinNode());
            nodes.push_back(BinNode());
            BinNode& n = nodes[w.node];
            n.first = l;
            n.count = 0;
            std::vector<Ref>().swap(w.refs);
            stack.push_back(Work());
            stack.back().node = l + 1; stack.back().depth = w.depth + 1; stack.back().refs.swap(right);
            stack.push_back(Work());
            stack.back().node = l; stack.back().depth = w.depth + 1; stack.back().refs.swap(left);
        }
        if (deferred.empty()) return;

        // Build the deferred subtrees in parallel, sharing the remaining
        // duplicate budget by size, then splice them in (as ObjectSubtree).
        std::vector<ParallelJob*> jobs;
        for (size_t k = 0; k < deferred.size(); k++)
        {
            deferred[k].budget = (int)((double)dupBudget * deferred[k].w.refs.size() / (double)deferredRefs);
            jobs.push_back(&deferred[k]);
        }
        RunParallel(jobs);
        for (size_t k = 0; k < deferred.size(); k++)
        {
            SubJob& j = deferred[k];
            dups += j.dups; dupBudget -= j.dups;
            int orderBase = (int)order.size();
            order.insert(order.end(), j.order.begin(), j.order.end());
            int base = (int)nodes.size() - 1;        // j.nodes[m] (m >= 1) -> nodes[base + m]
            for (size_t m = 0; m < j.nodes.size(); m++)
            {
                BinNode bn = j.nodes[m];
                if (bn.count > 0) bn.first += orderBase;
                else bn.first += base;
                if (m == 0) nodes[j.w.node] = bn;
                else nodes.push_back(bn);
            }
        }
    }

    // Builds the subtree for refs with the plain (object split, in-place)
    // builder and splices it in at nodes[node].
    void ObjectSubtree(int node, const std::vector<Ref>& refs)
    {
        const int n = (int)refs.size();
        std::vector<BuildTri> bt(n);
        std::vector<int> idx(n);
        for (int i = 0; i < n; i++)
        {
            bt[i].bmin = refs[i].bmin; bt[i].bmax = refs[i].bmax;
            bt[i].centroid = (refs[i].bmin + refs[i].bmax) * 0.5f;
            idx[i] = i;
        }
        std::vector<BinNode> sub;
        Builder b(bt, idx, sub);
        b.Build();
        int orderBase = (int)order.size();
        for (int i = 0; i < n; i++) order.push_back(refs[idx[i]].tri);
        int base = (int)nodes.size() - 1;        // sub[k] (k >= 1) -> nodes[base + k]
        for (size_t k = 0; k < sub.size(); k++)
        {
            BinNode bn = sub[k];
            if (bn.count > 0) bn.first += orderBase;
            else bn.first += base;
            if (k == 0) nodes[node] = bn;
            else nodes.push_back(bn);
        }
    }

    static void Bounds(const std::vector<Ref>& r, RtVec3& bmin, RtVec3& bmax)
    {
        bmin = rtV(RT_INF, RT_INF, RT_INF); bmax = rtV(-RT_INF, -RT_INF, -RT_INF);
        for (size_t i = 0; i < r.size(); i++) { bmin = rtVMin(bmin, r[i].bmin); bmax = rtVMax(bmax, r[i].bmax); }
    }
    static RtVec3 Centre(const Ref& r) { return (r.bmin + r.bmax) * 0.5f; }

    // Splits refs into left and right; false = make a leaf.
    bool Split(std::vector<Ref>& refs, int depth, RtVec3 bmin, RtVec3 bmax, std::vector<Ref>& left, std::vector<Ref>& right)
    {
        const int n = (int)refs.size();
        if (n <= kMaxLeafRefs) return false;
        left.reserve(n / 2 + 8);
        right.reserve(n / 2 + 8);
        RtVec3 cmin = rtV(RT_INF, RT_INF, RT_INF), cmax = rtV(-RT_INF, -RT_INF, -RT_INF);
        for (int i = 0; i < n; i++) { RtVec3 c = Centre(refs[i]); cmin = rtVMin(cmin, c); cmax = rtVMax(cmax, c); }
        float area = Area(bmin, bmax);
        if (area <= 0.0f) area = 1e-30f;

        // 1. Object split: binned SAH over the centres.
        float bestObj = RT_INF;
        int objAxis = -1, objBin = -1;
        RtVec3 objLmin = rtV(0.0f, 0.0f, 0.0f), objLmax = objLmin, objRmin = objLmin, objRmax = objLmin;
        for (int a = 0; a < 3; a++)
        {
            float lo = Comp(cmin, a), hi = Comp(cmax, a);
            if (hi - lo < 1e-12f) continue;
            float scale = kObjBins / (hi - lo);
            Bin bins[kObjBins];
            for (int i = 0; i < n; i++)
            {
                int b = (int)((Comp(Centre(refs[i]), a) - lo) * scale);
                b = b < 0 ? 0 : (b >= kObjBins ? kObjBins - 1 : b);
                bins[b].count++;
                bins[b].bmin = rtVMin(bins[b].bmin, refs[i].bmin);
                bins[b].bmax = rtVMax(bins[b].bmax, refs[i].bmax);
            }
            RtVec3 lmn[kObjBins], lmx[kObjBins];
            int lc[kObjBins];
            RtVec3 mn = rtV(RT_INF, RT_INF, RT_INF), mx = rtV(-RT_INF, -RT_INF, -RT_INF);
            int c = 0;
            for (int i = 0; i < kObjBins - 1; i++)
            {
                c += bins[i].count;
                if (bins[i].count) { mn = rtVMin(mn, bins[i].bmin); mx = rtVMax(mx, bins[i].bmax); }
                lmn[i] = mn; lmx[i] = mx; lc[i] = c;
            }
            mn = rtV(RT_INF, RT_INF, RT_INF); mx = rtV(-RT_INF, -RT_INF, -RT_INF);
            c = 0;
            for (int i = kObjBins - 1; i > 0; i--)
            {
                c += bins[i].count;
                if (bins[i].count) { mn = rtVMin(mn, bins[i].bmin); mx = rtVMax(mx, bins[i].bmax); }
                if (lc[i - 1] == 0 || c == 0) continue;
                float cost = 1.0f + (Area(lmn[i - 1], lmx[i - 1]) * lc[i - 1] + Area(mn, mx) * c) / area;
                if (cost < bestObj)
                {
                    bestObj = cost; objAxis = a; objBin = i;
                    objLmin = lmn[i - 1]; objLmax = lmx[i - 1]; objRmin = mn; objRmax = mx;
                }
            }
        }

        // 2. Spatial split, where the object split's children overlap a lot.
        float bestSp = RT_INF;
        int spAxis = -1, spPlane = -1;
        bool trySpatial = dupBudget > 0 && depth < kSpatialDepth && n >= kSbvhMinRefs;
        if (trySpatial && objAxis >= 0)
        {
            RtVec3 omn = rtVMax(objLmin, objRmin), omx = rtVMin(objLmax, objRmax);
            trySpatial = !BoxEmpty(omn, omx) && Area(omn, omx) > minOverlap;
        }
        if (trySpatial)
        {
            // Along the node's longest side only (most of the gain, a third of the work).
            RtVec3 ext = bmax - bmin;
            int longest = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
            for (int a = longest; a <= longest; a++)
            {
                float lo = Comp(bmin, a), hi = Comp(bmax, a);
                if (hi - lo < 1e-12f) continue;
                float bw = (hi - lo) / kSpBins;
                Bin bins[kSpBins];
                int entry[kSpBins], exit_[kSpBins];
                for (int i = 0; i < kSpBins; i++) entry[i] = exit_[i] = 0;
                for (int i = 0; i < n; i++)
                {
                    const Ref& r = refs[i];
                    int b0, b1;
                    if (!splittable[r.tri])
                    {
                        b0 = b1 = BinOf(Comp(Centre(r), a), lo, bw);
                        bins[b0].bmin = rtVMin(bins[b0].bmin, r.bmin);
                        bins[b0].bmax = rtVMax(bins[b0].bmax, r.bmax);
                    }
                    else
                    {
                        b0 = BinOf(Comp(r.bmin, a), lo, bw);
                        b1 = BinOf(Comp(r.bmax, a), lo, bw);
                        if (b0 == b1)
                        {
                            bins[b0].bmin = rtVMin(bins[b0].bmin, r.bmin);
                            bins[b0].bmax = rtVMax(bins[b0].bmax, r.bmax);
                            entry[b0]++; exit_[b1]++;
                            continue;
                        }
                        RtVec3 v[3];
                        Verts(r.tri, v);
                        for (int b = b0; b <= b1; b++)
                        {
                            float pl = b == b0 ? Comp(r.bmin, a) : lo + b * bw;
                            float ph = b == b1 ? Comp(r.bmax, a) : lo + (b + 1) * bw;
                            RtVec3 mn, mx;
                            ClipBox(v, a, pl, ph, mn, mx);
                            mn = rtVMax(mn, r.bmin); mx = rtVMin(mx, r.bmax);
                            if (BoxEmpty(mn, mx)) continue;
                            bins[b].bmin = rtVMin(bins[b].bmin, mn);
                            bins[b].bmax = rtVMax(bins[b].bmax, mx);
                        }
                    }
                    entry[b0]++; exit_[b1]++;
                }
                RtVec3 lmn[kSpBins], lmx[kSpBins];
                int lc[kSpBins];
                RtVec3 mn = rtV(RT_INF, RT_INF, RT_INF), mx = rtV(-RT_INF, -RT_INF, -RT_INF);
                int c = 0;
                for (int i = 0; i < kSpBins - 1; i++)
                {
                    c += entry[i];
                    if (!BoxEmpty(bins[i].bmin, bins[i].bmax)) { mn = rtVMin(mn, bins[i].bmin); mx = rtVMax(mx, bins[i].bmax); }
                    lmn[i] = mn; lmx[i] = mx; lc[i] = c;
                }
                mn = rtV(RT_INF, RT_INF, RT_INF); mx = rtV(-RT_INF, -RT_INF, -RT_INF);
                c = 0;
                for (int i = kSpBins - 1; i > 0; i--)
                {
                    c += exit_[i];
                    if (!BoxEmpty(bins[i].bmin, bins[i].bmax)) { mn = rtVMin(mn, bins[i].bmin); mx = rtVMax(mx, bins[i].bmax); }
                    if (lc[i - 1] == 0 || c == 0) continue;
                    if (lc[i - 1] + c - n > dupBudget) continue;
                    float cost = 1.0f + (Area(lmn[i - 1], lmx[i - 1]) * lc[i - 1] + Area(mn, mx) * c) / area;
                    if (cost < bestSp) { bestSp = cost; spAxis = a; spPlane = i; }
                }
            }
        }

        float best = bestObj < bestSp ? bestObj : bestSp;
        if (objAxis < 0 && spAxis < 0)
        {
            if (n <= 16) return false;
            return MedianSplit(refs, cmin, cmax, left, right);
        }
        if (best >= (float)n && n <= 16) return false;     // a leaf is cheaper

        if (bestSp < bestObj)
        {
            float lo = Comp(bmin, spAxis), hi = Comp(bmax, spAxis);
            float bw = (hi - lo) / kSpBins;
            float plane = lo + spPlane * bw;
            for (int i = 0; i < n; i++)
            {
                const Ref& r = refs[i];
                if (!splittable[r.tri])
                {
                    if (BinOf(Comp(Centre(r), spAxis), lo, bw) < spPlane) left.push_back(r); else right.push_back(r);
                    continue;
                }
                int b0 = BinOf(Comp(r.bmin, spAxis), lo, bw), b1 = BinOf(Comp(r.bmax, spAxis), lo, bw);
                if (b1 < spPlane) { left.push_back(r); continue; }
                if (b0 >= spPlane) { right.push_back(r); continue; }
                RtVec3 v[3];
                Verts(r.tri, v);
                Ref L = r, R = r;
                ClipBox(v, spAxis, Comp(r.bmin, spAxis), plane, L.bmin, L.bmax);
                ClipBox(v, spAxis, plane, Comp(r.bmax, spAxis), R.bmin, R.bmax);
                L.bmin = rtVMax(L.bmin, r.bmin); L.bmax = rtVMin(L.bmax, r.bmax);
                R.bmin = rtVMax(R.bmin, r.bmin); R.bmax = rtVMin(R.bmax, r.bmax);
                bool le = BoxEmpty(L.bmin, L.bmax), re = BoxEmpty(R.bmin, R.bmax);
                if (le && re) { (Comp(Centre(r), spAxis) < plane ? left : right).push_back(r); continue; }
                if (le) { right.push_back(r); continue; }
                if (re) { left.push_back(r); continue; }
                left.push_back(L); right.push_back(R);
                dupBudget--; dups++;
            }
            if (!left.empty() && !right.empty()) return true;
            // Degenerate: fall back to the object split.
            left.clear(); right.clear();
            if (objAxis < 0) return n > 16 ? MedianSplit(refs, cmin, cmax, left, right) : false;
        }

        float lo = Comp(cmin, objAxis), hi = Comp(cmax, objAxis);
        float scale = kObjBins / (hi - lo);
        for (int i = 0; i < n; i++)
        {
            int b = (int)((Comp(Centre(refs[i]), objAxis) - lo) * scale);
            b = b < 0 ? 0 : (b >= kObjBins ? kObjBins - 1 : b);
            (b < objBin ? left : right).push_back(refs[i]);
        }
        if (left.empty() || right.empty())
        {
            left.clear(); right.clear();
            return n > 16 ? MedianSplit(refs, cmin, cmax, left, right) : false;
        }
        return true;
    }

    static int BinOf(float x, float lo, float bw)
    {
        int b = (int)((x - lo) / bw);
        return b < 0 ? 0 : (b >= kSpBins ? kSpBins - 1 : b);
    }

    struct CentreLess
    {
        int axis;
        bool operator()(const Ref& a, const Ref& b) const { return Comp(Centre(a), axis) < Comp(Centre(b), axis); }
    };

    static bool MedianSplit(std::vector<Ref>& refs, RtVec3 cmin, RtVec3 cmax, std::vector<Ref>& left, std::vector<Ref>& right)
    {
        RtVec3 e = cmax - cmin;
        CentreLess cl;
        cl.axis = (e.x >= e.y && e.x >= e.z) ? 0 : (e.y >= e.z ? 1 : 2);
        size_t half = refs.size() / 2;
        std::nth_element(refs.begin(), refs.begin() + half, refs.end(), cl);
        left.assign(refs.begin(), refs.begin() + half);
        right.assign(refs.begin() + half, refs.end());
        return true;
    }
};

} // namespace

// New triangle arrays while the BVHs are built (triangles may be duplicated).
struct TriArrays
{
    std::vector<RtTri> close;      // shape-changing ranges: triangles at shutter close
    std::vector<RtTri> tris;
    std::vector<RtTriShade> shade;
    std::vector<RtTriUV> uvs;
    std::vector<RtTriColor> colors;
};

// BVH over d's triangles [first, first + count), appended to out in leaf
// order (with spatial-split duplicates). Returns the root.
// close (optional): the range's triangles at shutter close (shape-changing
// mesh); then boxes cover both poses, nothing is split, and the close
// triangles go to out.close in the same order.
//---------------------------------------------------------------------
// BVH cache (see rtbuild.h): built ranges by a hash of their input.
//---------------------------------------------------------------------
bool gRtBvhCache = false;
struct CachedRange
{
    std::vector<RtTri> tris, close;
    std::vector<RtTriShade> shade;
    std::vector<RtTriUV> uvs;
    std::vector<RtTriColor> colors;
    std::vector<RtBVHNode> nodes;    // child links relative: nodes to 0, triangles to 0
    int root, dups;
    RtVec3 bmin, bmax;
    unsigned gen;
};
static std::map<unsigned long long, CachedRange> sRangeCache;
static unsigned sRangeGen = 0;
void RtBvhCacheClear() { std::map<unsigned long long, CachedRange>().swap(sRangeCache); }

static void HashBytes(unsigned long long& h, const void* p, size_t n)
{
    const unsigned char* b = static_cast<const unsigned char*>(p);
    size_t words = n / 8;
    for (size_t i = 0; i < words; i++)
    {
        unsigned long long w;
        memcpy(&w, b + i * 8, 8);
        h = (h ^ w) * 1099511628211ULL;
    }
    for (size_t i = words * 8; i < n; i++) h = (h ^ b[i]) * 1099511628211ULL;
}

// Moves node links by (node offset, triangle offset).
static void ShiftNodes(std::vector<RtBVHNode>& v, size_t from, int nodeOff, int triOff)
{
    for (size_t i = from; i < v.size(); i++)
    {
        RtBVHNode& n = v[i];
        if (n.lcount > 0) n.left += triOff; else if (n.left >= 0) n.left += nodeOff;
        if (n.rcount > 0) n.right += triOff; else if (n.right >= 0) n.right += nodeOff;
    }
}

static int BuildTriRangeNew(RtSceneData& d, int first, int count, TriArrays& out, RtVec3& bmin, RtVec3& bmax,
                            const RtTri* close);

static int BuildTriRange(RtSceneData& d, int first, int count, TriArrays& out, RtVec3& bmin, RtVec3& bmax,
                         const RtTri* close = 0)
{
    if (!gRtBvhCache) return BuildTriRangeNew(d, first, count, out, bmin, bmax, close);
    // The input: triangles, their shading, UVs, colours, close pose, and
    // whether each may be split (material opaque, not glowing).
    unsigned long long h = 14695981039346656037ULL;
    HashBytes(h, &count, sizeof(count));
    HashBytes(h, &d.tris[first], count * sizeof(RtTri));
    HashBytes(h, &d.shade[first], count * sizeof(RtTriShade));
    HashBytes(h, &d.uvs[first], count * sizeof(RtTriUV));
    if (!d.colors.empty()) HashBytes(h, &d.colors[first], count * sizeof(RtTriColor));
    if (close) HashBytes(h, close, count * sizeof(RtTri));
    for (int i = 0; i < count; i++)
    {
        const RtMaterial& m = d.materials[d.tris[first + i].material];
        unsigned char s = (d.spatialSplits && !close && rtIsOpaque(m) && rtEmitLevel(m) <= 0.0f) ? 1 : 0;
        HashBytes(h, &s, 1);
    }
    int itemBase = (int)out.tris.size();
    std::map<unsigned long long, CachedRange>::iterator it = sRangeCache.find(h);
    if (it != sRangeCache.end() && it->second.colors.empty() == d.colors.empty())
    {
        CachedRange& c = it->second;
        c.gen = sRangeGen;
        out.tris.insert(out.tris.end(), c.tris.begin(), c.tris.end());
        out.shade.insert(out.shade.end(), c.shade.begin(), c.shade.end());
        out.uvs.insert(out.uvs.end(), c.uvs.begin(), c.uvs.end());
        if (!d.colors.empty()) out.colors.insert(out.colors.end(), c.colors.begin(), c.colors.end());
        if (close) out.close.insert(out.close.end(), c.close.begin(), c.close.end());
        size_t nb = d.nodes.size();
        d.nodes.insert(d.nodes.end(), c.nodes.begin(), c.nodes.end());
        ShiftNodes(d.nodes, nb, (int)nb, itemBase);
        d.bvhDuplicates += c.dups;
        bmin = c.bmin; bmax = c.bmax;
        return c.root + (int)nb;
    }
    size_t nb = d.nodes.size();
    size_t closeBase = out.close.size();
    int dups0 = d.bvhDuplicates;
    int root = BuildTriRangeNew(d, first, count, out, bmin, bmax, close);
    CachedRange& c = sRangeCache[h];
    c.tris.assign(out.tris.begin() + itemBase, out.tris.end());
    c.shade.assign(out.shade.begin() + itemBase, out.shade.end());
    c.uvs.assign(out.uvs.begin() + itemBase, out.uvs.end());
    if (!d.colors.empty()) c.colors.assign(out.colors.begin() + itemBase, out.colors.end());
    else c.colors.clear();
    if (close) c.close.assign(out.close.begin() + closeBase, out.close.end());
    c.nodes.assign(d.nodes.begin() + nb, d.nodes.end());
    ShiftNodes(c.nodes, 0, -(int)nb, -itemBase);
    c.root = root - (int)nb;
    c.dups = d.bvhDuplicates - dups0;
    c.bmin = bmin; c.bmax = bmax;
    c.gen = sRangeGen;
    return root;
}

static int BuildTriRangeNew(RtSceneData& d, int first, int count, TriArrays& out, RtVec3& bmin, RtVec3& bmax,
                            const RtTri* close)
{
    std::vector<Ref> refs(count);
    std::vector<unsigned char> splittable(count);
    bmin = rtV(RT_INF, RT_INF, RT_INF); bmax = rtV(-RT_INF, -RT_INF, -RT_INF);
    for (int i = 0; i < count; i++)
    {
        const RtTri& t = d.tris[first + i];
        RtVec3 v1 = t.v0 + t.e1, v2 = t.v0 + t.e2;
        refs[i].bmin = rtVMin(t.v0, rtVMin(v1, v2));
        refs[i].bmax = rtVMax(t.v0, rtVMax(v1, v2));
        if (close)
        {
            const RtTri& c = close[i];
            RtVec3 c1 = c.v0 + c.e1, c2 = c.v0 + c.e2;
            refs[i].bmin = rtVMin(refs[i].bmin, rtVMin(c.v0, rtVMin(c1, c2)));
            refs[i].bmax = rtVMax(refs[i].bmax, rtVMax(c.v0, rtVMax(c1, c2)));
        }
        refs[i].tri = i;
        bmin = rtVMin(bmin, refs[i].bmin); bmax = rtVMax(bmax, refs[i].bmax);
        const RtMaterial& m = d.materials[t.material];
        splittable[i] = (d.spatialSplits && !close && rtIsOpaque(m) && rtEmitLevel(m) <= 0.0f) ? 1 : 0;
    }
    std::vector<BinNode> bin;
    std::vector<int> order;
    Sbvh b(&d.tris[first], splittable, bin, order);
    b.minOverlap = 1e-5f * Area(bmin, bmax);
    b.dupBudget = (int)(count * 0.3f);
    b.Build(refs);
    d.bvhDuplicates += b.dups;
    int itemBase = (int)out.tris.size();
    for (size_t i = 0; i < order.size(); i++)
    {
        int s = first + order[i];
        out.tris.push_back(d.tris[s]);
        out.shade.push_back(d.shade[s]);
        out.uvs.push_back(d.uvs[s]);
        if (!d.colors.empty()) out.colors.push_back(d.colors[s]);
        if (close) out.close.push_back(close[order[i]]);
    }
    return ConvertTree(bin, d.nodes, itemBase);
}

int RtSceneData::AddMesh(const std::vector<RtTri>& t, const std::vector<RtTriShade>& sh,
                         const std::vector<RtTriUV>& uv, const std::vector<RtTriColor>& col,
                         const std::vector<RtTri>* close)
{
    MeshRange m;
    m.first = (int)meshTris.size();
    m.count = (int)t.size();
    m.root = -1;
    m.bmin = m.bmax = rtV(0.0f, 0.0f, 0.0f);
    m.deform = (close && close->size() == t.size()) ? 1 : 0;
    m.deformOff = 0;
    // Close-pose triangles, kept aligned with meshTris once any exist.
    if (m.deform || !meshTrisClose.empty())
    {
        if (meshTrisClose.size() < meshTris.size())
            meshTrisClose.insert(meshTrisClose.end(), meshTris.begin() + meshTrisClose.size(), meshTris.end());
        if (m.deform) meshTrisClose.insert(meshTrisClose.end(), close->begin(), close->end());
        else meshTrisClose.insert(meshTrisClose.end(), t.begin(), t.end());
    }
    if (!col.empty() && meshColors.size() < meshTris.size())
    {
        RtTriColor z; memset(&z, 0, sizeof(z));
        meshColors.resize(meshTris.size(), z);
    }
    meshTris.insert(meshTris.end(), t.begin(), t.end());
    meshShade.insert(meshShade.end(), sh.begin(), sh.end());
    meshUvs.insert(meshUvs.end(), uv.begin(), uv.end());
    if (!col.empty()) meshColors.insert(meshColors.end(), col.begin(), col.end());
    else if (!meshColors.empty())
    {
        RtTriColor z; memset(&z, 0, sizeof(z));
        meshColors.resize(meshTris.size(), z);
    }
    meshes.push_back(m);
    return (int)meshes.size() - 1;
}

// Splits a 3x3 matrix A (row-major, column vectors) into rotation R and
// the rest P (A = R * P), and R into a quaternion.
static void PolarSplit(const float* m34, float* q, float* P)
{
    double A[9], R[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            A[r * 3 + c] = R[r * 3 + c] = m34[r * 4 + c];
    // R <- (R + R^-T) / 2 converges to the nearest orthogonal matrix.
    for (int it = 0; it < 30; it++)
    {
        double I[9];
        I[0] = R[4] * R[8] - R[5] * R[7]; I[1] = R[2] * R[7] - R[1] * R[8]; I[2] = R[1] * R[5] - R[2] * R[4];
        I[3] = R[5] * R[6] - R[3] * R[8]; I[4] = R[0] * R[8] - R[2] * R[6]; I[5] = R[2] * R[3] - R[0] * R[5];
        I[6] = R[3] * R[7] - R[4] * R[6]; I[7] = R[1] * R[6] - R[0] * R[7]; I[8] = R[0] * R[4] - R[1] * R[3];
        double det = R[0] * I[0] + R[1] * I[3] + R[2] * I[6];
        if (fabs(det) < 1e-300) break;
        double diff = 0.0;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
            {
                double invT = I[c * 3 + r] / det;   // (R^-1)^T
                double v = 0.5 * (R[r * 3 + c] + invT);
                diff += fabs(v - R[r * 3 + c]);
                R[r * 3 + c] = v;
            }
        if (diff < 1e-12) break;
    }
    double det = R[0] * (R[4] * R[8] - R[5] * R[7]) - R[1] * (R[3] * R[8] - R[5] * R[6]) + R[2] * (R[3] * R[7] - R[4] * R[6]);
    if (det < 0.0) for (int i = 0; i < 9; i++) R[i] = -R[i];   // mirrored: the sign goes into P
    // P = R^T A
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            P[r * 3 + c] = (float)(R[0 * 3 + r] * A[0 * 3 + c] + R[1 * 3 + r] * A[1 * 3 + c] + R[2 * 3 + r] * A[2 * 3 + c]);
    // Quaternion (x, y, z, w) of R.
    double tr = R[0] + R[4] + R[8], x, y, z, w;
    if (tr > 0.0)
    {
        double s = sqrt(tr + 1.0) * 2.0;
        w = 0.25 * s; x = (R[7] - R[5]) / s; y = (R[2] - R[6]) / s; z = (R[3] - R[1]) / s;
    }
    else if (R[0] > R[4] && R[0] > R[8])
    {
        double s = sqrt(1.0 + R[0] - R[4] - R[8]) * 2.0;
        w = (R[7] - R[5]) / s; x = 0.25 * s; y = (R[1] + R[3]) / s; z = (R[2] + R[6]) / s;
    }
    else if (R[4] > R[8])
    {
        double s = sqrt(1.0 + R[4] - R[0] - R[8]) * 2.0;
        w = (R[2] - R[6]) / s; x = (R[1] + R[3]) / s; y = 0.25 * s; z = (R[5] + R[7]) / s;
    }
    else
    {
        double s = sqrt(1.0 + R[8] - R[0] - R[4]) * 2.0;
        w = (R[3] - R[1]) / s; x = (R[2] + R[6]) / s; y = (R[5] + R[7]) / s; z = 0.25 * s;
    }
    double l = sqrt(x * x + y * y + z * z + w * w);
    q[0] = (float)(x / l); q[1] = (float)(y / l); q[2] = (float)(z / l); q[3] = (float)(w / l);
}

int RtSceneData::AddMotion(const float* o2wOpen, const float* o2wMid, const float* o2wClose)
{
    RtInstMotion m;
    memset(&m, 0, sizeof(m));
    const float* k[3] = { o2wOpen, o2wMid, o2wClose };
    float P[9];
    for (int i = 0; i < 3; i++)
    {
        PolarSplit(k[i], m.q[i], P);
        if (i == 0) memcpy(m.P[0], P, sizeof(P));
        if (i == 2) memcpy(m.P[1], P, sizeof(P));
        m.T[i] = rtV(k[i][3], k[i][7], k[i][11]);
        // The shorter way round between keys.
        if (i > 0)
        {
            float d = 0.0f;
            for (int j = 0; j < 4; j++) d += m.q[i][j] * m.q[i - 1][j];
            if (d < 0.0f) for (int j = 0; j < 4; j++) m.q[i][j] = -m.q[i][j];
        }
    }
    motions.push_back(m);
    return (int)motions.size() - 1;
}

void RtSceneData::AddInstance(int mesh, const float* o2w, const float* w2o, int object, int tag, int motion)
{
    RtInstance I;
    memset(&I, 0, sizeof(I));
    memcpy(I.o2w, o2w, sizeof(I.o2w));
    memcpy(I.w2o, w2o, sizeof(I.w2o));
    I.root = -1;
    I.object = object;
    I.tag = tag;
    I.motion = motion;
    instances.push_back(I);
    instanceMesh.push_back(mesh);
}

static void CompactNodes(const std::vector<RtBVHNode>& in, std::vector<RtCNode>& out);

void RtSceneData::BuildBVH()
{
    nodes.clear();
    tlas.clear();
    sRangeGen++;

    // Mesh triangles go after the world triangles.
    numWorldTris = (int)tris.size();
    if (!meshTris.empty())
    {
        RtTriColor z; memset(&z, 0, sizeof(z));
        bool anyColors = !colors.empty() || !meshColors.empty();
        if (anyColors)
        {
            colors.resize(tris.size(), z);
            meshColors.resize(meshTris.size(), z);
        }
        for (size_t i = 0; i < meshes.size(); i++) meshes[i].first += numWorldTris;
        if (!meshTrisClose.empty() && meshTrisClose.size() < meshTris.size())
            meshTrisClose.insert(meshTrisClose.end(), meshTris.begin() + meshTrisClose.size(), meshTris.end());
        tris.insert(tris.end(), meshTris.begin(), meshTris.end());
        shade.insert(shade.end(), meshShade.begin(), meshShade.end());
        uvs.insert(uvs.end(), meshUvs.begin(), meshUvs.end());
        if (anyColors) colors.insert(colors.end(), meshColors.begin(), meshColors.end());
        std::vector<RtTri>().swap(meshTris);
        std::vector<RtTriShade>().swap(meshShade);
        std::vector<RtTriUV>().swap(meshUvs);
        std::vector<RtTriColor>().swap(meshColors);
    }

    RtVec3 smin = rtV(RT_INF, RT_INF, RT_INF), smax = rtV(-RT_INF, -RT_INF, -RT_INF);
    std::vector<BuildTri> bt;
    std::vector<int> idx;

    worldRoot = -1;
    bvhDuplicates = 0;
    const int numWorldTrisIn = numWorldTris;
    TriArrays na;
    // Room for everything up front: appending millions of cached triangles
    // and nodes would otherwise reallocate and copy them several times.
    na.tris.reserve(tris.size()); na.shade.reserve(tris.size()); na.uvs.reserve(tris.size());
    if (!colors.empty()) na.colors.reserve(tris.size());
    nodes.reserve(tris.size() / 2 + 16);
    if (numWorldTris > 0)
        worldRoot = BuildTriRange(*this, 0, numWorldTris, na, smin, smax);
    numWorldTris = (int)na.tris.size();

    for (size_t m = 0; m < meshes.size(); m++)
    {
        MeshRange& mr = meshes[m];
        if (mr.count <= 0) continue;
        int newFirst = (int)na.tris.size();
        int closeBase = (int)na.close.size();
        const RtTri* close = mr.deform ? &meshTrisClose[mr.first - numWorldTrisIn] : 0;
        mr.root = BuildTriRange(*this, mr.first, mr.count, na, mr.bmin, mr.bmax, close);
        mr.first = newFirst;
        mr.count = (int)na.tris.size() - newFirst;
        mr.deformOff = closeBase - newFirst;   // tri i -> close[i + deformOff]
    }
    deformTris.swap(na.close);
    std::vector<RtTri>().swap(meshTrisClose);
    tris.swap(na.tris);
    shade.swap(na.shade);
    uvs.swap(na.uvs);
    colors.swap(na.colors);

    // Instances: world boxes of their meshes, then the top-level BVH.
    std::vector<RtInstance> live;
    std::vector<int> liveMesh;
    for (size_t k = 0; k < instances.size(); k++)
    {
        const MeshRange& mr = meshes[instanceMesh[k]];
        if (mr.root < 0) continue;
        RtInstance I = instances[k];
        I.root = mr.root;
        I.deformed = mr.deform;
        I.deformOff = mr.deformOff;
        live.push_back(I);
        liveMesh.push_back(instanceMesh[k]);
    }
    instances.swap(live);
    instanceMesh.clear();
    if (!instances.empty())
    {
        int n = (int)instances.size();
        bt.resize(n);
        idx.resize(n);
        for (int k = 0; k < n; k++)
        {
            const RtInstance& I = instances[k];
            const MeshRange* mr = &meshes[liveMesh[k]];
            RtVec3 bmin = rtV(RT_INF, RT_INF, RT_INF), bmax = rtV(-RT_INF, -RT_INF, -RT_INF);
            // Moving instances: the box swept during the shutter (sampled;
            // padded for the curve between samples).
            int steps = I.motion >= 0 ? 16 : 0;
            for (int st = 0; st <= steps; st++)
            {
                float o2wT[12], w2oT[12];
                const float* xf = I.o2w;
                if (steps > 0)
                {
                    rtMotionXform(motions[I.motion], (float)st / steps, o2wT, w2oT);
                    xf = o2wT;
                }
                for (int c = 0; c < 8; c++)
                {
                    RtVec3 p = rtV((c & 1) ? mr->bmax.x : mr->bmin.x, (c & 2) ? mr->bmax.y : mr->bmin.y,
                                   (c & 4) ? mr->bmax.z : mr->bmin.z);
                    RtVec3 w = rtXform(xf, p);
                    bmin = rtVMin(bmin, w); bmax = rtVMax(bmax, w);
                }
            }
            if (steps > 0)
            {
                RtVec3 pad = (bmax - bmin) * 0.02f;
                bmin = bmin - pad; bmax = bmax + pad;
            }
            bt[k].bmin = bmin; bt[k].bmax = bmax;
            bt[k].centroid = (bmin + bmax) * 0.5f;
            idx[k] = k;
            smin = rtVMin(smin, bmin); smax = rtVMax(smax, bmax);
        }
        BuildTree(bt, idx, tlas, 0);
        std::vector<RtInstance> i2(n);
        for (int k = 0; k < n; k++) i2[k] = instances[idx[k]];
        instances.swap(i2);
    }

    sceneMin = smin; sceneMax = smax;
    if (smax.x >= smin.x)
    {
        float diag = rtLength(smax - smin);
        eps = rtMaxf(diag * 1e-5f, 1e-5f);
    }
    // Cache: drop the ranges this build did not use.
    for (std::map<unsigned long long, CachedRange>::iterator it = sRangeCache.begin(); it != sRangeCache.end(); )
        if (it->second.gen != sRangeGen) sRangeCache.erase(it++); else ++it;
    CompactNodes(nodes, cnodes);
    CompactNodes(tlas, ctlas);
}

// Compact nodes (RtCNode): each child box as 8-bit steps from the node's
// origin (the corner of both boxes), the step the smallest power of two per
// axis that reaches; rounded outward and checked in float as it is decoded.
static void CompactNodes(const std::vector<RtBVHNode>& in, std::vector<RtCNode>& out)
{
    out.resize(in.size());
    for (size_t i = 0; i < in.size(); i++)
    {
        const RtBVHNode& n = in[i];
        RtCNode& c = out[i];
        memset(&c, 0, sizeof(c));
        c.left = n.left; c.right = n.right;
        c.lcount = (unsigned short)n.lcount; c.rcount = (unsigned short)n.rcount;
        const float* lo[2] = { &n.lmin.x, &n.rmin.x };
        const float* hi[2] = { &n.lmax.x, &n.rmax.x };
        bool use[2] = { n.left >= 0, n.right >= 0 };
        float* org = &c.ox;
        unsigned char* ex = &c.ex;
        for (int a = 0; a < 3; a++)
        {
            float o = 3e38f, top = -3e38f;
            for (int k = 0; k < 2; k++)
                if (use[k] && lo[k][a] <= hi[k][a]) { o = rtMinf(o, lo[k][a]); top = rtMaxf(top, hi[k][a]); }
            if (o > top) { org[a] = 0.0f; ex[a] = 127; continue; }   // no (valid) child: both boxes at 0
            org[a] = o;
            int e = 1;
            double ext = (double)top - (double)o;
            if (ext > 0.0)
            {
                int k2; frexp(ext / 255.0, &k2);             // 2^(k2-1) <= ext/255 < 2^k2
                e = k2 + 127 - 1; if (e < 1) e = 1;
            }
            for (;; e++)
            {
                float st = rtPow2(e < 254 ? e : 254);
                bool ok = true;
                unsigned char q[4] = { 0, 0, 0, 0 };
                for (int k = 0; k < 2 && ok; k++)
                {
                    if (!use[k] || lo[k][a] > hi[k][a]) continue;
                    double fl = floor(((double)lo[k][a] - o) / st), ce = ceil(((double)hi[k][a] - o) / st);
                    int ql = fl < 0 ? 0 : (fl > 255 ? 255 : (int)fl);
                    int qh = ce < 0 ? 0 : (int)ce;
                    while (ql > 0 && o + ql * st > lo[k][a]) ql--;
                    while (qh <= 255 && o + qh * st < hi[k][a]) qh++;
                    if (qh > 255) { ok = false; break; }
                    q[k * 2] = (unsigned char)ql; q[k * 2 + 1] = (unsigned char)qh;
                }
                if (!ok && e < 254) continue;
                ex[a] = (unsigned char)(e < 254 ? e : 254);
                c.q[a] = q[0]; c.q[3 + a] = q[1]; c.q[6 + a] = q[2]; c.q[9 + a] = q[3];
                break;
            }
        }
    }
}

RtScene RtSceneData::View() const
{
    RtScene s;
    memset((void*)&s, 0, sizeof(s));       // no random bytes between the fields (grSceneKey)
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
    s.lightPicks     = lightPicks;
    s.pathsPerSample = pathsPerSample;
    s.sampleClamp    = sampleClamp;
    s.aaScale    = aaScale;
    s.maxDepth   = maxDepth;
    s.textures   = textures.empty() ? 0 : &textures[0];
    s.texels     = texels.empty() ? 0 : &texels[0];
    s.nodes      = cnodes.empty() ? 0 : &cnodes[0];
    s.materials  = materials.empty() ? 0 : &materials[0];
    s.lights     = lights.empty() ? 0 : &lights[0];
    s.procOps    = procOps.empty() ? 0 : &procOps[0];
    s.numProcOps = (int)procOps.size();
    s.objects    = objects.empty() ? 0 : &objects[0];
    s.numObjects = (int)objects.size();
    s.worldRoot  = worldRoot;
    s.numWorldTris = numWorldTris;
    s.instances  = instances.empty() ? 0 : &instances[0];
    s.numInstances = (int)instances.size();
    s.tlas       = ctlas.empty() ? 0 : &ctlas[0];
    s.numTlas    = (int)ctlas.size();
    s.motions    = motions.empty() ? 0 : &motions[0];
    s.numMotions = (int)motions.size();
    s.matExtra    = matExtra.empty() ? 0 : &matExtra[0];
    s.numMatExtra = (int)matExtra.size();
    s.motionBlur = motionBlur;
    s.deformTris = deformTris.empty() ? 0 : &deformTris[0];
    s.numDeformTris = (int)deformTris.size();
    s.aoDist = aoDist;
    s.photons      = photons.empty() ? 0 : &photons[0];
    s.numPhotons   = (int)photons.size();
    s.photonCells  = photonCells.empty() ? 0 : &photonCells[0];
    s.photonTable  = photonTable;
    s.photonRadius = photonRadius;
    s.frameSeed = frameSeed;
    s.sunDisc = sunDisc; s.sunDiscDir = sunDiscDir; s.sunDiscCos = sunDiscCos;
    s.giMaxBounces = giMaxBounces; s.aerialDist = aerialDist;
    s.mediumDensity = mediumDensity; s.mediumAlbedo = mediumAlbedo; s.mediumG = mediumG; s.mediumMaxDist = mediumMaxDist;
    s.indirectClamp = indirectClamp; s.sampler = sampler;
    s.cloudCover = cloudCover; s.cloudBase = cloudBase; s.cloudTop = cloudTop; s.cloudSize = cloudSize;
    s.cloudDensity = cloudDensity; s.cloudMetres = cloudMetres; s.cloudOffset = cloudOffset;
    s.cloudSunDir = cloudSunDir; s.cloudSunCol = cloudSunCol;
    s.volumes = volumes.empty() ? 0 : &volumes[0];
    s.numVolumes = (int)volumes.size();
    s.volData = volData.empty() ? 0 : &volData[0];
    s.numVolData = (int)volData.size();
    s.lightTree = lightTree.empty() ? 0 : &lightTree[0];
    s.numLightTree = (int)lightTree.size();
    s.lightMask = lightMask.empty() ? 0 : &lightMask[0];
    s.numLightMask = (int)lightMask.size();
    s.extra = extra; s.velScale = velScale;
    s.numAov = lightGroups > 0 ? RT_AOV_GROUPS + lightGroups : (extra ? RT_AOV_EXTRA + 1 : RT_AOV_COUNT);
    s.inkWidth = inkWidth; s.inkColor = inkColor; s.inkCos = inkCos; s.fireLit = fireLit;
    s.lightDistant = lightDistant.empty() ? 0 : &lightDistant[0];
    s.numLightDistant = lightTree.empty() ? 0 : (int)lightDistant.size();
    s.fogs = fogs.empty() ? 0 : &fogs[0];
    s.numFogs = (int)(fogs.size() < RT_MAX_FOGS ? fogs.size() : RT_MAX_FOGS);
    s.firePts = firePts.empty() ? 0 : &firePts[0];
    s.numFirePts = (int)firePts.size();
    s.emitTris   = emitTris.empty() ? 0 : &emitTris[0];
    s.emitCdf    = emitCdf.empty() ? 0 : &emitCdf[0];
    s.numEmit    = (int)emitTris.size();
    s.emitTotal  = emitTotal;
    s.iesData    = iesData.empty() ? 0 : &iesData[0];
    s.numIesData = (int)iesData.size();
    s.exposure   = exposure;
    s.numTris    = (int)tris.size();
    s.numNodes   = (int)cnodes.size();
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
    if ((envMode != RT_ENV_LATLONG && envMode != RT_ENV_SKYLIGHT) || envW <= 0 || envH <= 0) return;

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
// Texture compression (BC1 / BC3, 4x4 blocks)
//---------------------------------------------------------------------
namespace {

inline unsigned int To565(float r, float g, float b)
{
    int R = (int)(r * 31.0f / 255.0f + 0.5f), G = (int)(g * 63.0f / 255.0f + 0.5f), B = (int)(b * 31.0f / 255.0f + 0.5f);
    R = R < 0 ? 0 : (R > 31 ? 31 : R); G = G < 0 ? 0 : (G > 63 ? 63 : G); B = B < 0 ? 0 : (B > 31 ? 31 : B);
    return (unsigned int)((R << 11) | (G << 5) | B);
}
inline void From565(unsigned int c, float* o)
{
    o[0] = ((c >> 11) & 31) * 255.0f / 31.0f; o[1] = ((c >> 5) & 63) * 255.0f / 63.0f; o[2] = (c & 31) * 255.0f / 31.0f;
}

// Colour block (16 texels, RGB 0..255) -> two words, always in the
// 4-colour mode (c0 > c1), which BC3 needs and BC1 allows.
static void EncodeColour(const float px[16][3], unsigned int* out)
{
    float mean[3] = { 0, 0, 0 };
    for (int i = 0; i < 16; i++) for (int c = 0; c < 3; c++) mean[c] += px[i][c] / 16.0f;
    float cov[6] = { 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 16; i++)
    {
        float d[3] = { px[i][0] - mean[0], px[i][1] - mean[1], px[i][2] - mean[2] };
        cov[0] += d[0] * d[0]; cov[1] += d[0] * d[1]; cov[2] += d[0] * d[2];
        cov[3] += d[1] * d[1]; cov[4] += d[1] * d[2]; cov[5] += d[2] * d[2];
    }
    // Principal axis by power iteration.
    float ax[3] = { 0.577f, 0.577f, 0.577f };
    for (int it = 0; it < 8; it++)
    {
        float n[3] = { cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2],
                       cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2],
                       cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2] };
        float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l < 1e-6f) break;
        ax[0] = n[0] / l; ax[1] = n[1] / l; ax[2] = n[2] / l;
    }
    float tmin = RT_INF, tmax = -RT_INF;
    for (int i = 0; i < 16; i++)
    {
        float t = (px[i][0] - mean[0]) * ax[0] + (px[i][1] - mean[1]) * ax[1] + (px[i][2] - mean[2]) * ax[2];
        if (t < tmin) tmin = t;
        if (t > tmax) tmax = t;
    }
    unsigned int c0 = To565(mean[0] + ax[0] * tmax, mean[1] + ax[1] * tmax, mean[2] + ax[2] * tmax);
    unsigned int c1 = To565(mean[0] + ax[0] * tmin, mean[1] + ax[1] * tmin, mean[2] + ax[2] * tmin);
    for (int pass = 0; pass < 2; pass++)
    {
        if (c0 < c1) { unsigned int t = c0; c0 = c1; c1 = t; }
        float e[4][3];
        From565(c0, e[0]); From565(c1, e[1]);
        for (int c = 0; c < 3; c++) { e[2][c] = (2 * e[0][c] + e[1][c]) / 3.0f; e[3][c] = (e[0][c] + 2 * e[1][c]) / 3.0f; }
        unsigned int idx = 0;
        int sel[16];
        for (int i = 0; i < 16; i++)
        {
            int best = 0; float bd = RT_INF;
            for (int k = 0; k < 4; k++)
            {
                float dr = px[i][0] - e[k][0], dg = px[i][1] - e[k][1], db = px[i][2] - e[k][2];
                float d = dr * dr * 0.3f + dg * dg * 0.59f + db * db * 0.11f;
                if (d < bd) { bd = d; best = k; }
            }
            sel[i] = best;
            idx |= (unsigned int)best << (2 * i);
        }
        if (c0 == c1) idx = 0;
        out[0] = c0 | (c1 << 16);
        out[1] = idx;
        if (pass == 1 || c0 == c1) break;
        // Least-squares refit of the two end colours to the chosen shades.
        static const float wt[4] = { 1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f };
        float aa = 0, bb = 0, ab = 0, ax0[3] = { 0, 0, 0 }, bx[3] = { 0, 0, 0 };
        for (int i = 0; i < 16; i++)
        {
            float a = wt[sel[i]], b = 1.0f - a;
            aa += a * a; bb += b * b; ab += a * b;
            for (int c = 0; c < 3; c++) { ax0[c] += a * px[i][c]; bx[c] += b * px[i][c]; }
        }
        float det = aa * bb - ab * ab;
        if (fabsf(det) < 1e-6f) break;
        float p0[3], p1[3];
        for (int c = 0; c < 3; c++)
        {
            p0[c] = (ax0[c] * bb - bx[c] * ab) / det;
            p1[c] = (bx[c] * aa - ax0[c] * ab) / det;
        }
        c0 = To565(p0[0], p0[1], p0[2]);
        c1 = To565(p1[0], p1[1], p1[2]);
    }
}

// Alpha block (16 values 0..255) -> two words (8-alpha mode).
static void EncodeAlpha(const float a[16], unsigned int* out)
{
    float lo = 255.0f, hi = 0.0f;
    for (int i = 0; i < 16; i++) { if (a[i] < lo) lo = a[i]; if (a[i] > hi) hi = a[i]; }
    int a0 = (int)(hi + 0.5f), a1 = (int)(lo + 0.5f);
    unsigned long long bits = 0;
    if (a0 > a1)
    {
        float v[8];
        v[0] = (float)a0; v[1] = (float)a1;
        for (int k = 2; k < 8; k++) v[k] = ((8 - k) * a0 + (k - 1) * a1) / 7.0f;
        for (int i = 0; i < 16; i++)
        {
            int best = 0; float bd = RT_INF;
            for (int k = 0; k < 8; k++) { float d = fabsf(a[i] - v[k]); if (d < bd) { bd = d; best = k; } }
            bits |= (unsigned long long)best << (3 * i);
        }
    }
    unsigned long long w = (unsigned long long)a0 | ((unsigned long long)a1 << 8) | (bits << 16);
    out[0] = (unsigned int)(w & 0xffffffffu);
    out[1] = (unsigned int)(w >> 32);
}

} // namespace

// Words one level of texture t takes in texels.
static size_t LevelWords(const RtTexture& t, int l)
{
    int w = t.width >> l, h = t.height >> l;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (t.flags & (RT_TEX_BC1 | RT_TEX_BC3))
        return (size_t)((w + 3) / 4) * ((h + 3) / 4) * ((t.flags & RT_TEX_BC3) ? 4 : 2);
    return (size_t)w * h;
}

// One texture's compressed levels (offsets relative to its own words).
struct CompressJob : ParallelJob
{
    const std::vector<unsigned int>* texels;
    const RtTexture* src;
    RtTexture dst;
    std::vector<unsigned int> words;
    void Run()
    {
        const RtTexture& t = *src;
        const std::vector<unsigned int>& texels = *this->texels;
        std::vector<unsigned int>& out = words;
        RtTexture& nt = dst;
        nt = t;
        // Any transparency -> BC3, else BC1.
        bool alpha = false;
        size_t n0 = (size_t)t.width * t.height;
        for (size_t i = 0; i < n0 && !alpha; i++) alpha = (texels[t.offset[0] + i] >> 24) < 255;
        nt.flags |= alpha ? RT_TEX_BC3 : RT_TEX_BC1;
        for (int l = 0; l < t.levels; l++)
        {
            int src = t.offset[l];
            nt.offset[l] = (int)out.size();
            int w = t.width >> l, h = t.height >> l;
            if (w < 1) w = 1;
            if (h < 1) h = 1;
            bool bc3 = (nt.flags & RT_TEX_BC3) != 0;
            for (int by = 0; by < (h + 3) / 4; by++)
                for (int bx = 0; bx < (w + 3) / 4; bx++)
                {
                    float px[16][3], a[16];
                    for (int j = 0; j < 16; j++)
                    {
                        int x = bx * 4 + (j & 3), y = by * 4 + (j >> 2);
                        if (x >= w) x = w - 1;
                        if (y >= h) y = h - 1;
                        unsigned int p = texels[src + y * w + x];
                        px[j][0] = (float)(p & 255); px[j][1] = (float)((p >> 8) & 255); px[j][2] = (float)((p >> 16) & 255);
                        a[j] = (float)(p >> 24);
                    }
                    unsigned int blk[4];
                    if (bc3)
                    {
                        EncodeAlpha(a, blk);
                        EncodeColour(px, blk + 2);
                        out.insert(out.end(), blk, blk + 4);
                    }
                    else
                    {
                        EncodeColour(px, blk);
                        out.insert(out.end(), blk, blk + 2);
                    }
                }
        }
    }
};


int RtSceneData::CompressTextures(const std::vector<unsigned char>& keep)
{
    // Compress each texture on its own thread (largest first), then pack.
    std::vector<CompressJob> jobs(textures.size());
    std::vector<CompressJob*> todo;
    for (size_t ti = 0; ti < textures.size(); ti++)
    {
        jobs[ti].texels = &texels;
        jobs[ti].src = &textures[ti];
        bool skip = (ti < keep.size() && keep[ti]) || (textures[ti].flags & (RT_TEX_BC1 | RT_TEX_BC3));
        if (!skip) todo.push_back(&jobs[ti]);
    }
    struct BySize
    {
        bool operator()(const CompressJob* a, const CompressJob* b) const
        { return (size_t)a->src->width * a->src->height > (size_t)b->src->width * b->src->height; }
    };
    std::sort(todo.begin(), todo.end(), BySize());
    std::vector<ParallelJob*> pj(todo.begin(), todo.end());
    RunParallel(pj);

    std::vector<unsigned int> out;
    int done = 0;
    for (size_t ti = 0; ti < textures.size(); ti++)
    {
        RtTexture& t = textures[ti];
        size_t base = out.size();
        if (!jobs[ti].words.empty())
        {
            RtTexture nt = jobs[ti].dst;
            for (int l = 0; l < nt.levels; l++) nt.offset[l] += (int)base;
            out.insert(out.end(), jobs[ti].words.begin(), jobs[ti].words.end());
            std::vector<unsigned int>().swap(jobs[ti].words);
            t = nt;
            done++;
        }
        else
        {
            RtTexture nt = t;
            for (int l = 0; l < t.levels; l++)
            {
                size_t cnt = LevelWords(t, l);
                nt.offset[l] = (int)out.size();
                out.insert(out.end(), texels.begin() + t.offset[l], texels.begin() + t.offset[l] + cnt);
            }
            t = nt;
        }
    }
    texels.swap(out);
    return done;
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
            for (int l = from; l < t.levels; l++) s += LevelWords(t, l);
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
            size_t cnt = LevelWords(t, l + k);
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
    b += (tris.size() + meshTris.size()) * (sizeof(RtTri) + sizeof(RtTriShade));
    b += (uvs.size() + meshUvs.size()) * sizeof(RtTriUV) + (colors.size() + meshColors.size()) * sizeof(RtTriColor);
    // Before BuildBVH, count about one node per two triangles.
    b += (nodes.empty() ? (tris.size() + meshTris.size()) / 2 : nodes.size()) * sizeof(RtCNode);
    b += instances.size() * sizeof(RtInstance) + (tlas.empty() ? instances.size() : tlas.size()) * sizeof(RtCNode);
    b += motions.size() * sizeof(RtInstMotion);
    b += matExtra.size() * sizeof(RtMatExtra);
    b += (deformTris.size() + meshTrisClose.size()) * sizeof(RtTri);
    b += materials.size() * sizeof(RtMaterial) + lights.size() * sizeof(RtLight);
    b += procOps.size() * sizeof(RtProcOp) + objects.size() * sizeof(RtObject);
    b += (emitCdf.size() + iesData.size()) * sizeof(float) + emitTris.size() * sizeof(int);
    b += textures.size() * sizeof(RtTexture) + texels.size() * sizeof(unsigned int);
    b += envTexels.size() * sizeof(float);
    b += photons.size() * sizeof(RtPhoton) + photonCells.size() * sizeof(int);
    b += (envMarginal.size() + envConditional.size()) * sizeof(float);
    b += volData.size() + volumes.size() * sizeof(RtVolume) + lightTree.size() * sizeof(RtLightNode);
    return b;
}

//---------------------------------------------------------------------
// Voxel volumes
//---------------------------------------------------------------------
bool RtSceneData::AddVolume(RtVolume v, const std::vector<unsigned char>& voxels, int nx, int ny, int nz)
{
    if (nx < 1 || ny < 1 || nz < 1 || voxels.size() != (size_t)nx * ny * nz * 2) return false;
    v.nx = nx; v.ny = ny; v.nz = nz;
    v.bx = (nx + 7) / 8; v.by = (ny + 7) / 8; v.bz = (nz + 7) / 8;
    const size_t blocks = (size_t)v.bx * v.by * v.bz * 2;
    if (volData.size() + voxels.size() + blocks > 0x7fff0000u) return false;
    v.dataOffset = (int)volData.size();
    v.blockOffset = (int)(volData.size() + voxels.size());
    volData.insert(volData.end(), voxels.begin(), voxels.end());
    volData.resize(volData.size() + blocks, 0);
    unsigned char* b = &volData[v.blockOffset];
    const unsigned char* c = &voxels[0];
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++, c += 2)
            {
                if (!c[0] && !c[1]) continue;
                // Also the blocks next to the voxel: a sample can reach one over.
                for (int bk = (k > 0 ? k - 1 : 0) / 8; bk <= (k + 1) / 8 && bk < v.bz; bk++)
                    for (int bj = (j > 0 ? j - 1 : 0) / 8; bj <= (j + 1) / 8 && bj < v.by; bj++)
                        for (int bi = (i > 0 ? i - 1 : 0) / 8; bi <= (i + 1) / 8 && bi < v.bx; bi++)
                        {
                            unsigned char* q = b + (((size_t)bk * v.by + bj) * v.bx + bi) * 2;
                            if (c[0] > q[0]) q[0] = c[0];
                            if (c[1] > q[1]) q[1] = c[1];
                        }
            }
    volumes.push_back(v);
    return true;
}

const char* RtReadGrv(const char* path, std::vector<unsigned char>& voxels, int n[3], float box[6])
{
    FILE* f = fopen(path, "rb");
    if (!f) return "can't open the file";
    char magic[4];
    const char* err = NULL;
    if (fread(magic, 4, 1, f) != 1 || memcmp(magic, "GRV1", 4) != 0) err = "not a GPU Render voxel file";
    else if (fread(n, sizeof(int), 3, f) != 3 || fread(box, sizeof(float), 6, f) != 6) err = "the file is cut short";
    else if (n[0] < 1 || n[1] < 1 || n[2] < 1 || n[0] > 2048 || n[1] > 2048 || n[2] > 2048
             || (double)n[0] * n[1] * n[2] > 5e8 || !(box[3] > box[0]) || !(box[4] > box[1]) || !(box[5] > box[2]))
        err = "bad size in the file";
    // (Not a number, infinite: by the bits, /fp:fast compiles such comparisons away.)
    for (int i = 0; i < 6 && !err; i++)
    {
        unsigned int u;
        memcpy(&u, &box[i], 4);
        if ((u & 0x7f800000u) == 0x7f800000u) err = "bad size in the file";
    }
    if (!err)
    {
        voxels.resize((size_t)n[0] * n[1] * n[2] * 2);
        if (fread(&voxels[0], voxels.size(), 1, f) != 1) err = "the file is cut short";
    }
    fclose(f);
    return err;
}

bool RtVoxelizePoints(const float* xyz, const float* radii, const float* heat, int n, float& voxel, int maxVoxels,
                      std::vector<unsigned char>& voxels, int dim[3], float origin[3])
{
    if (n < 1 || voxel <= 0.0f) return false;
    float lo[3] = { RT_INF, RT_INF, RT_INF }, hi[3] = { -RT_INF, -RT_INF, -RT_INF };
    for (int i = 0; i < n; i++)
        for (int a = 0; a < 3; a++)
        {
            float x = xyz[i * 3 + a], r = radii[i];
            if (x - r < lo[a]) lo[a] = x - r;
            if (x + r > hi[a]) hi[a] = x + r;
        }
    double vol = 1.0;
    for (int a = 0; a < 3; a++)
    {
        if (!(hi[a] > lo[a]) || !(hi[a] - lo[a] < 1e20f)) return false;
        vol *= (double)(hi[a] - lo[a]);
    }
    // At most maxVoxels, and at most 1024 along a side.
    float need = (float)pow(vol / (maxVoxels > 1000 ? maxVoxels : 1000), 1.0 / 3.0);
    if (voxel < need) voxel = need;
    for (int a = 0; a < 3; a++) if (voxel < (hi[a] - lo[a]) / 1000.0f) voxel = (hi[a] - lo[a]) / 1000.0f;
    for (int a = 0; a < 3; a++)
    {
        origin[a] = lo[a] - voxel;
        dim[a] = (int)((hi[a] - lo[a]) / voxel) + 3;
    }
    const size_t cells = (size_t)dim[0] * dim[1] * dim[2];
    std::vector<float> D(cells, 0.0f), H(heat ? cells : 0, 0.0f);
    for (int i = 0; i < n; i++)
    {
        const float* p = xyz + i * 3;
        // A ball smaller than a voxel keeps its amount of smoke.
        float r = radii[i], amount = 1.0f;
        if (r < voxel) { amount = r * r * r / (voxel * voxel * voxel); r = voxel; }
        int a0[3], a1[3];
        for (int a = 0; a < 3; a++)
        {
            a0[a] = (int)((p[a] - r - origin[a]) / voxel); if (a0[a] < 0) a0[a] = 0;
            a1[a] = (int)((p[a] + r - origin[a]) / voxel); if (a1[a] >= dim[a]) a1[a] = dim[a] - 1;
        }
        for (int k = a0[2]; k <= a1[2]; k++)
            for (int j = a0[1]; j <= a1[1]; j++)
                for (int l = a0[0]; l <= a1[0]; l++)
                {
                    float x = origin[0] + (l + 0.5f) * voxel - p[0], y = origin[1] + (j + 0.5f) * voxel - p[1],
                          z = origin[2] + (k + 0.5f) * voxel - p[2];
                    float q = 1.0f - (x * x + y * y + z * z) / (r * r);
                    if (q <= 0.0f) continue;
                    size_t c = ((size_t)k * dim[1] + j) * dim[0] + l;
                    D[c] += amount * q * q;
                    if (heat && heat[i] * q > H[c]) H[c] = heat[i] * q;
                }
    }
    voxels.resize(cells * 2);
    for (size_t c = 0; c < cells; c++)
    {
        // Overlapping balls fill up smoothly: 1 - e^-density.
        voxels[c * 2] = (unsigned char)(255.0f * (1.0f - expf(-D[c])) + 0.5f);
        voxels[c * 2 + 1] = heat ? (unsigned char)(255.0f * rtClamp01(H[c]) + 0.5f) : 0;
    }
    return true;
}

//---------------------------------------------------------------------
// Light tree
//---------------------------------------------------------------------
namespace {
struct LightAxisLess
{
    const std::vector<RtLight>& l; int axis;
    LightAxisLess(const std::vector<RtLight>& lights, int a) : l(lights), axis(a) {}
    static float C(RtVec3 v, int a) { return a == 0 ? v.x : (a == 1 ? v.y : v.z); }
    bool operator()(int a, int b) const
    {
        float x = C(l[a].pos, axis), y = C(l[b].pos, axis);
        return x < y || (x == y && a < b);
    }
};
}

namespace {
struct FireCell { RtVec3 pos; RtVec3 power; float w, extra; int b[3]; };   // extra: spread inside the cell, squared; b: its block
struct FireCellLess
{
    int axis;
    bool operator()(const FireCell& a, const FireCell& b) const
    {
        return axis == 0 ? a.pos.x < b.pos.x : (axis == 1 ? a.pos.y < b.pos.y : a.pos.z < b.pos.z);
    }
};
// A range of cells as one light: power-weighted centre and radius.
struct FireGroup
{
    size_t first, last;
    RtVec3 mean, var, power;
    float w;
    void Sum(const std::vector<FireCell>& c)
    {
        mean = var = power = rtV(0.0f, 0.0f, 0.0f); w = 0.0f;
        float ex = 0.0f;
        for (size_t i = first; i < last; i++)
        {
            power = power + c[i].power; w += c[i].w; ex += c[i].extra * c[i].w;
            mean = mean + c[i].pos * c[i].w;
        }
        float k = w > 0.0f ? 1.0f / w : 0.0f;
        mean = mean * k; ex *= k;
        for (size_t i = first; i < last; i++) { RtVec3 d = c[i].pos - mean; var = var + d * d * (c[i].w * k); }
        var = var + rtV(ex, ex, ex);
    }
};
}

int RtSceneData::AddFireLights(float mult, bool mixer)
{
    std::vector<RtLight> add;
    const float kPi = 3.14159265358979f;
    RtLight L0;
    memset((void*)&L0, 0, sizeof(L0));
    L0.type = RT_LIGHT_OMNI; L0.shape = RT_SHAPE_SPHERE; L0.shadows = 1; L0.overshoot = 1;
    L0.excl = L0.projTex = L0.group = -1; L0.shDens = 1.0f; L0.dir = rtV(0.0f, 0.0f, -1.0f);
    L0.decay = 3; L0.decayRadius = 1.0f;
    for (size_t k = 0; k < volumes.size(); k++)
    {
        const RtVolume& v = volumes[k];
        if (v.fire <= 0.0f) continue;
        // voxel -> world: the inverse of w2g.
        const float* m = v.w2g;
        float c00 = m[5] * m[10] - m[6] * m[9], c01 = m[6] * m[8] - m[4] * m[10], c02 = m[4] * m[9] - m[5] * m[8];
        float det = m[0] * c00 + m[1] * c01 + m[2] * c02;
        if (fabsf(det) < 1e-30f) continue;
        float id = 1.0f / det;
        RtVec3 gx = rtV(c00, c01, c02) * id;
        RtVec3 gy = rtV(m[2] * m[9] - m[1] * m[10], m[0] * m[10] - m[2] * m[8], m[1] * m[8] - m[0] * m[9]) * id;
        RtVec3 gz = rtV(m[1] * m[6] - m[2] * m[5], m[2] * m[4] - m[0] * m[6], m[0] * m[5] - m[1] * m[4]) * id;
        RtVec3 tr = rtV(m[3], m[7], m[11]);
        const float vol = fabsf(id);                       // of one voxel, in scene units
        RtVec3 col[256];
        for (int h = 0; h < 256; h++)
            col[h] = rtFireColor(v.fireLow + (v.fireHigh - v.fireLow) * h / 255.0f) * (v.fire * h / 255.0f * vol);
        std::vector<FireCell> cells;
        for (int bz = 0; bz < v.bz; bz++)
            for (int by = 0; by < v.by; by++)
                for (int bx = 0; bx < v.bx; bx++)
                {
                    if (!volData[v.blockOffset + (((size_t)bz * v.by + by) * v.bx + bx) * 2 + 1]) continue;
                    FireCell c;
                    c.pos = c.power = rtV(0.0f, 0.0f, 0.0f); c.w = 0.0f;
                    c.b[0] = bx; c.b[1] = by; c.b[2] = bz;
                    int x1 = bx * 8 + 8 < v.nx ? bx * 8 + 8 : v.nx, y1 = by * 8 + 8 < v.ny ? by * 8 + 8 : v.ny, z1 = bz * 8 + 8 < v.nz ? bz * 8 + 8 : v.nz;
                    for (int z = bz * 8; z < z1; z++)
                        for (int y = by * 8; y < y1; y++)
                            for (int x = bx * 8; x < x1; x++)
                            {
                                int h = volData[v.dataOffset + (((size_t)z * v.ny + y) * v.nx + x) * 2 + 1];
                                if (!h) continue;
                                float w = col[h].x + col[h].y + col[h].z;
                                c.power = c.power + col[h]; c.w += w;
                                c.pos = c.pos + rtV(x + 0.5f, y + 0.5f, z + 0.5f) * w;
                            }
                    if (c.w <= 0.0f) continue;
                    RtVec3 g = c.pos * (1.0f / c.w) - tr;
                    c.pos = gx * g.x + gy * g.y + gz * g.z;
                    c.extra = 5.0f * powf(vol, 2.0f / 3.0f);
                    cells.push_back(c);
                }
        if (cells.empty()) continue;
        // Split where the most light is spread the widest, up to eight parts.
        std::vector<FireGroup> gr(1);
        gr[0].first = 0; gr[0].last = cells.size(); gr[0].Sum(cells);
        while (gr.size() < 8)
        {
            int best = -1; float bs = 0.0f;
            for (size_t i = 0; i < gr.size(); i++)
            {
                float s = gr[i].w * rtMax3(gr[i].var);
                if (gr[i].last - gr[i].first >= 8 && s > bs) { bs = s; best = (int)i; }
            }
            if (best < 0) break;
            FireGroup a = gr[best], b;
            FireCellLess less;
            less.axis = a.var.x >= a.var.y && a.var.x >= a.var.z ? 0 : (a.var.y >= a.var.z ? 1 : 2);
            std::sort(cells.begin() + a.first, cells.begin() + a.last, less);
            float half = 0.0f; size_t cut = a.first;
            while (cut + 1 < a.last - 1 && half < 0.5f * a.w) half += cells[cut++].w;
            if (cut == a.first) cut++;
            b.first = cut; b.last = a.last; a.last = cut;
            a.Sum(cells); b.Sum(cells);
            gr[best] = a; gr.push_back(b);
        }
        for (size_t i = 0; i < gr.size(); i++)
        {
            RtLight L = L0;
            L.pos = gr[i].mean;
            L.color = gr[i].power * (mult / kPi);
            L.radius = sqrtf((gr[i].var.x + gr[i].var.y + gr[i].var.z) / 3.0f) * 1.3f;
            L.minDist = rtMaxf(L.radius, 1e-3f);
            // The light comes from the glowing voxels themselves: a set of spots
            // spread evenly over their brightness, so smoke around and between
            // them dims it as it dims the fire that is seen.
            const int spots = 512;
            L.firePt = (int)firePts.size(); L.fireNum = spots;
            unsigned int rng = rtHash((unsigned int)(k * 8 + i) + 77u);
            float sum = 0.0f; int done = 0;
            for (size_t c = gr[i].first; c < gr[i].last; c++)
            {
                sum += cells[c].w;
                const int* b = cells[c].b;
                int e[3] = { b[0] * 8 + 8 < v.nx ? b[0] * 8 + 8 : v.nx, b[1] * 8 + 8 < v.ny ? b[1] * 8 + 8 : v.ny, b[2] * 8 + 8 < v.nz ? b[2] * 8 + 8 : v.nz };
                while (done < spots && ((done + 0.5f) / spots * gr[i].w <= sum || c + 1 == gr[i].last))
                {
                    // One voxel of this block, by its brightness.
                    float want = rtRand(rng) * cells[c].w, at = 0.0f;
                    RtVec3 q = rtV(0.0f, 0.0f, 0.0f);
                    for (int z = b[2] * 8; z < e[2] && at <= want; z++)
                        for (int y = b[1] * 8; y < e[1] && at <= want; y++)
                            for (int x = b[0] * 8; x < e[0] && at <= want; x++)
                            {
                                int h = volData[v.dataOffset + (((size_t)z * v.ny + y) * v.nx + x) * 2 + 1];
                                if (!h) continue;
                                at += col[h].x + col[h].y + col[h].z;
                                q = rtV((float)x, (float)y, (float)z);
                            }
                    q = q + rtV(rtRand(rng), rtRand(rng), rtRand(rng)) - tr;
                    firePts.push_back(gx * q.x + gy * q.y + gz * q.z);
                    done++;
                }
            }
            L.radius = 1.5f * powf(vol, 1.0f / 3.0f);
            if (rtMax3(L.color) > 0.0f) add.push_back(L);
        }
        fireLit = 1;
    }
    // Fire Effect: how bright each gizmo's fire looks from six sides.
    for (size_t k = 0; k < fogs.size(); k++)
    {
        if (fogs[k].type != RT_FOG_FIRE) continue;
        for (int g = 0; g < fogs[k].numGizmos; g++)
        {
            RtFog f = fogs[k];
            f.gizmos[0] = fogs[k].gizmos[g]; f.numGizmos = 1;
            const RtFogGizmo& z = f.gizmos[0];
            // world = (local - t) R^-1, for the row-vector matrix R = r0, r1, r2.
            RtVec3 i0 = rtCross(z.r1, z.r2), i1 = rtCross(z.r2, z.r0), i2 = rtCross(z.r0, z.r1);
            float det = rtDot(z.r0, i0);
            if (fabsf(det) < 1e-30f) continue;
            RtVec3 lc = rtV(0.0f, 0.0f, z.shape == 0 ? 0.35f * z.a : 0.4f * z.c) - z.t;
            RtVec3 c = rtV(rtDot(lc, i0), rtDot(lc, i1), rtDot(lc, i2)) * (1.0f / det);
            float sc = powf(fabsf(1.0f / det), 1.0f / 3.0f);
            float R = sc * (z.shape == 0 ? z.a : rtMaxf(rtMaxf(z.a, z.shape == 1 ? z.b : z.a), 0.5f * z.c)) * 1.2f;
            RtVec3 sum = rtV(0.0f, 0.0f, 0.0f);
            const int n = 10;
            for (int a = 0; a < 6; a++)
            {
                RtVec3 d = rtV(a / 2 == 0 ? 1.0f : 0.0f, a / 2 == 1 ? 1.0f : 0.0f, a / 2 == 2 ? 1.0f : 0.0f);
                if (a & 1) d = -d;
                RtVec3 T, B;
                rtBasis(d, T, B);
                for (int i = 0; i < n * n; i++)
                {
                    float x = ((i % n) + 0.5f) / n * 2.0f - 1.0f, y = ((i / n) + 0.5f) / n * 2.0f - 1.0f;
                    sum = sum + rtFireGlow(f, c + (T * x + B * y - d * 1.2f) * R, d, 2.4f * R, 0.5f);
                }
            }
            RtLight L = L0;
            L.pos = c;
            L.color = sum * (4.0f * R * R / (6.0f * n * n) * mult / kPi);
            L.radius = 0.35f * R;
            L.minDist = 0.5f * R;
            if (rtMax3(L.color) > 0.0f) add.push_back(L);
        }
    }
    if (mixer && !add.empty())
    {
        int g = (int)groupNames.size();
        if (g >= RT_MAX_GROUPS) { g = RT_MAX_GROUPS - 1; groupNames[g] = "Other lights, fire"; groupNodes[g] = 0; }
        else { groupNames.push_back("Fire"); groupNodes.push_back(0); }
        for (size_t i = 0; i < add.size(); i++) add[i].group = g;
    }
    lights.insert(lights.end(), add.begin(), add.end());
    return (int)add.size();
}

void RtSceneData::BuildLightTree(int minLights)
{
    lightTree.clear();
    lightDistant.clear();
    if ((int)lights.size() < minLights) return;
    std::vector<int> id;
    for (int i = 0; i < (int)lights.size(); i++)
        if (lights[i].type == RT_LIGHT_DIRECT) lightDistant.push_back(i);
        else id.push_back(i);
    if ((int)id.size() < minLights) { lightDistant.clear(); return; }

    struct Work { int node, first, count; };
    std::vector<Work> todo;
    Work w0 = { 0, 0, (int)id.size() };
    todo.push_back(w0);
    lightTree.resize(1);
    lightTree.reserve(id.size() * 2);
    for (size_t t = 0; t < todo.size(); t++)
    {
        Work w = todo[t];
        RtLightNode n;
        n.bmin = rtV(RT_INF, RT_INF, RT_INF); n.bmax = -n.bmin;
        n.even = n.decay = 0.0f; n.left = n.right = -1;
        for (int i = w.first; i < w.first + w.count; i++)
        {
            n.bmin = rtVMin(n.bmin, lights[id[i]].pos);
            n.bmax = rtVMax(n.bmax, lights[id[i]].pos);
            if (lights[id[i]].moving)
            {
                n.bmin = rtVMin(n.bmin, lights[id[i]].posB);
                n.bmax = rtVMax(n.bmax, lights[id[i]].posB);
            }
        }
        if (w.count == 1)
        {
            const RtLight& L = lights[id[w.first]];
            float b = fabsf(rtLuminance(L.color)) + 1e-9f, r = L.decayRadius > 0.0f ? L.decayRadius : 1.0f;
            if (L.useFarAtten && L.decay == 0) { n.decay = b * L.farEnd * L.farEnd; n.even = 0.01f * b; }
            else if (L.decay == 0) n.even = b;
            else { n.decay = b * r * r; n.even = L.decay == 1 ? 0.02f * b : 0.0f; }
            n.left = ~id[w.first];
        }
        else
        {
            RtVec3 e = n.bmax - n.bmin;
            int axis = e.x >= e.y && e.x >= e.z ? 0 : (e.y >= e.z ? 1 : 2);
            int half = w.count / 2;
            std::nth_element(id.begin() + w.first, id.begin() + w.first + half, id.begin() + w.first + w.count,
                             LightAxisLess(lights, axis));
            n.left = (int)lightTree.size(); n.right = n.left + 1;
            lightTree.resize(lightTree.size() + 2);
            Work a = { n.left, w.first, half }, b = { n.right, w.first + half, w.count - half };
            todo.push_back(a); todo.push_back(b);
        }
        lightTree[w.node] = n;
    }
    // Brightness upwards (children come after their parent).
    for (int i = (int)lightTree.size() - 1; i >= 0; i--)
        if (lightTree[i].left >= 0)
        {
            const RtLightNode &a = lightTree[lightTree[i].left], &b = lightTree[lightTree[i].right];
            lightTree[i].even = a.even + b.even;
            lightTree[i].decay = a.decay + b.decay;
        }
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
    // World triangles only: glowing instanced meshes still glow, but are
    // not sampled as lights.
    for (size_t i = 0; i < (size_t)numWorldTris && i < tris.size(); i++)
    {
        const RtMaterial& m = materials[tris[i].material];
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

//---------------------------------------------------------------------
// Caustics: the photon map
//---------------------------------------------------------------------
namespace {

// Photons of one light, numbers [first, first + count) of its share.
struct PhotonJob : ParallelJob
{
    const RtScene* s;
    const RtLight* L;
    int first, count, share;
    unsigned int seed;
    RtVec3 C;                  // the glass / mirror objects: centre and radius
    float R;
    std::vector<RtPhoton> out;
    void Run()
    {
        const float kPi = 3.14159265f;
        bool direct = L->type == RT_LIGHT_DIRECT;
        RtVec3 Lp = L->pos;
        // Where photons go: a cone round the objects (all round if the
        // light is among them), or a disc across them for a direct light.
        RtVec3 axis = direct ? rtNormalize(L->dir) : C - Lp;
        float dist = rtLength(axis);
        if (!direct && dist > 1e-6f) axis = axis * (1.0f / dist);
        float cosMax = (!direct && dist > R) ? sqrtf(1.0f - (R / dist) * (R / dist)) : -1.0f;
        float omega = 2.0f * kPi * (1.0f - cosMax);      // solid angle of the cone
        RtVec3 u = fabsf(axis.x) < 0.9f ? rtV(1.0f, 0.0f, 0.0f) : rtV(0.0f, 1.0f, 0.0f);
        u = rtNormalize(rtCross(axis, u));
        RtVec3 v = rtCross(axis, u);
        for (int j = first; j < first + count; j++)
        {
            unsigned int rng = rtHash(seed ^ rtHash((unsigned int)j * 0x9e3779b9u + (unsigned int)share));
            RtVec3 o, d;
            if (direct)
            {
                float rr = R * sqrtf(rtRand(rng)), ph = 2.0f * kPi * rtRand(rng);
                o = C - axis * (2.0f * R) + u * (rr * cosf(ph)) + v * (rr * sinf(ph));
                d = axis;
            }
            else
            {
                float cz = 1.0f - rtRand(rng) * (1.0f - cosMax);
                float sz = sqrtf(rtMaxf(0.0f, 1.0f - cz * cz)), ph = 2.0f * kPi * rtRand(rng);
                o = Lp;
                d = axis * cz + u * (sz * cosf(ph)) + v * (sz * sinf(ph));
            }
            RtVec3 P, thr;
            float len;
            if (!rtTracePhoton(*s, o, d, rng, P, thr, len)) continue;
            // The light's colour and fall-off as if the photon had gone
            // straight on for the whole path (cone, decay, IES); spread
            // over the cone's solid angle at that distance, or the disc.
            RtVec3 tl;
            float dd;
            RtVec3 virt = direct ? P : Lp + d * len;
            float att = rtLightSample(*s, *L, virt, 0.5f, 0.5f, tl, dd);
            if (att <= 0.0f) continue;
            float spread = direct ? kPi * R * R : omega * len * len;
            RtPhoton p;
            p.P = P;
            p.power = L->color * thr * (att * spread / (float)share);
            if (rtMax3(p.power) > 0.0f) out.push_back(p);
        }
    }
};

static bool CausticMaterial(const RtMaterial& m)
{
    if (m.refractAmt > 0.0f || m.reflectAmt > 0.0f) return true;
    return m.model == RT_MODEL_PBR && m.roughness < 0.22f && (m.metallic > 0.5f || m.transmission > 0.0f);
}

} // namespace

int RtSceneData::BuildPhotons(int count, float radius, unsigned int seed, int& sent, float& radiusUsed)
{
    photons.clear(); photonCells.clear(); photonTable = 0; photonRadius = 0.0f;
    sent = 0; radiusUsed = 0.0f;
    if (count <= 0 || lights.empty()) return 0;
    std::vector<char> caster(materials.size(), 0);
    bool any = false;
    for (size_t i = 0; i < materials.size(); i++)
        if (CausticMaterial(materials[i])) { caster[i] = 1; any = true; }
    if (!any) return 0;

    // Bounds of the glass and mirror triangles: world triangles, and
    // instances whose mesh has any (its box, transformed).
    RtVec3 bmin = rtV(1e30f, 1e30f, 1e30f), bmax = rtV(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < numWorldTris && i < (int)tris.size(); i++)
        if (caster[tris[i].material])
        {
            const RtTri& t = tris[i];
            RtVec3 c[3] = { t.v0, t.v0 + t.e1, t.v0 + t.e2 };
            for (int k = 0; k < 3; k++) { bmin = rtVMin(bmin, c[k]); bmax = rtVMax(bmax, c[k]); }
        }
    for (size_t k = 0; k < instances.size(); k++)
    {
        const RtInstance& I = instances[k];
        const MeshRange* mr = 0;
        for (size_t m = 0; m < meshes.size() && !mr; m++)
            if (meshes[m].root == I.root) mr = &meshes[m];
        if (!mr) continue;
        bool has = false;
        for (int i = mr->first; i < mr->first + mr->count && i < (int)tris.size() && !has; i++)
            has = caster[tris[i].material] != 0;
        if (!has) continue;
        for (int c = 0; c < 8; c++)
        {
            RtVec3 p = rtV((c & 1) ? mr->bmax.x : mr->bmin.x, (c & 2) ? mr->bmax.y : mr->bmin.y,
                           (c & 4) ? mr->bmax.z : mr->bmin.z);
            p = rtXform(I.o2w, p);
            bmin = rtVMin(bmin, p); bmax = rtVMax(bmax, p);
        }
    }
    if (bmax.x < bmin.x) return 0;
    RtVec3 C = (bmin + bmax) * 0.5f;
    float R = 0.5f * rtLength(bmax - bmin) + eps;

    // Photons per light by brightness. Only lights that cast shadows: a
    // light without shadows shines straight through the glass already.
    float total = 0.0f;
    for (size_t i = 0; i < lights.size(); i++)
        if (lights[i].shadows) total += rtMaxf(rtMax3(lights[i].color), 0.0f);
    if (total <= 0.0f) return 0;
    RtScene s = View();
    std::vector<PhotonJob> pj;
    const int chunk = 8192;
    for (size_t li = 0; li < lights.size(); li++)
    {
        if (!lights[li].shadows) continue;
        int share = (int)(count * (rtMaxf(rtMax3(lights[li].color), 0.0f) / total) + 0.5f);
        if (share <= 0) continue;
        sent += share;
        for (int f = 0; f < share; f += chunk)
        {
            PhotonJob j;
            j.s = 0; j.L = 0;               // set below (the vector may move)
            j.first = f; j.count = share - f < chunk ? share - f : chunk; j.share = share;
            j.seed = rtHash(seed + (unsigned int)li * 0x85ebca6bu);
            j.C = C; j.R = R;
            pj.push_back(j);
            pj.back().L = &lights[li];
        }
    }
    std::vector<ParallelJob*> jobs;
    for (size_t i = 0; i < pj.size(); i++) { pj[i].s = &s; jobs.push_back(&pj[i]); }
    RunParallel(jobs);
    std::vector<RtPhoton> all;
    for (size_t i = 0; i < pj.size(); i++) all.insert(all.end(), pj[i].out.begin(), pj[i].out.end());
    if (all.empty()) return 0;

    // Hash grid: cells 'radius' wide, a table of at least twice the photons.
    float r = radius > 0.0f ? radius : 0.02f * R;
    int table = 1024;
    while (table < 2 * (int)all.size() && table < (1 << 26)) table <<= 1;
    float inv = 1.0f / r;
    std::vector<unsigned int> slot(all.size());
    std::vector<int> cells(table + 1, 0);
    for (size_t i = 0; i < all.size(); i++)
    {
        slot[i] = rtPhotonHash((int)floorf(all[i].P.x * inv), (int)floorf(all[i].P.y * inv),
                               (int)floorf(all[i].P.z * inv), table);
        cells[slot[i] + 1]++;
    }
    for (int h = 0; h < table; h++) cells[h + 1] += cells[h];
    photons.resize(all.size());
    std::vector<int> fill(cells.begin(), cells.end() - 1);
    for (size_t i = 0; i < all.size(); i++) photons[fill[slot[i]]++] = all[i];
    photonCells.swap(cells);
    photonTable = table;
    photonRadius = r;
    radiusUsed = r;
    return (int)photons.size();
}
