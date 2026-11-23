/**********************************************************************
    rtcore.h - GPU Render ray tracing core

    Plain data structures and inline tracing functions, written so the
    same code compiles both as ordinary C++ (CPU renderer, denoiser guide,
    VS2005) and as CUDA device code (gpukernel.cu). Keep it free of Max
    SDK types, STL and virtual functions.

    Contents: BVH traversal, textures and procedural map programs,
    Standard / PBR (GGX) / V-Ray / blend materials, lights (area, IES,
    glowing triangles), environment importance sampling, and the path
    tracer (rtShadeRay) with exposure.

    Conventions follow 3ds Max: row vectors, camera looks down -Z,
    X right, Y up.
 **********************************************************************/
#ifndef RTCORE_H
#define RTCORE_H

#include <math.h>

#ifdef __CUDACC__
#define RT_FUNC __host__ __device__ __forceinline__
#define RT_FUNC_CALL __host__ __device__ __noinline__   // real call: keeps big, rarely-hot code out of line
#else
// Plain inline on the CPU: forcing everything inline makes the VS2005
// optimiser hang on the large shading function.
#define RT_FUNC inline
#define RT_FUNC_CALL inline
#endif

#define RT_INF 1e30f

//---------------------------------------------------------------------
// Vector math
//---------------------------------------------------------------------
struct RtVec3 { float x, y, z; };

RT_FUNC RtVec3 rtV(float x, float y, float z) { RtVec3 r; r.x = x; r.y = y; r.z = z; return r; }
RT_FUNC RtVec3 operator+(RtVec3 a, RtVec3 b) { return rtV(a.x + b.x, a.y + b.y, a.z + b.z); }
RT_FUNC RtVec3 operator-(RtVec3 a, RtVec3 b) { return rtV(a.x - b.x, a.y - b.y, a.z - b.z); }
RT_FUNC RtVec3 operator-(RtVec3 a)           { return rtV(-a.x, -a.y, -a.z); }
RT_FUNC RtVec3 operator*(RtVec3 a, float s)  { return rtV(a.x * s, a.y * s, a.z * s); }
RT_FUNC RtVec3 operator*(float s, RtVec3 a)  { return rtV(a.x * s, a.y * s, a.z * s); }
RT_FUNC RtVec3 operator*(RtVec3 a, RtVec3 b) { return rtV(a.x * b.x, a.y * b.y, a.z * b.z); }
RT_FUNC float  rtDot(RtVec3 a, RtVec3 b)     { return a.x * b.x + a.y * b.y + a.z * b.z; }
RT_FUNC RtVec3 rtCross(RtVec3 a, RtVec3 b)
{
    return rtV(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
RT_FUNC float  rtLength(RtVec3 a)            { return sqrtf(rtDot(a, a)); }
RT_FUNC RtVec3 rtNormalize(RtVec3 a)
{
    float l = rtLength(a);
    return l > 0.0f ? a * (1.0f / l) : rtV(0.0f, 0.0f, 1.0f);
}
RT_FUNC float  rtMinf(float a, float b) { return a < b ? a : b; }
RT_FUNC float  rtMaxf(float a, float b) { return a > b ? a : b; }
RT_FUNC float  rtClamp01(float a) { return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a); }
RT_FUNC float  rtMax3(RtVec3 v) { return rtMaxf(v.x, rtMaxf(v.y, v.z)); }
RT_FUNC RtVec3 rtVMin(RtVec3 a, RtVec3 b) { return rtV(rtMinf(a.x, b.x), rtMinf(a.y, b.y), rtMinf(a.z, b.z)); }
RT_FUNC RtVec3 rtVMax(RtVec3 a, RtVec3 b) { return rtV(rtMaxf(a.x, b.x), rtMaxf(a.y, b.y), rtMaxf(a.z, b.z)); }
RT_FUNC float  rtSmoothstep(float e0, float e1, float x)
{
    if (e1 <= e0) return x >= e1 ? 1.0f : 0.0f;
    float t = rtClamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

//---------------------------------------------------------------------
// Scene data
//---------------------------------------------------------------------

// Triangle in world space, stored as v0 + two edges (Moller-Trumbore).
struct RtTri
{
    RtVec3 v0, e1, e2;
    int    material;
};

// Per-corner shading normals (smoothing groups already resolved).
struct RtTriShade
{
    RtVec3 n0, n1, n2;
    int    object;      // index into RtScene::objects (procedural maps in object space), -1 = none
};

// Per-corner texture coordinates for the material's map channel.
struct RtTriUV
{
    float u0, v0, u1, v1, u2, v2;
};

// Per-corner colours: 3D procedural maps evaluated at the vertices.
struct RtTriColor
{
    RtVec3 c0, c1, c2;
};

// Texture flags (same bits as Max's U_WRAP etc.).
enum { RT_TEX_UWRAP = 1, RT_TEX_VWRAP = 2, RT_TEX_UMIRROR = 4, RT_TEX_VMIRROR = 8 };

#define RT_MAX_MIPS 16

// RGBA8 image with mip levels, stored in RtScene::texels.
// Row 0 = top (as in Max). Level l is (width >> l) x (height >> l), min 1.
struct RtTexture
{
    int width, height;
    int flags;
    int levels;
    int offset[RT_MAX_MIPS];   // first texel of each level in RtScene::texels
};

// A texture applied to a material slot.
struct RtMapSlot
{
    int   tex;        // index into textures, -1 = none
    int   proc;       // first op of a procedural map program, -1 = none
    int   procLen;    // number of ops
    float procUnit;   // world length of one map unit (bump), 0 = from the UVs
    float amount;     // 0..1
    float uvm[6];     // u' = u*uvm[0] + v*uvm[2] + uvm[4]; v' = u*uvm[1] + v*uvm[3] + uvm[5]
};

// Procedural map operations.
enum { RT_OP_CONST = 0, RT_OP_BITMAP = 1, RT_OP_CHECKER = 2, RT_OP_NOISE = 3, RT_OP_GRADIENT = 4,
       RT_OP_MIX = 5, RT_OP_FALLOFF = 6, RT_OP_MARBLE = 7, RT_OP_WOOD = 8, RT_OP_DENT = 9,
       RT_OP_SMOKE = 10, RT_OP_CELLULAR = 11 };
enum { RT_PC_UV = 0, RT_PC_OBJECT = 1, RT_PC_WORLD = 2 };
#define RT_PROC_REGS 12

struct RtProcOp
{
    int    op;           // RT_OP_*
    int    dst;          // register written
    int    a, b, c;      // input registers (-1 = none)
    int    tex;          // bitmap: texture index
    int    coord;        // RT_PC_*
    int    flags;        // op sub-type
    int    tile;         // 2D maps: 1 U wrap, 2 V wrap, 4 U mirror, 8 V mirror
    float  m[12];        // coordinates: q = M (x, y, z, 1), 3 rows
    float  p[6];         // op parameters
    RtVec3 col;          // constant colour
    float  alpha;
};

// Per object: world -> object space (3 rows), for object-space maps.
struct RtObject
{
    float w2o[12];
};

struct RtMaterial
{
    RtVec3 diffuse;
    RtVec3 specular;     // specular colour
    float  specLevel;    // specular level (1 = 100%)
    RtVec3 selfIllum;    // emitted colour
    float  specExp;      // Blinn exponent
    float  opacity;      // 1 = opaque
    float  bumpAmount;   // Max bump amount / 100
    float  reflectAmt;   // ray-traced reflection amount (0 = none)
    float  refractAmt;   // ray-traced refraction amount (0 = none)
    float  ior;          // index of refraction

    RtMapSlot diffuseMap;
    RtMapSlot opacityMap;
    RtMapSlot specLevelMap;
    RtMapSlot bumpMap;

    float  vertexDiffuseAmt;   // > 0: diffuse map baked into RtScene::colors

    // GPU PBR Material (model == RT_MODEL_PBR). Base colour uses diffuse /
    // diffuseMap, emission uses selfIllum, glass uses ior.
    int    model;
    float  metallic, roughness, transmission;
    float  normalStrength;
    int    flipGreen;          // normal map green channel points down (DirectX)
    float  emissionStrength;
    RtMapSlot metalMap, roughMap, normalMap, emissionMap;

    // V-Ray material (model == RT_MODEL_VRAY). Diffuse uses diffuse /
    // diffuseMap; roughMap holds the reflection GLOSSINESS map.
    RtVec3 reflColor, refrColor, fogColor;
    float  reflGloss, refrGloss, reflIor;
    int    fresnel;
    RtMapSlot reflMap, refrMap, refrGlossMap;

    // Layered material (model == RT_MODEL_BLEND, V-Ray Blend): one layer
    // is picked per shading sample, in proportion to its visible amount.
    int    blendCount;               // coats (0..4)
    int    blendSub[5];              // [0] base, [1..] coats: material indices
    RtVec3 blendW[4];                // coat blend amounts
    RtMapSlot blendMap[4];
};

enum { RT_MODEL_STANDARD = 0, RT_MODEL_PBR = 1, RT_MODEL_VRAY = 2, RT_MODEL_BLEND = 3 };
enum { RT_EMIT_NONE = 0, RT_EMIT_ONESIDED = 1, RT_EMIT_TWOSIDED = 2, RT_EMIT_SPHERE = 3 };

enum { RT_LIGHT_OMNI = 0, RT_LIGHT_SPOT = 1, RT_LIGHT_DIRECT = 2 };
enum { RT_SHAPE_POINT = 0, RT_SHAPE_RECT = 1, RT_SHAPE_DISC = 2, RT_SHAPE_SPHERE = 3, RT_SHAPE_LINE = 4 };

struct RtLight
{
    int    type;
    RtVec3 pos;          // world position (omni, spot)
    RtVec3 dir;          // direction the light points (spot, direct)
    RtVec3 color;        // colour * multiplier
    float  hot, fall;    // spot: cos(half angle); direct: beam radius
    int    overshoot;    // ignore the cone/beam limit
    int    shadows;
    int    decay;        // 0 none, 1 inverse, 2 inverse square
    float  decayRadius;
    int    useFarAtten;
    float  farStart, farEnd;
    // Area lights / area shadows: soft shadows from a shape around pos.
    int    shape;        // RT_SHAPE_*
    RtVec3 ax, ay;       // half-extent vectors (rect: both; line: ax)
    float  radius;       // disc / sphere
    // Physical area emitter (V-Ray lights): colour is the surface radiance
    // and the light falls off with distance and emission angle.
    int    areaEmit;     // RT_EMIT_*
    RtVec3 ln;           // emission direction (one/two-sided planes)
    float  area;         // emitting area
    // IES profile (iesNV > 0): candela table in RtScene::iesData, iesNH
    // horizontal x iesNV vertical angles (0..180 deg; 0..360 deg, or one
    // column if symmetric). Vertical 0 = along dir; horizontal 0 = ax.
    int    iesOffset, iesNV, iesNH;
};

// BVH node, 64 bytes. Holds the bounds of both children, so a ray tests
// both with one fetch. For each child: count > 0 means a leaf with
// triangles [index, index + count); count == 0 means index is a node;
// index < 0 means no child.
struct RtBVHNode
{
    RtVec3 lmin; int left;
    RtVec3 lmax; int lcount;
    RtVec3 rmin; int right;
    RtVec3 rmax; int rcount;
};

// Camera: Max screen mapping inverted.
// Perspective: screen.x = cx + xscale * p.x / p.z  (camera space)
// Parallel:    screen.x = cx + xscale * p.x
struct RtCamera
{
    int    ortho;
    float  xscale, yscale;
    float  cx, cy;
    RtVec3 row0, row1, row2, trans;   // camera -> world (Max row-vector matrix)
    float  pixelSpread;  // perspective: radians per pixel; ortho: world units per pixel
    // Region / crop / blowup: pixel (sx, sy) of the rendered image is
    // pixel (winX0 + sx * winInv, winY0 + sy * winInv) of the full frame
    // (used for screen-mapped backgrounds).
    float  winX0, winY0, winInv;
};

enum { RT_ENV_NONE = 0, RT_ENV_LATLONG = 1, RT_ENV_SCREEN = 2 };

struct RtScene
{
    const RtTri*        tris;
    const RtTriShade*   shade;
    const RtTriUV*      uvs;
    const RtTriColor*   colors;     // may be null
    const RtBVHNode*    nodes;
    const RtMaterial*   materials;
    const RtLight*      lights;
    const RtTexture*    textures;
    const unsigned int* texels;
    int                 numTris;
    int                 numNodes;
    int                 numLights;
    int                 numMaterials;
    int                 numTextures;
    int                 numTexels;
    const RtProcOp*     procOps;     // procedural map programs
    int                 numProcOps;
    const RtObject*     objects;
    int                 numObjects;
    // Glowing triangles, sampled as lights (GI on).
    const int*          emitTris;
    const float*        emitCdf;     // numEmit + 1 entries
    int                 numEmit;
    float               emitTotal;   // sum of area x emission level
    // IES candela tables.
    const float*        iesData;
    int                 numIesData;
    // Camera exposure (incl. white balance) and vignetting.
    RtVec3              exposure;
    float               vignette;
    RtVec3              ambient;
    RtVec3              background;
    int                 envMode;     // RT_ENV_*
    // Environment image, float RGB (HDR), row 0 = top.
    const float*        envTexels;
    int                 envW, envH;
    // Sky importance sampling tables (envCdfW == 0: none).
    const float*        envMarginal;      // envCdfH + 1 entries
    const float*        envConditional;   // envCdfH rows of envCdfW + 1 entries
    int                 envCdfW, envCdfH;
    // Global illumination and sampling.
    int                 giEnabled;
    int                 giBounces;
    RtVec3              skyColor;         // sky light when there is no spherical environment
    float               skyMult;
    int                 lightSamples;     // samples per area light per shading point
    int                 pathsPerSample;   // paths per antialiasing sample
    float               sampleClamp;      // max brightness of one sample (0 = off)
    float               eps;         // ray offset, scaled to scene size
    float               aaScale;     // 1 / antialiasing grid size
    int                 maxDepth;    // max reflection/refraction bounces
    RtCamera            cam;
};

//---------------------------------------------------------------------
// Camera rays
//---------------------------------------------------------------------
RT_FUNC void rtCameraRay(const RtCamera& c, float sx, float sy, RtVec3& org, RtVec3& dir)
{
    RtVec3 o, d;
    if (c.ortho)
    {
        o = rtV((sx - c.cx) / c.xscale, (sy - c.cy) / c.yscale, 0.0f);
        d = rtV(0.0f, 0.0f, -1.0f);
    }
    else
    {
        // Point on the plane z = -1.
        o = rtV(0.0f, 0.0f, 0.0f);
        d = rtV(-(sx - c.cx) / c.xscale, -(sy - c.cy) / c.yscale, -1.0f);
    }
    org = c.trans + c.row0 * o.x + c.row1 * o.y + c.row2 * o.z;
    dir = rtNormalize(c.row0 * d.x + c.row1 * d.y + c.row2 * d.z);
}

//---------------------------------------------------------------------
// Intersection
//---------------------------------------------------------------------
struct RtHit
{
    float t, u, v;
    int   tri;
};

RT_FUNC bool rtIntersectTri(const RtTri& tr, RtVec3 o, RtVec3 d, float tmax, float& t, float& u, float& v)
{
    RtVec3 p = rtCross(d, tr.e2);
    float det = rtDot(tr.e1, p);
    if (fabsf(det) < 1e-20f) return false;
    float inv = 1.0f / det;
    RtVec3 s = o - tr.v0;
    // Small tolerance so rays exactly on a shared edge don't slip
    // between neighbouring triangles.
    const float tol = 1e-5f;
    u = rtDot(s, p) * inv;
    if (u < -tol || u > 1.0f + tol) return false;
    RtVec3 q = rtCross(s, tr.e1);
    v = rtDot(d, q) * inv;
    if (v < -tol || u + v > 1.0f + tol) return false;
    t = rtDot(tr.e2, q) * inv;
    return t > 0.0f && t < tmax;
}

RT_FUNC bool rtIntersectBox(RtVec3 bmin, RtVec3 bmax, RtVec3 o, RtVec3 invD, float tmax, float& tnear)
{
    float tx1 = (bmin.x - o.x) * invD.x, tx2 = (bmax.x - o.x) * invD.x;
    float ty1 = (bmin.y - o.y) * invD.y, ty2 = (bmax.y - o.y) * invD.y;
    float tz1 = (bmin.z - o.z) * invD.z, tz2 = (bmax.z - o.z) * invD.z;
    float t0 = rtMaxf(rtMaxf(rtMinf(tx1, tx2), rtMinf(ty1, ty2)), rtMinf(tz1, tz2));
    float t1 = rtMinf(rtMinf(rtMaxf(tx1, tx2), rtMaxf(ty1, ty2)), rtMaxf(tz1, tz2));
    tnear = t0;
    return t1 >= rtMaxf(t0, 0.0f) && t0 < tmax;
}

RT_FUNC float rtSafeInv(float x)
{
    return fabsf(x) > 1e-20f ? 1.0f / x : (x >= 0.0f ? 1e20f : -1e20f);
}

#define RT_TRAVERSAL_STACK 64

// Closest hit before tmax (anyHit = true: any hit before tmax).
RT_FUNC bool rtTrace(const RtScene& s, RtVec3 o, RtVec3 d, float tmax, bool anyHit, RtHit& hit)
{
    if (s.numNodes <= 0) return false;
    RtVec3 invD = rtV(rtSafeInv(d.x), rtSafeInv(d.y), rtSafeInv(d.z));
    int   stack[RT_TRAVERSAL_STACK];
    float stackT[RT_TRAVERSAL_STACK];
    int sp = 0;
    int cur = 0;
    bool found = false;
    hit.t = tmax;

    for (;;)
    {
        const RtBVHNode& n = s.nodes[cur];
        float tl = 0.0f, tr = 0.0f;
        bool hl = n.left >= 0 && rtIntersectBox(n.lmin, n.lmax, o, invD, hit.t, tl);
        bool hr = n.right >= 0 && rtIntersectBox(n.rmin, n.rmax, o, invD, hit.t, tr);

        // Leaf children: test their triangles right away.
        if (hl && n.lcount > 0)
        {
            for (int i = n.left; i < n.left + n.lcount; i++)
            {
                float t, u, v;
                if (rtIntersectTri(s.tris[i], o, d, hit.t, t, u, v))
                {
                    hit.t = t; hit.u = u; hit.v = v; hit.tri = i; found = true;
                    if (anyHit) return true;
                }
            }
            hl = false;
        }
        if (hr && n.rcount > 0)
        {
            for (int i = n.right; i < n.right + n.rcount; i++)
            {
                float t, u, v;
                if (rtIntersectTri(s.tris[i], o, d, hit.t, t, u, v))
                {
                    hit.t = t; hit.u = u; hit.v = v; hit.tri = i; found = true;
                    if (anyHit) return true;
                }
            }
            hr = false;
        }

        // Inner children: descend into the nearer, keep the farther.
        if (hl && hr)
        {
            bool leftFirst = tl <= tr;
            cur = leftFirst ? n.left : n.right;
            if (sp < RT_TRAVERSAL_STACK)
            {
                stack[sp] = leftFirst ? n.right : n.left;
                stackT[sp] = leftFirst ? tr : tl;
                sp++;
            }
            continue;
        }
        if (hl) { cur = n.left; continue; }
        if (hr) { cur = n.right; continue; }

        // Pop, skipping nodes that are now behind the closest hit.
        bool next = false;
        while (sp > 0)
        {
            sp--;
            if (stackT[sp] < hit.t) { cur = stack[sp]; next = true; break; }
        }
        if (!next) break;
    }
    return found;
}

//---------------------------------------------------------------------
// Textures
//---------------------------------------------------------------------

// Maps a texel index into range for the tiling mode (clamps otherwise).
RT_FUNC int rtTexAddress(int i, int n, bool wrap, bool mirror)
{
    if (i >= 0 && i < n) return i;
    if (mirror)
    {
        int p = 2 * n;
        i %= p; if (i < 0) i += p;
        return i >= n ? p - 1 - i : i;
    }
    if (wrap)
    {
        i %= n; if (i < 0) i += n;
        return i;
    }
    return i < 0 ? 0 : n - 1;
}

RT_FUNC void rtTexel(const RtScene& s, const RtTexture& tx, int level, int x, int y, RtVec3& c, float& a)
{
    int w = tx.width >> level; if (w < 1) w = 1;
    unsigned int p = s.texels[tx.offset[level] + y * w + x];
    const float k = 1.0f / 255.0f;
    c = rtV((p & 255) * k, ((p >> 8) & 255) * k, ((p >> 16) & 255) * k);
    a = (p >> 24) * k;
}

RT_FUNC void rtSampleLevel(const RtScene& s, const RtTexture& tx, int level, float u, float v, RtVec3& out, float& alpha)
{
    int w = tx.width >> level;  if (w < 1) w = 1;
    int h = tx.height >> level; if (h < 1) h = 1;
    bool uw = (tx.flags & RT_TEX_UWRAP) != 0, um = (tx.flags & RT_TEX_UMIRROR) != 0;
    bool vw = (tx.flags & RT_TEX_VWRAP) != 0, vm = (tx.flags & RT_TEX_VMIRROR) != 0;

    float fx = u * w - 0.5f;
    float fy = (1.0f - v) * h - 0.5f;
    float flx = floorf(fx), fly = floorf(fy);
    float ax = fx - flx, ay = fy - fly;
    int x0 = rtTexAddress((int)flx, w, uw, um), x1 = rtTexAddress((int)flx + 1, w, uw, um);
    int y0 = rtTexAddress((int)fly, h, vw, vm), y1 = rtTexAddress((int)fly + 1, h, vw, vm);

    RtVec3 c00, c10, c01, c11; float a00, a10, a01, a11;
    rtTexel(s, tx, level, x0, y0, c00, a00); rtTexel(s, tx, level, x1, y0, c10, a10);
    rtTexel(s, tx, level, x0, y1, c01, a01); rtTexel(s, tx, level, x1, y1, c11, a11);
    out = (c00 * (1.0f - ax) + c10 * ax) * (1.0f - ay) + (c01 * (1.0f - ax) + c11 * ax) * ay;
    alpha = (a00 * (1.0f - ax) + a10 * ax) * (1.0f - ay) + (a01 * (1.0f - ax) + a11 * ax) * ay;
}

// Trilinear lookup at a fractional mip level. Returns false outside a
// non-tiled image (the material's own value shows there, as in Max).
RT_FUNC bool rtSampleTexture(const RtScene& s, int texIndex, float u, float v, float lod, RtVec3& out, float& alpha)
{
    const RtTexture& tx = s.textures[texIndex];
    bool utile = (tx.flags & (RT_TEX_UWRAP | RT_TEX_UMIRROR)) != 0;
    bool vtile = (tx.flags & (RT_TEX_VWRAP | RT_TEX_VMIRROR)) != 0;
    if ((!utile && (u < 0.0f || u > 1.0f)) || (!vtile && (v < 0.0f || v > 1.0f)))
        return false;

    float maxLod = (float)(tx.levels - 1);
    if (lod < 0.0f) lod = 0.0f;
    if (lod > maxLod) lod = maxLod;
    int l0 = (int)lod;
    float f = lod - l0;
    rtSampleLevel(s, tx, l0, u, v, out, alpha);
    if (f > 0.0f && l0 + 1 < tx.levels)
    {
        RtVec3 c1; float a1;
        rtSampleLevel(s, tx, l0 + 1, u, v, c1, a1);
        out = out * (1.0f - f) + c1 * f;
        alpha = alpha * (1.0f - f) + a1 * f;
    }
    return true;
}

RT_FUNC float rtLuminance(RtVec3 c) { return 0.3f * c.x + 0.59f * c.y + 0.11f * c.z; }

// Everything about a surface hit that texture lookups need.
struct RtSurface
{
    int    tri;
    float  bu, bv;         // barycentrics
    float  u, v;           // mesh UVs (material's map channel)
    float  footprint;      // world-space size of one sample's footprint
    float  invCos;         // 1 / |cos(view angle)|, clamped
    RtVec3 P;              // world-space hit point
    RtVec3 N;              // shading normal (before bump), facing the viewer
    RtVec3 V;              // direction towards the viewer
};

//---------------------------------------------------------------------
// Procedural maps (evaluated per shading point, on the GPU too)
//
// A map tree is compiled on the CPU into a short program of RtProcOps.
// Each op writes a colour into a register; its inputs are registers
// written by earlier ops. The last op holds the result.
//---------------------------------------------------------------------
RT_FUNC RtVec3 rtXform(const float* m, RtVec3 p)
{
    return rtV(m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3],
               m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
               m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]);
}

// Gradient noise (Perlin's improved noise, hashed lattice), about -1..1.
RT_FUNC float rtGradDot(unsigned int h, float x, float y, float z)
{
    h &= 15u;
    float u = h < 8u ? x : y;
    float v = h < 4u ? y : ((h == 12u || h == 14u) ? x : z);
    return ((h & 1u) ? -u : u) + ((h & 2u) ? -v : v);
}
RT_FUNC unsigned int rtMixBits(unsigned int x)
{
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
RT_FUNC unsigned int rtLatticeHash(int x, int y, int z)
{
    return rtMixBits((unsigned int)x * 73856093u ^ rtMixBits((unsigned int)y * 19349663u ^ rtMixBits((unsigned int)z * 83492791u)));
}
RT_FUNC float rtPerlin(RtVec3 p)
{
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int ix = (int)fx, iy = (int)fy, iz = (int)fz;
    float x = p.x - fx, y = p.y - fy, z = p.z - fz;
    float u = x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f);
    float v = y * y * y * (y * (y * 6.0f - 15.0f) + 10.0f);
    float w = z * z * z * (z * (z * 6.0f - 15.0f) + 10.0f);
    float n000 = rtGradDot(rtLatticeHash(ix,     iy,     iz),     x,        y,        z);
    float n100 = rtGradDot(rtLatticeHash(ix + 1, iy,     iz),     x - 1.0f, y,        z);
    float n010 = rtGradDot(rtLatticeHash(ix,     iy + 1, iz),     x,        y - 1.0f, z);
    float n110 = rtGradDot(rtLatticeHash(ix + 1, iy + 1, iz),     x - 1.0f, y - 1.0f, z);
    float n001 = rtGradDot(rtLatticeHash(ix,     iy,     iz + 1), x,        y,        z - 1.0f);
    float n101 = rtGradDot(rtLatticeHash(ix + 1, iy,     iz + 1), x - 1.0f, y,        z - 1.0f);
    float n011 = rtGradDot(rtLatticeHash(ix,     iy + 1, iz + 1), x,        y - 1.0f, z - 1.0f);
    float n111 = rtGradDot(rtLatticeHash(ix + 1, iy + 1, iz + 1), x - 1.0f, y - 1.0f, z - 1.0f);
    float nx00 = n000 + u * (n100 - n000), nx10 = n010 + u * (n110 - n010);
    float nx01 = n001 + u * (n101 - n001), nx11 = n011 + u * (n111 - n011);
    float nxy0 = nx00 + v * (nx10 - nx00), nxy1 = nx01 + v * (nx11 - nx01);
    return nxy0 + w * (nxy1 - nxy0);
}
// Max's noise4(p, phase): phase moves through the noise.
RT_FUNC float rtNoise4(RtVec3 p, float phase)
{
    return rtPerlin(rtV(p.x + phase * 0.37f, p.y - phase * 0.61f, p.z + phase * 1.13f));
}

// Octave sum of Perlin noise with a fractional octave count: whole octaves
// get full weight, the last one the fractional part. Octave k has frequency
// 2^k and weight 2^-k. absMode sums |noise| (turbulence).
RT_FUNC float rtOctaves(RtVec3 p, float octaves, float phase, bool absMode)
{
    if (octaves < 1.0f) octaves = 1.0f;
    int whole = (int)octaves;
    float part = octaves - (float)whole, total = 0.0f, scale = 1.0f;
    for (int k = 0; k <= whole && k < 16; k++, scale *= 2.0f)
    {
        float wgt = (k < whole) ? 1.0f : part;
        if (wgt <= 0.0f) break;
        float n = rtNoise4(p * scale, phase);
        total += wgt * (absMode ? fabsf(n) : n) / scale;
    }
    return total;
}

// Noise map value 0..1: type 0 regular, 1 fractal, 2 turbulence; then the
// low/high thresholds.
RT_FUNC float rtNoiseValue(RtVec3 p, int type, float levels, float phase, float low, float high)
{
    float res = type == 2 ? rtOctaves(p, levels, phase, true)
              : 0.5f + 0.5f * (type == 1 ? rtOctaves(p, levels, phase, false) : rtNoise4(p, phase));
    if (high > low) res = rtClamp01((res - low) / (high - low));
    return rtClamp01(res);
}

// Wood, Dent and Marble: own versions with the same parameters and a similar
// look to Max's maps (not identical).
//
// Wood: rings around the map's X axis. p is in map units; size is the ring
// spacing, radial / axial noise wobble the rings across and along the grain.
RT_FUNC float rtWood(RtVec3 p, float size, float radialNoise, float axialNoise)
{
    RtVec3 q = p * (1.0f / size);
    float r = sqrtf(q.y * q.y + q.z * q.z);
    // Uneven ring spacing (radial) and slow bending along the grain (axial).
    r += 0.45f * radialNoise * rtPerlin(rtV(r * 0.7f, 5.3f, 1.9f));
    r += 0.6f * axialNoise * rtPerlin(rtV(q.x * 0.12f, q.y * 0.15f + 8.1f, q.z * 0.15f + 2.7f));
    float f = r - floorf(r);
    // Early wood rises slowly over most of the ring, late wood drops fast.
    float ring = f < 0.8f ? f * 1.25f : (1.0f - f) * 5.0f;
    return ring * ring * (3.0f - 2.0f * ring);
}
// Dent: turbulence of the noise, sharpened so only the deep parts show.
// p is scaled by 50 / size; strength scales the result (Max default 20).
RT_FUNC float rtDent(RtVec3 p, float strength, int iterations)
{
    float t = rtOctaves(p + rtV(41.0f, 13.0f, 7.0f), (float)(iterations < 1 ? 1 : iterations), 0.0f, true);
    float d = t * 1.6f;
    return d * d * d * strength * 0.05f;
}
// Marble: dark veins across the X axis, bent by noise. p is scaled by
// 500 / size; width sets the vein spacing (Max default 0.025).
RT_FUNC float rtMarble(RtVec3 p, float width)
{
    float bend = rtOctaves(rtV(p.x * 0.01f, p.y * 0.005f, p.z * 0.005f), 3.0f, 0.0f, false);
    float t = p.x * width * (1.0f / 17.0f) + 0.45f * bend;
    float s = 0.5f + 0.5f * sinf(6.2831853f * t);
    float vein = powf(s, 8.0f);
    return 0.9f + 0.08f * rtPerlin(p * 0.012f) - 0.6f * vein;
}

// Smoke (approximation of Max's): fractal turbulence raised to a power.
RT_FUNC float rtSmoke(RtVec3 p, int its, float expo, float phase)
{
    float sum = 0.0f, f = 1.0f, wsum = 0.0f;
    for (int i = 0; i < its && i < 12; i++)
    {
        sum += fabsf(rtNoise4(p * f, phase)) / f;
        wsum += 1.0f / f;
        f *= 2.0f;
    }
    // Normalised turbulence (mean ~0.25), stretched, then the exponent.
    float v = wsum > 0.0f ? sum / wsum * 2.5f : 0.0f;
    return powf(rtClamp01(v), expo);
}
// Cellular (approximation of Max's): distance to the nearest cell edge
// (Worley F2 - F1) and a random value per cell.
RT_FUNC void rtCellular(RtVec3 p, float spread, int chips, float& edge, float& cellRand)
{
    float f1 = 1e9f, f2 = 1e9f;
    unsigned int id1 = 0;
    int bx = (int)floorf(p.x), by = (int)floorf(p.y), bz = (int)floorf(p.z);
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
            {
                unsigned int h = rtLatticeHash(bx + dx, by + dy, bz + dz);
                RtVec3 c = rtV(bx + dx + (h & 1023u) / 1023.0f, by + dy + ((h >> 10) & 1023u) / 1023.0f,
                               bz + dz + ((h >> 20) & 1023u) / 1023.0f);
                RtVec3 d = c - p;
                float dist = sqrtf(rtDot(d, d));
                if (dist < f1) { f2 = f1; f1 = dist; id1 = h; }
                else if (dist < f2) f2 = dist;
            }
    // Circular: round cells fading out from their centres; chips:
    // distance to the edge between neighbouring cells.
    edge = chips ? (f2 - f1) / rtMaxf(spread, 1e-3f) : 1.0f - f1 / rtMaxf(3.0f * spread, 1e-3f);
    cellRand = (rtMixBits(id1) & 65535u) / 65535.0f;
}

struct RtVec4p { RtVec3 c; float a; };

RT_FUNC RtVec4p rtV4(RtVec3 c, float a) { RtVec4p r; r.c = c; r.a = a; return r; }
RT_FUNC RtVec4p rtLerp4(RtVec4p x, RtVec4p y, float t)
{
    return rtV4(x.c * (1.0f - t) + y.c * t, x.a * (1.0f - t) + y.a * t);
}

// Max's 2D tiling: wrap or mirror into 0..1 (as its UV sampler does
// before evaluating a 2D map).
RT_FUNC float rtTileCoord(float x, int wrap, int mirror)
{
    if (mirror)
    {
        float t = x * 0.5f;
        t = (t - floorf(t)) * 2.0f;
        return t > 1.0f ? 2.0f - t : t;
    }
    if (wrap) return x - floorf(x);
    return x;
}
RT_FUNC RtVec3 rtTile2D(const RtProcOp& o, RtVec3 q)
{
    q.x = rtTileCoord(q.x, o.tile & 1, o.tile & 4);
    q.y = rtTileCoord(q.y, o.tile & 2, o.tile & 8);
    return q;
}

// Coordinates for an op: UV channel, object space or world space,
// through the op's transform.
RT_FUNC RtVec3 rtProcCoord(const RtScene& s, const RtProcOp& o, const RtSurface& sf)
{
    RtVec3 p;
    if (o.coord == RT_PC_UV) p = rtV(sf.u, sf.v, 0.0f);
    else if (o.coord == RT_PC_OBJECT)
    {
        int ob = s.shade[sf.tri].object;
        p = (s.objects && ob >= 0 && ob < s.numObjects) ? rtXform(s.objects[ob].w2o, sf.P) : sf.P;
    }
    else p = sf.P;
    return rtXform(o.m, p);
}

// Mip level for a bitmap op, from the sample footprint (as rtSlotLod).
RT_FUNC float rtProcLod(const RtScene& s, const RtProcOp& o, const RtSurface& sf)
{
    const RtTexture& tx = s.textures[o.tex];
    const RtTriUV& t = s.uvs[sf.tri];
    const RtTri& tr = s.tris[sf.tri];
    float du1 = t.u1 - t.u0, dv1 = t.v1 - t.v0, du2 = t.u2 - t.u0, dv2 = t.v2 - t.v0;
    float uvArea = fabsf(du1 * dv2 - du2 * dv1);
    float det = fabsf(o.m[0] * o.m[5] - o.m[1] * o.m[4]);
    float worldArea = rtLength(rtCross(tr.e1, tr.e2));
    if (worldArea <= 0.0f || uvArea <= 0.0f) return 0.0f;
    float texelsPerUnit = sqrtf(uvArea * det * (float)tx.width * (float)tx.height / worldArea);
    float size = sf.footprint * sf.invCos * texelsPerUnit;
    return size > 1.0f ? logf(size) * 1.44269504f : 0.0f;
}

// Runs a map program. Returns false if there is nothing to sample.
RT_FUNC_CALL bool rtEvalProc(const RtScene& s, int first, int count, const RtSurface& sf, RtVec3& outC, float& outA)
{
    if (first < 0 || count <= 0 || !s.procOps) return false;
    RtVec4p r[RT_PROC_REGS];
    int last = 0;
    for (int i = first; i < first + count; i++)
    {
        const RtProcOp& o = s.procOps[i];
        RtVec4p v = rtV4(o.col, o.alpha);
        switch (o.op)
        {
        case RT_OP_CONST:
            break;
        case RT_OP_BITMAP:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            RtVec3 c; float a;
            if (o.tex >= 0 && rtSampleTexture(s, o.tex, q.x, q.y, rtProcLod(s, o, sf), c, a)) v = rtV4(c, a);
            break;
        }
        case RT_OP_CHECKER:
        {
            RtVec3 q = rtTile2D(o, rtProcCoord(s, o, sf));
            float u = q.x - floorf(q.x), w = q.y - floorf(q.y);
            float k = ((u > 0.5f) != (w > 0.5f)) ? 0.0f : 1.0f;
            v = rtLerp4(r[o.a], r[o.b], k);
            break;
        }
        case RT_OP_NOISE:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            float d = rtNoiseValue(q, o.flags, o.p[0], o.p[1], o.p[2], o.p[3]);
            v = rtLerp4(r[o.a], r[o.b], d);
            break;
        }
        case RT_OP_GRADIENT:
        {
            RtVec3 q = rtTile2D(o, rtProcCoord(s, o, sf));
            float gu = q.x, gv = q.y, k;
            if (o.flags == 0) k = gv;
            else
            {
                gu -= 0.5f; gv -= 0.5f;
                k = rtMinf(sqrtf(gu * gu + gv * gv) * 2.0f, 1.0f);
            }
            if (o.p[1] != 0.0f)
            {
                // Noise amount, size, phase, levels, type (approximation of Max's).
                RtVec3 np = rtV(gu * o.p[2] + 1.0f, gv * o.p[2] + 1.0f, o.p[3]);
                float n = rtPerlin(np);
                if (o.p[5] > 0.5f) n = rtOctaves(np, o.p[4], 0.0f, false);
                k = rtClamp01(k + o.p[1] * n);
            }
            float center = o.p[0];
            if (k < center)
                v = rtLerp4(r[o.c], r[o.b], center > 0.0f ? k / center : 1.0f);
            else if (k > center)
                v = rtLerp4(r[o.b], r[o.a], center < 1.0f ? (k - center) / (1.0f - center) : 1.0f);
            else
                v = r[o.b];
            break;
        }
        case RT_OP_MIX:
        {
            float k = o.p[0];
            if (o.c >= 0) k = (r[o.c].c.x + r[o.c].c.y + r[o.c].c.z) * (1.0f / 3.0f);
            if (o.flags & 1)
            {
                float lo = o.p[1], hi = o.p[2];
                if (k < lo) k = 0.0f;
                else if (k >= hi) k = 1.0f;
                else { k = (k - lo) / (hi - lo); k = k * k * (3.0f - 2.0f * k); }
            }
            v = rtLerp4(r[o.a], r[o.b], rtClamp01(k));
            break;
        }
        case RT_OP_FALLOFF:
        {
            float c = rtClamp01(fabsf(rtDot(sf.N, sf.V)));
            float k;
            if (o.flags == 0) k = 0.5f * (1.0f - rtDot(sf.N, sf.V));       // towards / away
            else if (o.flags == 2)
            {
                // Fresnel (unpolarised dielectric).
                float n = o.p[0] > 1.0f ? o.p[0] : 1.0001f;
                float st2 = (1.0f - c * c) / (n * n);
                if (st2 >= 1.0f) k = 1.0f;
                else
                {
                    float ct = sqrtf(1.0f - st2);
                    float rs = (c - n * ct) / (c + n * ct), rp = (n * c - ct) / (n * c + ct);
                    k = 0.5f * (rs * rs + rp * rp);
                }
            }
            else k = 1.0f - c;                                              // perpendicular / parallel
            v = rtLerp4(r[o.a], r[o.b], rtClamp01(k));
            break;
        }
        case RT_OP_MARBLE:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            v = rtLerp4(r[o.a], r[o.b], rtClamp01(rtMarble(q, o.p[0])));
            break;
        }
        case RT_OP_WOOD:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            v = rtLerp4(r[o.a], r[o.b], rtClamp01(rtWood(q, o.p[0], o.p[1], o.p[2])));
            break;
        }
        case RT_OP_DENT:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            v = rtLerp4(r[o.a], r[o.b], rtClamp01(rtDent(q, o.p[0], o.flags)));
            break;
        }
        case RT_OP_SMOKE:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            v = rtLerp4(r[o.a], r[o.b], rtSmoke(q, o.flags, o.p[0], o.p[1]));
            break;
        }
        case RT_OP_CELLULAR:
        {
            // a = cell colour, b = division colour 1, c = division colour 2.
            RtVec3 q = rtProcCoord(s, o, sf);
            float edge, cr;
            rtCellular(q, o.p[0], o.flags, edge, cr);
            RtVec4p cell = r[o.a];
            cell.c = cell.c * (1.0f + o.p[4] * (cr - 0.5f));
            float lo = o.p[1], mid = o.p[2], hi = o.p[3];
            if (edge >= hi) v = cell;
            else if (edge >= mid) v = rtLerp4(r[o.b], cell, (edge - mid) / rtMaxf(hi - mid, 1e-4f));
            else if (edge >= lo) v = rtLerp4(r[o.c], r[o.b], (edge - lo) / rtMaxf(mid - lo, 1e-4f));
            else v = r[o.c];
            break;
        }
        default:
            break;
        }
        r[o.dst] = v;
        last = o.dst;
    }
    outC = r[last].c;
    outA = r[last].a;
    return true;
}

RT_FUNC bool rtSlotOn(const RtMapSlot& m) { return m.tex >= 0 || m.proc >= 0; }

RT_FUNC void rtSlotUV(const RtMapSlot& m, float u, float v, float& tu, float& tv)
{
    tu = u * m.uvm[0] + v * m.uvm[2] + m.uvm[4];
    tv = u * m.uvm[1] + v * m.uvm[3] + m.uvm[5];
}

// Mip level from a ray cone: texels covered by the sample footprint.
RT_FUNC float rtSlotLod(const RtScene& s, const RtMapSlot& m, const RtSurface& sf)
{
    const RtTexture& tx = s.textures[m.tex];
    const RtTriUV& t = s.uvs[sf.tri];
    const RtTri& tr = s.tris[sf.tri];
    float du1 = t.u1 - t.u0, dv1 = t.v1 - t.v0, du2 = t.u2 - t.u0, dv2 = t.v2 - t.v0;
    float uvArea = fabsf(du1 * dv2 - du2 * dv1);
    float det = fabsf(m.uvm[0] * m.uvm[3] - m.uvm[1] * m.uvm[2]);
    float worldArea = rtLength(rtCross(tr.e1, tr.e2));
    if (worldArea <= 0.0f || uvArea <= 0.0f) return 0.0f;
    float texelsPerUnit = sqrtf(uvArea * det * (float)tx.width * (float)tx.height / worldArea);
    float size = sf.footprint * sf.invCos * texelsPerUnit;
    return size > 1.0f ? logf(size) * 1.44269504f : 0.0f;
}

RT_FUNC bool rtSlotSample(const RtScene& s, const RtMapSlot& m, const RtSurface& sf, RtVec3& c, float& a)
{
    if (m.amount <= 0.0f) return false;
    if (m.proc >= 0) return rtEvalProc(s, m.proc, m.procLen, sf, c, a);
    if (m.tex < 0) return false;
    float tu, tv;
    rtSlotUV(m, sf.u, sf.v, tu, tv);
    return rtSampleTexture(s, m.tex, tu, tv, rtSlotLod(s, m, sf), c, a);
}

RT_FUNC RtVec3 rtDiffuseColor(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    RtVec3 d = m.diffuse;
    RtVec3 c; float a;
    if (rtSlotSample(s, m.diffuseMap, sf, c, a))
    {
        float k = rtClamp01(m.diffuseMap.amount);
        d = d * (1.0f - k) + c * k;
    }
    else if (m.vertexDiffuseAmt > 0.0f && s.colors)
    {
        const RtTriColor& tc = s.colors[sf.tri];
        float w = 1.0f - sf.bu - sf.bv;
        RtVec3 vc = tc.c0 * w + tc.c1 * sf.bu + tc.c2 * sf.bv;
        float k = rtClamp01(m.vertexDiffuseAmt);
        d = d * (1.0f - k) + vc * k;
    }
    return d;
}

RT_FUNC float rtOpacity(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float op = m.opacity;
    RtVec3 c; float a;
    if (rtSlotSample(s, m.opacityMap, sf, c, a))
    {
        float k = rtClamp01(m.opacityMap.amount);
        op = op * (1.0f - k) + rtLuminance(c) * k;
    }
    return rtClamp01(op);
}

RT_FUNC float rtSpecLevel(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float lv = m.specLevel;
    RtVec3 c; float a;
    if (rtSlotSample(s, m.specLevelMap, sf, c, a))
    {
        float k = rtClamp01(m.specLevelMap.amount);
        lv = lv * (1.0f - k) + rtLuminance(c) * k;
    }
    return lv;
}

// Tilts N by the bump map's slope. White = raised, as in Max.
RT_FUNC RtVec3 rtBumpNormal(const RtScene& s, const RtMaterial& m, const RtSurface& sf, RtVec3 N)
{
    const RtMapSlot& b = m.bumpMap;
    if (!rtSlotOn(b) || b.amount == 0.0f) return N;
    if (b.proc >= 0)
    {
        // Procedural bump, as Max does it: the map's slope per map unit
        // (finite differences 0.1 map units apart), added to the normal.
        const RtTriUV& t = s.uvs[sf.tri];
        const RtTri& tr = s.tris[sf.tri];
        float du1 = t.u1 - t.u0, dv1 = t.v1 - t.v0, du2 = t.u2 - t.u0, dv2 = t.v2 - t.v0;
        float det = du1 * dv2 - du2 * dv1;
        RtVec3 T, B;
        float lu = 1.0f, lv = 1.0f;          // world length per UV unit
        if (fabsf(det) > 1e-20f)
        {
            float inv = 1.0f / det;
            RtVec3 dPdu = (tr.e1 * dv2 - tr.e2 * dv1) * inv;
            RtVec3 dPdv = (tr.e2 * du1 - tr.e1 * du2) * inv;
            lu = rtMaxf(rtLength(dPdu), 1e-8f);
            lv = rtMaxf(rtLength(dPdv), 1e-8f);
            T = rtNormalize(dPdu - N * rtDot(N, dPdu));
            B = rtNormalize(dPdv - N * rtDot(N, dPdv));
        }
        else
        {
            RtVec3 up = fabsf(N.z) < 0.9f ? rtV(0.0f, 0.0f, 1.0f) : rtV(1.0f, 0.0f, 0.0f);
            T = rtNormalize(rtCross(up, N));
            B = rtCross(N, T);
        }
        float unitU = b.procUnit > 0.0f ? b.procUnit : lu;
        float unitV = b.procUnit > 0.0f ? b.procUnit : lv;
        RtVec3 c; float a;
        float h0 = 0.0f, h1 = 0.0f, h2 = 0.0f;
        if (rtEvalProc(s, b.proc, b.procLen, sf, c, a)) h0 = rtLuminance(c);
        RtSurface s1 = sf;
        s1.P = sf.P + T * (0.1f * unitU);
        s1.u = sf.u + 0.1f * unitU / lu;
        if (rtEvalProc(s, b.proc, b.procLen, s1, c, a)) h1 = rtLuminance(c);
        s1 = sf;
        s1.P = sf.P + B * (0.1f * unitV);
        s1.v = sf.v + 0.1f * unitV / lv;
        if (rtEvalProc(s, b.proc, b.procLen, s1, c, a)) h2 = rtLuminance(c);
        float gu = (h1 - h0) / 0.1f, gv = (h2 - h0) / 0.1f;
        float k = b.amount * m.bumpAmount;
        return rtNormalize(N + (T * gu + B * gv) * k);
    }

    // Triangle tangents in texture space.
    const RtTriUV& t = s.uvs[sf.tri];
    const RtTri& tr = s.tris[sf.tri];
    float u0, v0, u1, v1, u2, v2;
    rtSlotUV(b, t.u0, t.v0, u0, v0);
    rtSlotUV(b, t.u1, t.v1, u1, v1);
    rtSlotUV(b, t.u2, t.v2, u2, v2);
    float du1 = u1 - u0, dv1 = v1 - v0, du2 = u2 - u0, dv2 = v2 - v0;
    float det = du1 * dv2 - du2 * dv1;
    if (fabsf(det) < 1e-20f) return N;
    float inv = 1.0f / det;
    RtVec3 dPdu = (tr.e1 * dv2 - tr.e2 * dv1) * inv;
    RtVec3 dPdv = (tr.e2 * du1 - tr.e1 * du2) * inv;
    RtVec3 T = rtNormalize(dPdu - N * rtDot(N, dPdu));
    RtVec3 B = rtNormalize(dPdv - N * rtDot(N, dPdv));

    // Height slope per texel at the current mip level.
    const RtTexture& tx = s.textures[b.tex];
    float lod = rtSlotLod(s, b, sf);
    float scale = powf(2.0f, floorf(lod));
    float hu = scale / (float)tx.width, hv = scale / (float)tx.height;
    float tu, tv;
    rtSlotUV(b, sf.u, sf.v, tu, tv);
    RtVec3 c; float a;
    float h0 = 0.0f, h1 = 0.0f, h2 = 0.0f, h3 = 0.0f;
    if (rtSampleTexture(s, b.tex, tu + hu, tv, lod, c, a)) h0 = rtLuminance(c);
    if (rtSampleTexture(s, b.tex, tu - hu, tv, lod, c, a)) h1 = rtLuminance(c);
    if (rtSampleTexture(s, b.tex, tu, tv + hv, lod, c, a)) h2 = rtLuminance(c);
    if (rtSampleTexture(s, b.tex, tu, tv - hv, lod, c, a)) h3 = rtLuminance(c);
    float su = 0.5f * (h0 - h1), sv = 0.5f * (h2 - h3);

    const float kBumpStrength = 4.0f;   // calibrated by eye against Scanline
    float k = b.amount * m.bumpAmount * kBumpStrength / scale;
    return rtNormalize(N - (T * su + B * sv) * k);
}

//---------------------------------------------------------------------
// Random numbers (PCG hash): deterministic, identical on CPU and GPU.
//---------------------------------------------------------------------
RT_FUNC unsigned int rtHash(unsigned int x)
{
    unsigned int s = x * 747796405u + 2891336453u;
    unsigned int w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

RT_FUNC float rtRand(unsigned int& state)
{
    state = state * 747796405u + 2891336453u;
    unsigned int w = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    w = (w >> 22u) ^ w;
    return (float)(w >> 8) * (1.0f / 16777216.0f);    // [0, 1)
}

// Orthonormal basis around N.
RT_FUNC void rtBasis(RtVec3 N, RtVec3& T, RtVec3& B)
{
    RtVec3 a = fabsf(N.x) > 0.9f ? rtV(0.0f, 1.0f, 0.0f) : rtV(1.0f, 0.0f, 0.0f);
    T = rtNormalize(rtCross(a, N));
    B = rtCross(N, T);
}

// Cosine-weighted direction around N. pdf = cos / pi.
RT_FUNC RtVec3 rtCosineSample(RtVec3 N, float u1, float u2)
{
    const float kTwoPi = 6.28318530718f;
    float r = sqrtf(u1), phi = kTwoPi * u2;
    RtVec3 T, B;
    rtBasis(N, T, B);
    return rtNormalize(T * (r * cosf(phi)) + B * (r * sinf(phi)) + N * sqrtf(rtMaxf(0.0f, 1.0f - u1)));
}

//---------------------------------------------------------------------
// PBR (metal/roughness, GGX microfacets)
//---------------------------------------------------------------------

// A scalar slot: map luminance blended over the base value by the amount.
RT_FUNC float rtSlotScalar(const RtScene& s, const RtMapSlot& slot, const RtSurface& sf, float base)
{
    RtVec3 c; float a;
    if (!rtSlotSample(s, slot, sf, c, a)) return base;
    float k = rtClamp01(slot.amount);
    return base * (1.0f - k) + rtLuminance(c) * k;
}

// Tangent-space normal map (OpenGL convention: green up, unless flipGreen).
RT_FUNC RtVec3 rtNormalMapN(const RtScene& s, const RtMaterial& m, const RtSurface& sf, RtVec3 N)
{
    const RtMapSlot& nm = m.normalMap;
    if (!rtSlotOn(nm) || m.normalStrength == 0.0f) return N;
    const RtTriUV& t = s.uvs[sf.tri];
    const RtTri& tr = s.tris[sf.tri];
    float u0, v0, u1, v1, u2, v2;
    rtSlotUV(nm, t.u0, t.v0, u0, v0);
    rtSlotUV(nm, t.u1, t.v1, u1, v1);
    rtSlotUV(nm, t.u2, t.v2, u2, v2);
    float du1 = u1 - u0, dv1 = v1 - v0, du2 = u2 - u0, dv2 = v2 - v0;
    float det = du1 * dv2 - du2 * dv1;
    if (fabsf(det) < 1e-20f) return N;
    float inv = 1.0f / det;
    RtVec3 T = rtNormalize((tr.e1 * dv2 - tr.e2 * dv1) * inv);
    RtVec3 B = (tr.e2 * du1 - tr.e1 * du2) * inv;
    T = rtNormalize(T - N * rtDot(N, T));
    // Keep the handedness of the UV layout (mirrored UVs).
    float hand = rtDot(rtCross(N, T), B) < 0.0f ? -1.0f : 1.0f;
    B = rtCross(N, T) * hand;

    RtVec3 c; float a;
    if (!rtSlotSample(s, nm, sf, c, a)) return N;
    float nx = c.x * 2.0f - 1.0f, ny = c.y * 2.0f - 1.0f, nz = c.z * 2.0f - 1.0f;
    if (m.flipGreen) ny = -ny;
    float k = m.normalStrength * rtClamp01(nm.amount);
    nx *= k; ny *= k;
    RtVec3 n = rtNormalize(T * nx + B * ny + N * rtMaxf(nz, 0.01f));
    return n;
}

RT_FUNC RtVec3 rtSchlick(RtVec3 F0, float cosTheta)
{
    float f = 1.0f - rtClamp01(cosTheta);
    float f5 = f * f * f * f * f;
    return F0 + (rtV(1.0f, 1.0f, 1.0f) - F0) * f5;
}

RT_FUNC float rtGgxD(float ndh, float a2)
{
    const float kPi = 3.14159265358979f;
    float d = ndh * ndh * (a2 - 1.0f) + 1.0f;
    return a2 / (kPi * d * d);
}

// Smith shadowing-masking (Schlick-GGX form).
RT_FUNC float rtGgxG(float ndv, float ndl, float alpha)
{
    float k = alpha * 0.5f;
    return (ndv / (ndv * (1.0f - k) + k)) * (ndl / (ndl * (1.0f - k) + k));
}

// Samples a GGX microfacet normal around N (pdf proportional to D * cos).
RT_FUNC RtVec3 rtGgxSampleH(RtVec3 N, float alpha, float r1, float r2)
{
    const float kTwoPi = 6.28318530718f;
    float a2 = alpha * alpha;
    float phi = kTwoPi * r1;
    float cosT = sqrtf((1.0f - r2) / (1.0f + (a2 - 1.0f) * r2));
    float sinT = sqrtf(rtMaxf(0.0f, 1.0f - cosT * cosT));
    RtVec3 T, B;
    rtBasis(N, T, B);
    return rtNormalize(T * (sinT * cosf(phi)) + B * (sinT * sinf(phi)) + N * cosT);
}

// What a surface does with light, for both material models.
struct RtBsdf
{
    int    pbr;
    RtVec3 kd;          // diffuse colour (energy already reduced for metal/glass/Fresnel)
    // Standard material: Blinn highlight.
    RtVec3 specular;
    float  specLevel, specExp;
    // PBR: GGX lobes.
    RtVec3 F0;
    float  alpha;       // roughness^2
    float  trans;       // transmission weight
    RtVec3 transTint;
    float  msComp;      // multiple-scattering energy compensation for rough specular
    RtVec3 reflTint;    // V-Ray reflection colour (1 for PBR)
    float  alphaT;      // transmission roughness^2
};

// Specular Fresnel including the energy that single-scattering GGX loses
// on rough surfaces (light bouncing between microfacets), so rough metals
// don't come out too dark.
RT_FUNC RtVec3 rtSpecF(const RtBsdf& b, float vdh)
{
    RtVec3 F = rtSchlick(b.F0, vdh);
    return b.reflTint * F * (rtV(1.0f, 1.0f, 1.0f) + b.F0 * (b.msComp - 1.0f));
}

// A colour slot: map blended over the base colour by the amount.
RT_FUNC RtVec3 rtSlotColor(const RtScene& s, const RtMapSlot& slot, const RtSurface& sf, RtVec3 base)
{
    RtVec3 c; float a;
    if (!rtSlotSample(s, slot, sf, c, a)) return base;
    float k = rtClamp01(slot.amount);
    return base * (1.0f - k) + c * k;
}

// V-Ray glossiness to GGX alpha, through V-Ray's glossiness -> Blinn
// exponent mapping and the usual Blinn -> GGX match.
RT_FUNC float rtGlossAlpha(float g)
{
    g = rtClamp01(g);
    if (g >= 0.999f) return 0.002f;
    float n = powf(1.0f - g, -3.5f) - 1.0f;
    return rtMaxf(sqrtf(2.0f / (n + 2.0f)), 0.002f);
}

RT_FUNC void rtMakeBsdf(const RtScene& s, const RtMaterial& m, const RtSurface& sf, RtVec3 base,
                        float specLevel, float ndv, RtBsdf& b)
{
    const RtVec3 one = rtV(1.0f, 1.0f, 1.0f);
    b.pbr = m.model != RT_MODEL_STANDARD;
    b.reflTint = one;
    if (!b.pbr)
    {
        b.kd = base;
        b.specular = m.specular; b.specLevel = specLevel; b.specExp = m.specExp;
        b.F0 = rtV(0.0f, 0.0f, 0.0f); b.alpha = 1.0f; b.alphaT = 1.0f; b.trans = 0.0f; b.transTint = b.F0;
        b.msComp = 1.0f;
        return;
    }
    if (m.model == RT_MODEL_VRAY)
    {
        // V-Ray: reflection on top (coloured, optionally Fresnel-weighted),
        // then refraction, then diffuse with what is left.
        RtVec3 R = rtSlotColor(s, m.reflMap, sf, m.reflColor);
        RtVec3 T = rtSlotColor(s, m.refrMap, sf, m.refrColor);
        b.alpha  = rtGlossAlpha(rtSlotScalar(s, m.roughMap, sf, m.reflGloss));
        b.alphaT = rtGlossAlpha(rtSlotScalar(s, m.refrGlossMap, sf, m.refrGloss));
        float E = 1.0f - 0.684f * powf(b.alpha, 1.26f);
        b.msComp = 1.0f / rtMaxf(E, 0.2f);
        float f0 = 1.0f;
        if (m.fresnel)
        {
            float r = (m.reflIor - 1.0f) / (m.reflIor + 1.0f);
            f0 = r * r;
        }
        b.F0 = rtV(f0, f0, f0);
        b.reflTint = R;
        RtVec3 Fv = R * rtSchlick(b.F0, ndv).x;
        b.kd = base * (one - Fv) * (one - T);
        b.trans = 1.0f - rtMax3(Fv);
        b.transTint = T;
        b.specular = rtV(0.0f, 0.0f, 0.0f); b.specLevel = 0.0f; b.specExp = 0.0f;
        return;
    }
    float metal = rtClamp01(rtSlotScalar(s, m.metalMap, sf, m.metallic));
    float rough = rtClamp01(rtSlotScalar(s, m.roughMap, sf, m.roughness));
    float trans = rtClamp01(m.transmission) * (1.0f - metal);
    b.alpha = rtMaxf(rough * rough, 0.002f);
    b.alphaT = b.alpha;
    // Single-scattering albedo of our GGX lobe, fitted (white furnace test).
    float E = 1.0f - 0.684f * powf(b.alpha, 1.26f);
    b.msComp = 1.0f / rtMaxf(E, 0.2f);
    b.F0 = rtV(0.04f, 0.04f, 0.04f) * (1.0f - metal) + base * metal;
    RtVec3 F = rtSchlick(b.F0, ndv);
    float notF = 1.0f - rtMax3(F);
    b.kd = base * ((1.0f - metal) * (1.0f - trans) * notF);
    b.trans = trans * notF;
    b.transTint = base;
    b.specular = rtV(0.0f, 0.0f, 0.0f); b.specLevel = 0.0f; b.specExp = 0.0f;
}

// How strongly a material glows, for picking glowing triangles to sample.
RT_FUNC float rtEmitLevel(const RtMaterial& m)
{
    float e = 0.3f * m.selfIllum.x + 0.59f * m.selfIllum.y + 0.11f * m.selfIllum.z;
    if (m.emissionMap.tex >= 0 || m.emissionMap.proc >= 0)
        e = rtMaxf(e, m.emissionStrength * m.emissionMap.amount);
    return e;
}

// Emitted light (Standard self-illumination or PBR emission).
RT_FUNC RtVec3 rtEmission(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    RtVec3 c; float a;
    if (rtSlotSample(s, m.emissionMap, sf, c, a))
    {
        float k = rtClamp01(m.emissionMap.amount);
        return m.selfIllum * (1.0f - k) + c * (k * m.emissionStrength);
    }
    return m.selfIllum;
}

//---------------------------------------------------------------------
// Environment
//---------------------------------------------------------------------

// Direction -> lat-long UV. Our own convention; the exporter bakes the
// environment map with the inverse of this.
RT_FUNC void rtDirToLatLong(RtVec3 d, float& u, float& v)
{
    const float kPi = 3.14159265358979f;
    u = atan2f(d.y, d.x) * (0.5f / kPi) + 0.5f;
    v = asinf(rtMaxf(-1.0f, rtMinf(1.0f, d.z))) * (1.0f / kPi) + 0.5f;
}

RT_FUNC RtVec3 rtLatLongToDir(float u, float v)
{
    const float kPi = 3.14159265358979f;
    float phi = (u - 0.5f) * 2.0f * kPi, lat = (v - 0.5f) * kPi;
    return rtV(cosf(lat) * cosf(phi), cosf(lat) * sinf(phi), sinf(lat));
}

// Bilinear lookup in the float (HDR) environment image. Row 0 = top.
RT_FUNC RtVec3 rtEnvLookup(const RtScene& s, float u, float v, bool wrapU)
{
    int w = s.envW, h = s.envH;
    float fx = u * w - 0.5f, fy = (1.0f - v) * h - 0.5f;
    float flx = floorf(fx), fly = floorf(fy);
    float ax = fx - flx, ay = fy - fly;
    int x0 = (int)flx, y0 = (int)fly, x1 = x0 + 1, y1 = y0 + 1;
    if (wrapU) { x0 = rtTexAddress(x0, w, true, false); x1 = rtTexAddress(x1, w, true, false); }
    else       { x0 = rtTexAddress(x0, w, false, false); x1 = rtTexAddress(x1, w, false, false); }
    y0 = rtTexAddress(y0, h, false, false); y1 = rtTexAddress(y1, h, false, false);
    const float* p00 = s.envTexels + (y0 * w + x0) * 3;
    const float* p10 = s.envTexels + (y0 * w + x1) * 3;
    const float* p01 = s.envTexels + (y1 * w + x0) * 3;
    const float* p11 = s.envTexels + (y1 * w + x1) * 3;
    RtVec3 c00 = rtV(p00[0], p00[1], p00[2]), c10 = rtV(p10[0], p10[1], p10[2]);
    RtVec3 c01 = rtV(p01[0], p01[1], p01[2]), c11 = rtV(p11[0], p11[1], p11[2]);
    return (c00 * (1.0f - ax) + c10 * ax) * (1.0f - ay) + (c01 * (1.0f - ax) + c11 * ax) * ay;
}

// What the camera (or a mirror) sees in direction d.
RT_FUNC RtVec3 rtBackground(const RtScene& s, RtVec3 d, float sx, float sy)
{
    if (s.envMode == RT_ENV_LATLONG)
    {
        float u, v;
        rtDirToLatLong(d, u, v);
        return rtEnvLookup(s, u, v, true);
    }
    if (s.envMode == RT_ENV_SCREEN)
    {
        float fx = s.cam.winX0 + sx * s.cam.winInv, fy = s.cam.winY0 + sy * s.cam.winInv;
        return rtEnvLookup(s, fx / (float)s.envW, 1.0f - fy / (float)s.envH, false);
    }
    return s.background;
}

// Light arriving from the sky in direction d (for global illumination).
// Screen-mapped backgrounds don't light the scene; the background colour does.
RT_FUNC RtVec3 rtSkyRadiance(const RtScene& s, RtVec3 d)
{
    if (s.envMode == RT_ENV_LATLONG)
    {
        float u, v;
        rtDirToLatLong(d, u, v);
        return rtEnvLookup(s, u, v, true) * s.skyMult;
    }
    return s.skyColor * s.skyMult;
}

// Sky importance sampling over the lat-long image (bright areas such as
// the sun are sampled more often). Available when envCdfW > 0.
RT_FUNC int rtCdfSearch(const float* cdf, int n, float x)
{
    int lo = 0, hi = n;       // cdf has n + 1 entries, cdf[0] = 0, cdf[n] = 1
    while (lo + 1 < hi)
    {
        int mid = (lo + hi) >> 1;
        if (cdf[mid] <= x) lo = mid; else hi = mid;
    }
    return lo;
}

// Probability density (per solid angle) of rtSkySample choosing d.
RT_FUNC float rtSkyPdf(const RtScene& s, RtVec3 d)
{
    if (s.envCdfW <= 0) return 0.0f;
    const float kPi = 3.14159265358979f;
    float u, v;
    rtDirToLatLong(d, u, v);
    int x = (int)(u * s.envCdfW); if (x >= s.envCdfW) x = s.envCdfW - 1; if (x < 0) x = 0;
    int y = (int)((1.0f - v) * s.envCdfH); if (y >= s.envCdfH) y = s.envCdfH - 1; if (y < 0) y = 0;
    const float* row = s.envConditional + y * (s.envCdfW + 1);
    float pRow = s.envMarginal[y + 1] - s.envMarginal[y];
    float pCol = row[x + 1] - row[x];
    float pUV = pRow * pCol * (float)(s.envCdfW * s.envCdfH);
    float cosLat = cosf((v - 0.5f) * kPi);
    return cosLat > 1e-4f ? pUV / (2.0f * kPi * kPi * cosLat) : 0.0f;
}

RT_FUNC RtVec3 rtSkySample(const RtScene& s, float r1, float r2, float& pdf)
{
    int y = rtCdfSearch(s.envMarginal, s.envCdfH, r1);
    const float* row = s.envConditional + y * (s.envCdfW + 1);
    int x = rtCdfSearch(row, s.envCdfW, r2);
    // Jitter inside the chosen cell.
    float fx = (r2 - row[x]) / rtMaxf(row[x + 1] - row[x], 1e-12f);
    float fy = (r1 - s.envMarginal[y]) / rtMaxf(s.envMarginal[y + 1] - s.envMarginal[y], 1e-12f);
    float u = (x + rtClamp01(fx)) / s.envCdfW;
    float v = 1.0f - (y + rtClamp01(fy)) / s.envCdfH;
    RtVec3 d = rtLatLongToDir(u, v);
    pdf = rtSkyPdf(s, d);
    return d;
}

//---------------------------------------------------------------------
// Shading (Max Standard material, approximately)
//---------------------------------------------------------------------

// Picks a point on the light (area lights) and returns direction,
// distance and attenuation from P.
// Candela from an IES table for direction w (light -> point), bilinear.
RT_FUNC float rtIesLookup(const RtScene& s, const RtLight& L, RtVec3 w)
{
    if (!s.iesData) return 1.0f;
    RtVec3 X = rtNormalize(L.ax), Z = L.dir, Y = rtCross(Z, X);
    float ct = rtDot(w, Z);
    float theta = acosf(ct < -1.0f ? -1.0f : (ct > 1.0f ? 1.0f : ct)) * 57.2957795f;   // 0..180
    float fv = theta / 180.0f * (L.iesNV - 1);
    int v0 = (int)fv; if (v0 > L.iesNV - 2) v0 = L.iesNV - 2; if (v0 < 0) v0 = 0;
    float tv = fv - v0;
    int h0 = 0, h1 = 0;
    float th = 0.0f;
    if (L.iesNH > 1)
    {
        float phi = atan2f(rtDot(w, Y), rtDot(w, X)) * 57.2957795f;
        if (phi < 0.0f) phi += 360.0f;
        float fh = phi / 360.0f * (L.iesNH - 1);
        h0 = (int)fh; if (h0 > L.iesNH - 2) h0 = L.iesNH - 2;
        th = fh - h0; h1 = h0 + 1;
    }
    const float* t = s.iesData + L.iesOffset;
    float a = t[h0 * L.iesNV + v0] * (1.0f - tv) + t[h0 * L.iesNV + v0 + 1] * tv;
    float b = t[h1 * L.iesNV + v0] * (1.0f - tv) + t[h1 * L.iesNV + v0 + 1] * tv;
    return a * (1.0f - th) + b * th;
}

RT_FUNC float rtLightSample(const RtScene& s, const RtLight& L, RtVec3 P, float r1, float r2, RtVec3& toLight, float& dist)
{
    RtVec3 lp = L.pos;
    if (L.shape == RT_SHAPE_RECT)
        lp = lp + L.ax * (2.0f * r1 - 1.0f) + L.ay * (2.0f * r2 - 1.0f);
    else if (L.shape == RT_SHAPE_LINE)
        lp = lp + L.ax * (2.0f * r1 - 1.0f);
    else if (L.shape == RT_SHAPE_DISC || L.shape == RT_SHAPE_SPHERE)
    {
        const float kTwoPi = 6.28318530718f;
        float r = sqrtf(r1) * L.radius, phi = kTwoPi * r2;
        if (L.shape == RT_SHAPE_DISC)
            lp = lp + rtNormalize(L.ax) * (r * cosf(phi)) + rtNormalize(L.ay) * (r * sinf(phi));
        else
        {
            // Disc facing P approximates the sphere's silhouette.
            RtVec3 n = rtNormalize(P - L.pos), T, B;
            rtBasis(n, T, B);
            lp = lp + T * (r * cosf(phi)) + B * (r * sinf(phi));
        }
    }

    float atten = 1.0f;
    if (L.type == RT_LIGHT_DIRECT)
    {
        toLight = -L.dir;
        dist = RT_INF;
        if (!L.overshoot)
        {
            RtVec3 rel = P - L.pos;
            RtVec3 axial = L.dir * rtDot(rel, L.dir);
            float r = rtLength(rel - axial);
            atten *= 1.0f - rtSmoothstep(L.hot, L.fall, r);
        }
        return atten;
    }

    RtVec3 d = lp - P;
    dist = rtLength(d);
    toLight = dist > 0.0f ? d * (1.0f / dist) : rtV(0.0f, 0.0f, 1.0f);

    if (L.areaEmit != RT_EMIT_NONE)
    {
        // Radiance L over area A: irradiance L A cos(l) / d^2; Max lights
        // are expressed as irradiance / pi.
        float cosl = 1.0f;
        if (L.areaEmit != RT_EMIT_SPHERE)
        {
            cosl = -rtDot(toLight, L.ln);
            if (L.areaEmit == RT_EMIT_TWOSIDED) cosl = fabsf(cosl);
            if (cosl <= 0.0f) return 0.0f;
        }
        float d2 = rtMaxf(dist * dist, L.area * 0.01f + 1e-6f);
        return L.area * cosl / (3.14159265f * d2);
    }

    // Cone and decay are measured from the light's centre, as in Max.
    RtVec3 dc = L.pos - P;
    float distC = rtLength(dc);
    if (L.type == RT_LIGHT_SPOT && !L.overshoot)
    {
        float c = distC > 0.0f ? rtDot(-dc * (1.0f / distC), L.dir) : 1.0f;
        atten *= rtSmoothstep(L.fall, L.hot, c);
    }
    if (L.decay > 0 && L.decayRadius > 0.0f && distC > L.decayRadius)
    {
        float k = L.decayRadius / distC;
        atten *= (L.decay == 1) ? k : k * k;
    }
    if (L.useFarAtten)
        atten *= 1.0f - rtSmoothstep(L.farStart, L.farEnd, distC);
    if (L.iesNV > 0)
        atten *= rtIesLookup(s, L, -toLight);
    return atten;
}

// Fills the parts of RtSurface that depend on the hit.
RT_FUNC void rtMakeSurface(const RtScene& s, const RtHit& h, RtVec3 d, RtVec3 Ng, float footprint, RtSurface& sf)
{
    sf.tri = h.tri;
    sf.bu = h.u;
    sf.bv = h.v;
    const RtTriUV& t = s.uvs[h.tri];
    float w = 1.0f - h.u - h.v;
    sf.u = t.u0 * w + t.u1 * h.u + t.u2 * h.v;
    sf.v = t.v0 * w + t.v1 * h.u + t.v2 * h.v;
    sf.footprint = footprint;
    float c = fabsf(rtDot(d, Ng));
    sf.invCos = 1.0f / rtMaxf(c, 0.2f);
}

// Does this material block light completely (no transparency or refraction)?
// How much light passes straight through (Standard refraction, PBR glass).
RT_FUNC float rtTransmits(const RtMaterial& m)
{
    float t = rtClamp01(m.refractAmt);
    if (m.model != RT_MODEL_STANDARD) t = rtMaxf(t, rtClamp01(m.transmission) * (1.0f - rtClamp01(m.metallic)));
    return t;
}

RT_FUNC bool rtIsOpaque(const RtMaterial& m)
{
    return m.opacity >= 1.0f && !rtSlotOn(m.opacityMap) && rtTransmits(m) <= 0.0f;
}

// Shadow triangles in a leaf. Multiplies their transmission into trans;
// returns false once (almost) no light gets through.
RT_FUNC bool rtShadowLeaf(const RtScene& s, int first, int count, RtVec3 o, RtVec3 d, float maxDist, float& trans)
{
    for (int i = first; i < first + count; i++)
    {
        float t, u, v;
        if (!rtIntersectTri(s.tris[i], o, d, maxDist, t, u, v)) continue;
        const RtTri& tr = s.tris[i];
        const RtMaterial* mp = &s.materials[tr.material];
        if (mp->model == RT_MODEL_BLEND) mp = &s.materials[mp->blendSub[0]];
        const RtMaterial& m = *mp;
        if (rtIsOpaque(m)) { trans = 0.0f; return false; }
        float op = m.opacity;
        if (rtSlotOn(m.opacityMap))
        {
            RtHit h; h.t = t; h.u = u; h.v = v; h.tri = i;
            RtSurface sf;
            RtVec3 ng = rtNormalize(rtCross(tr.e1, tr.e2));
            rtMakeSurface(s, h, d, ng, 0.0f, sf);
            sf.P = o + d * t;
            sf.N = rtDot(ng, d) > 0.0f ? -ng : ng;
            sf.V = -d;
            op = rtOpacity(s, m, sf);
        }
        float block = rtClamp01(op) * (1.0f - rtTransmits(m));
        trans *= 1.0f - block;
        if (trans <= 0.004f) { trans = 0.0f; return false; }
    }
    return true;
}

// Light transmitted from P along dir for maxDist: 0 = fully shadowed,
// 1 = unshadowed. Transparent and refractive surfaces let light through
// (straight, without caustics), like Max's ray-traced shadows. The
// product of transmissions doesn't depend on order, so this visits hits
// in any order and stops at the first opaque one, which is much cheaper
// than finding them nearest-first.
RT_FUNC float rtShadow(const RtScene& s, RtVec3 P, RtVec3 dir, float maxDist)
{
    if (s.numNodes <= 0) return 1.0f;
    RtVec3 invD = rtV(rtSafeInv(dir.x), rtSafeInv(dir.y), rtSafeInv(dir.z));
    int stack[RT_TRAVERSAL_STACK];
    int sp = 0;
    int cur = 0;
    float trans = 1.0f;
    for (;;)
    {
        const RtBVHNode& n = s.nodes[cur];
        float tl = 0.0f, tr = 0.0f;
        bool hl = n.left >= 0 && rtIntersectBox(n.lmin, n.lmax, P, invD, maxDist, tl);
        bool hr = n.right >= 0 && rtIntersectBox(n.rmin, n.rmax, P, invD, maxDist, tr);
        if (hl && n.lcount > 0)
        {
            if (!rtShadowLeaf(s, n.left, n.lcount, P, dir, maxDist, trans)) return 0.0f;
            hl = false;
        }
        if (hr && n.rcount > 0)
        {
            if (!rtShadowLeaf(s, n.right, n.rcount, P, dir, maxDist, trans)) return 0.0f;
            hr = false;
        }
        if (hl && hr)
        {
            cur = n.left;
            if (sp < RT_TRAVERSAL_STACK) stack[sp++] = n.right;
            continue;
        }
        if (hl) { cur = n.left; continue; }
        if (hr) { cur = n.right; continue; }
        if (sp == 0) break;
        cur = stack[--sp];
    }
    return trans;
}

// Direct lighting from the scene's lights (area lights are sampled
// several times for soft shadows).
RT_FUNC RtVec3 rtDirectLight(const RtScene& s, RtVec3 P, RtVec3 N, RtVec3 Ng,
                             RtVec3 V, const RtBsdf& b, RtVec3 emission, unsigned int& rng)
{
    const float kPi = 3.14159265358979f;
    RtVec3 Pofs = P + Ng * s.eps;
    RtVec3 col = b.kd * s.ambient + emission;
    float ndv = rtMaxf(rtDot(N, V), 1e-4f);
    for (int li = 0; li < s.numLights; li++)
    {
        const RtLight& L = s.lights[li];
        int n = (L.shape == RT_SHAPE_POINT) ? 1 : (s.lightSamples > 0 ? s.lightSamples : 1);
        float inv = 1.0f / n;
        for (int k = 0; k < n; k++)
        {
            float r1 = n > 1 ? rtRand(rng) : 0.5f, r2 = n > 1 ? rtRand(rng) : 0.5f;
            RtVec3 Ldir; float dist;
            float att = rtLightSample(s, L, P, r1, r2, Ldir, dist) * inv;
            if (att <= 0.0f) continue;
            float ndl = rtDot(N, Ldir);
            if (ndl <= 0.0f || rtDot(Ng, Ldir) <= 0.0f) continue;

            if (L.shadows)
            {
                float tmax = (dist >= RT_INF) ? RT_INF : dist - 2.0f * s.eps;
                if (tmax > 0.0f) att *= rtShadow(s, Pofs, Ldir, tmax);
                if (att <= 0.0f) continue;
            }

            RtVec3 lc = L.color * att;
            col = col + b.kd * lc * ndl;

            RtVec3 H = rtNormalize(Ldir + V);
            float ndh = rtDot(N, H);
            if (!b.pbr)
            {
                if (ndh > 0.0f && b.specExp > 0.0f && b.specLevel > 0.0f)
                    col = col + b.specular * lc * (b.specLevel * powf(ndh, b.specExp));
            }
            else if (ndh > 0.0f)
            {
                // GGX specular. Lights in Max give diffuse = colour x N.L, i.e.
                // the BRDF times pi, so the specular term is scaled the same way.
                float a2 = b.alpha * b.alpha;
                float vdh = rtMaxf(rtDot(V, H), 0.0f);
                RtVec3 F = rtSpecF(b, vdh);
                float spec = rtGgxD(ndh, a2) * rtGgxG(ndv, ndl, b.alpha) / (4.0f * ndv * ndl);
                col = col + F * lc * (spec * ndl * kPi);
            }
        }
    }

    // Glowing triangles as lights (GI on): one sample, weighted against
    // finding them with a diffuse bounce (MIS), diffuse light only.
    if (s.giEnabled && s.numEmit > 0 && s.emitTotal > 0.0f && rtMax3(b.kd) > 0.0f)
    {
        float r = rtRand(rng);
        int k = rtCdfSearch(s.emitCdf, s.numEmit, r);
        int ti = s.emitTris[k];
        const RtTri& et = s.tris[ti];
        const RtMaterial& em = s.materials[et.material];
        float a1 = rtRand(rng), a2 = rtRand(rng);
        float sq = sqrtf(a1);
        float bu = sq * (1.0f - a2), bv = sq * a2;
        RtVec3 Q = et.v0 + et.e1 * bu + et.e2 * bv;
        RtVec3 d = Q - P;
        float d2 = rtDot(d, d);
        if (d2 > 1e-12f)
        {
            float dist = sqrtf(d2);
            RtVec3 dir = d * (1.0f / dist);
            RtVec3 nl = rtCross(et.e1, et.e2);
            float nlen = rtLength(nl);
            float cosl = nlen > 0.0f ? fabsf(rtDot(nl, dir)) / nlen : 0.0f;
            float ndl = rtDot(N, dir);
            if (cosl > 1e-4f && ndl > 0.0f && rtDot(Ng, dir) > 0.0f)
            {
                float level = rtEmitLevel(em);
                float pdfW = level / s.emitTotal * d2 / cosl;          // solid angle
                float vis = rtShadow(s, Pofs, dir, dist - 2.0f * s.eps - dist * 1e-4f);
                if (vis > 0.0f && pdfW > 0.0f)
                {
                    RtSurface es;
                    es.tri = ti; es.bu = bu; es.bv = bv;
                    const RtTriUV& tu = s.uvs[ti];
                    float w0 = 1.0f - bu - bv;
                    es.u = tu.u0 * w0 + tu.u1 * bu + tu.u2 * bv;
                    es.v = tu.v0 * w0 + tu.v1 * bu + tu.v2 * bv;
                    es.footprint = 0.0f; es.invCos = 1.0f;
                    es.P = Q; es.N = nl * (1.0f / nlen); es.V = -dir;
                    RtVec3 Le = rtEmission(s, em, es);
                    float pdfDiff = ndl * (1.0f / kPi);
                    float w = pdfW * pdfW / (pdfW * pdfW + pdfDiff * pdfDiff);
                    col = col + b.kd * Le * (vis * ndl * w / (kPi * pdfW));
                }
            }
        }
    }
    return col;
}

// Pending ray in the shading loop (a stack replaces recursion, which
// GPUs handle poorly).
struct RtRayTask
{
    RtVec3 o, d;
    RtVec3 weight;      // contribution of this ray to the pixel
    float  travelled;   // distance from the camera, for texture filtering
    float  pdfDiffuse;  // > 0: diffuse bounce, with this direction pdf (for MIS)
    int    depth;       // reflection/refraction bounces so far
    int    giDepth;     // diffuse bounces so far
    int    layers;      // transparency layers so far
    int    primary;     // still the camera ray (counts towards alpha)
};

#define RT_RAY_STACK 12


// Power heuristic for combining sky sampling and diffuse bounces.
RT_FUNC float rtMis(float a, float b) { float a2 = a * a; return a2 / rtMaxf(a2 + b * b, 1e-20f); }

// V-Ray Blend: pick one layer for this sample. Coat i shows with weight
// b_i x (1 - b_j) for all coats j above it; the base with what is left.
RT_FUNC int rtPickBlend(const RtScene& s, const RtMaterial& bm, const RtSurface& sf, float r)
{
    float w[5];
    float keep = 1.0f;
    for (int i = bm.blendCount - 1; i >= 0; i--)
    {
        RtVec3 c = rtSlotColor(s, bm.blendMap[i], sf, bm.blendW[i]);
        float bi = rtClamp01(rtLuminance(c));
        w[i + 1] = bi * keep;
        keep *= 1.0f - bi;
    }
    w[0] = keep;
    float acc = 0.0f;
    for (int i = 0; i < bm.blendCount; i++)
    {
        acc += w[i + 1];
        if (r < acc) return bm.blendSub[i + 1];
    }
    return bm.blendSub[0];
}

// Shade one camera ray. (sx, sy) is the screen position, used for
// screen-mapped backgrounds; seed makes this sample's random numbers.
// Returns rgb in out, coverage in alpha.
RT_FUNC void rtShadeRay(const RtScene& s, RtVec3 o, RtVec3 d, float sx, float sy, unsigned int seed,
                        RtVec3& out, float& alpha)
{
    const float kInvPi = 0.318309886f;
    unsigned int rng = rtHash(seed);

    RtRayTask stack[RT_RAY_STACK];
    int sp = 0;
    stack[sp].o = o; stack[sp].d = d; stack[sp].weight = rtV(1.0f, 1.0f, 1.0f);
    stack[sp].travelled = 0.0f; stack[sp].pdfDiffuse = 0.0f;
    stack[sp].depth = 0; stack[sp].giDepth = 0; stack[sp].layers = 0; stack[sp].primary = 1;
    sp++;

    RtVec3 result = rtV(0.0f, 0.0f, 0.0f);
    float escaped = 0.0f;      // camera-ray weight that reached the background
    bool skySampling = s.giEnabled && s.envCdfW > 0;

    while (sp > 0)
    {
        RtRayTask task = stack[--sp];

        RtHit h;
        if (!rtTrace(s, task.o, task.d, RT_INF, false, h))
        {
            if (task.pdfDiffuse > 0.0f)
            {
                // Diffuse bounce reached the sky.
                float w = skySampling ? rtMis(task.pdfDiffuse, rtSkyPdf(s, task.d)) : 1.0f;
                result = result + task.weight * rtSkyRadiance(s, task.d) * w;
            }
            else
                result = result + task.weight * rtBackground(s, task.d, sx, sy);
            if (task.primary) escaped += (task.weight.x + task.weight.y + task.weight.z) * (1.0f / 3.0f);
            continue;
        }

        const RtTri& tr = s.tris[h.tri];
        const RtTriShade& sh = s.shade[h.tri];

        RtVec3 P = task.o + task.d * h.t;
        float travelled = task.travelled + h.t;
        RtVec3 Ngeo = rtNormalize(rtCross(tr.e1, tr.e2));   // as modelled
        bool entering = rtDot(task.d, Ngeo) < 0.0f;
        RtVec3 Ng = entering ? Ngeo : -Ngeo;                 // faces the ray
        float w = 1.0f - h.u - h.v;
        RtVec3 N = rtNormalize(sh.n0 * w + sh.n1 * h.u + sh.n2 * h.v);
        if (rtDot(N, Ngeo) < 0.0f) N = -N;
        if (!entering) N = -N;

        float footprint = (s.cam.ortho ? s.cam.pixelSpread : travelled * s.cam.pixelSpread) * s.aaScale;
        RtSurface sf;
        rtMakeSurface(s, h, task.d, Ng, footprint, sf);
        sf.P = P;
        sf.N = N;
        sf.V = -task.d;
        int mIndex = tr.material;
        if (s.materials[mIndex].model == RT_MODEL_BLEND)
            mIndex = rtPickBlend(s, s.materials[mIndex], sf, rtRand(rng));
        const RtMaterial& m = s.materials[mIndex];
        N = rtBumpNormal(s, m, sf, N);
        if (rtSlotOn(m.normalMap)) N = rtNormalMapN(s, m, sf, N);
        if (rtDot(N, Ng) < 0.0f) N = rtNormalize(N - Ng * (1.01f * rtDot(N, Ng)));

        RtVec3 diffuse = rtDiffuseColor(s, m, sf);
        float  specLevel = rtSpecLevel(s, m, sf);
        float  a = rtOpacity(s, m, sf);
        float  refl = rtClamp01(m.reflectAmt);
        float  refr = rtClamp01(m.refractAmt);

        RtVec3 V = -task.d;
        float ndv = rtMaxf(rtDot(N, V), 1e-4f);
        RtBsdf b;
        rtMakeBsdf(s, m, sf, diffuse, specLevel, ndv, b);
        diffuse = b.kd;
        RtVec3 surfW = task.weight * (a * (1.0f - refr));    // weight of the surface itself
        RtVec3 emit = rtEmission(s, m, sf);
        if (task.pdfDiffuse > 0.0f && s.giEnabled && s.numEmit > 0 && s.emitTotal > 0.0f)
        {
            // Reached by a diffuse bounce: weight against sampling it as a light.
            float level = rtEmitLevel(m);
            float cosl = fabsf(rtDot(Ngeo, task.d));
            if (level > 0.0f && cosl > 1e-4f)
            {
                float pdfW = level / s.emitTotal * h.t * h.t / cosl;
                emit = emit * (task.pdfDiffuse * task.pdfDiffuse / (task.pdfDiffuse * task.pdfDiffuse + pdfW * pdfW));
            }
        }
        RtVec3 col = rtDirectLight(s, P, N, Ng, V, b, emit, rng);
        result = result + surfW * col;

        // Global illumination: light bouncing off other surfaces and the sky.
        bool diffuseGI = s.giEnabled && task.giDepth < s.giBounces && rtMax3(diffuse) > 0.0f
                         && rtMax3(surfW) > 0.004f;
        RtVec3 Pofs = P + Ng * s.eps;
        if (diffuseGI && skySampling)
        {
            // Sky sample, weighted against the diffuse bounce (MIS).
            float pdfSky;
            RtVec3 dir = rtSkySample(s, rtRand(rng), rtRand(rng), pdfSky);
            float cosN = rtDot(N, dir);
            if (pdfSky > 0.0f && cosN > 0.0f && rtDot(Ng, dir) > 0.0f)
            {
                float vis = rtShadow(s, Pofs, dir, RT_INF);
                if (vis > 0.0f)
                {
                    float pdfDiff = cosN * kInvPi;
                    float wMis = rtMis(pdfSky, pdfDiff);
                    RtVec3 Le = rtSkyRadiance(s, dir);
                    result = result + surfW * diffuse * Le * (vis * cosN * kInvPi * wMis / pdfSky);
                }
            }
        }

        bool canBounce = task.depth < s.maxDepth;
        RtVec3 R = task.d - N * (2.0f * rtDot(task.d, N));
        if (rtDot(R, Ng) < 0.0f) R = rtNormalize(R - Ng * (2.0f * rtDot(R, Ng)));

        // The ways this ray can continue, and how much each contributes.
        RtVec3 wDiff   = surfW * diffuse;
        RtVec3 wBehind = task.weight * (1.0f - a);
        RtVec3 wRefr   = task.weight * (a * refr);
        RtVec3 wRefl   = task.weight * (a * refl);
        const float kMinW = 0.004f;
        float qDiff   = diffuseGI ? rtMax3(wDiff) : 0.0f;
        float qBehind = (a < 1.0f && task.layers < 8) ? rtMax3(wBehind) : 0.0f;
        float qRefr   = (refr > 0.0f && canBounce) ? rtMax3(wRefr) : 0.0f;
        float qRefl   = (refl > 0.0f && canBounce) ? rtMax3(wRefl) : 0.0f;

        // PBR: one sampled GGX direction for the glossy reflection and one
        // for the (rough) transmission.
        RtVec3 wSpec = rtV(0.0f, 0.0f, 0.0f), wTrans = wSpec, dSpec = R, dTrans = task.d;
        float qSpec = 0.0f, qTrans = 0.0f;
        if (b.pbr && canBounce)
        {
            RtVec3 H = rtGgxSampleH(N, b.alpha, rtRand(rng), rtRand(rng));
            float vdh = rtDot(V, H);
            if (vdh > 0.0f)
            {
                RtVec3 L = H * (2.0f * vdh) - V;
                float ndl = rtDot(N, L), ndh = rtMaxf(rtDot(N, H), 1e-4f);
                if (ndl > 0.0f && rtDot(L, Ng) > 0.0f)
                {
                    RtVec3 F = rtSpecF(b, vdh);
                    // Estimator for D-sampled GGX: F * G * (V.H) / ((N.V)(N.H)).
                    float w = rtGgxG(ndv, ndl, b.alpha) * vdh / (ndv * ndh);
                    wSpec = surfW * F * w;
                    dSpec = L;
                    qSpec = rtMax3(wSpec);
                }
            }
            if (b.trans > 0.0f)
            {
                // Refraction may be rougher or smoother than reflection (V-Ray).
                RtVec3 HT = H;
                float cosi = vdh;
                if (b.alphaT != b.alpha)
                {
                    HT = rtGgxSampleH(N, b.alphaT, rtRand(rng), rtRand(rng));
                    cosi = rtDot(V, HT);
                }
                float eta = entering ? 1.0f / rtMaxf(m.ior, 1e-3f) : rtMaxf(m.ior, 1e-3f);
                float k = 1.0f - eta * eta * (1.0f - cosi * cosi);
                if (cosi > 0.0f && k >= 0.0f)
                {
                    dTrans = rtNormalize(task.d * eta + HT * (eta * cosi - sqrtf(k)));
                    if (rtDot(dTrans, Ng) < 0.0f)
                    {
                        wTrans = surfW * b.transTint * b.trans;
                        if (m.model == RT_MODEL_VRAY && entering) wTrans = wTrans * m.fogColor;
                        qTrans = rtMax3(wTrans);
                    }
                }
            }
        }
        if (qSpec < kMinW) qSpec = 0.0f;
        if (qTrans < kMinW) qTrans = 0.0f;
        if (qDiff < kMinW) qDiff = 0.0f;
        if (qBehind < kMinW) qBehind = 0.0f;
        if (qRefr < kMinW) qRefr = 0.0f;
        if (qRefl < kMinW) qRefl = 0.0f;

        // With GI on, follow just ONE continuation, picked in proportion to
        // its contribution, with its weight scaled to compensate. One ray
        // per GPU thread keeps memory traffic low, and the many samples per
        // pixel average the choice out. With GI off (few samples), follow
        // all of them so glass and mirrors stay noise-free.
        if (s.giEnabled)
        {
            float Q = qDiff + qBehind + qRefr + qRefl + qSpec + qTrans;
            if (Q <= 0.0f) continue;
            float r = rtRand(rng) * Q;
            int pick = -1;
            float q[6] = { qDiff, qBehind, qRefr, qRefl, qSpec, qTrans };
            for (int i = 0; i < 6; i++)
            {
                if (q[i] <= 0.0f) continue;
                pick = i;
                if (r < q[i]) break;
                r -= q[i];
            }
            if (pick < 0) continue;
            float scale = Q / q[pick];
            wDiff = wDiff * scale; wBehind = wBehind * scale; wRefr = wRefr * scale;
            wRefl = wRefl * scale; wSpec = wSpec * scale; wTrans = wTrans * scale;
            if (pick != 0) qDiff = 0.0f;
            if (pick != 1) qBehind = 0.0f;
            if (pick != 2) qRefr = 0.0f;
            if (pick != 3) qRefl = 0.0f;
            if (pick != 4) qSpec = 0.0f;
            if (pick != 5) qTrans = 0.0f;
        }

        // Diffuse bounce (cosine-weighted: the cosine and pdf cancel).
        if (qDiff > 0.0f && sp < RT_RAY_STACK)
        {
            RtVec3 dir = rtCosineSample(N, rtRand(rng), rtRand(rng));
            if (rtDot(dir, Ng) > 0.0f)
            {
                RtRayTask& t = stack[sp++];
                t.o = Pofs; t.d = dir; t.weight = wDiff;
                t.travelled = travelled; t.pdfDiffuse = rtMaxf(rtDot(N, dir) * kInvPi, 1e-6f);
                t.depth = task.depth; t.giDepth = task.giDepth + 1; t.layers = task.layers;
                t.primary = 0;
            }
        }

        // Behind a transparent (opacity) surface: continue straight on.
        if (qBehind > 0.0f && sp < RT_RAY_STACK)
        {
            RtRayTask& t = stack[sp++];
            t.o = P - Ng * s.eps; t.d = task.d; t.weight = wBehind;
            t.travelled = travelled; t.pdfDiffuse = task.pdfDiffuse;
            t.depth = task.depth; t.giDepth = task.giDepth; t.layers = task.layers + 1;
            t.primary = task.primary;
        }

        // Refraction (Raytrace map in the Refraction slot).
        if (qRefr > 0.0f && sp < RT_RAY_STACK)
        {
            float eta = entering ? 1.0f / rtMaxf(m.ior, 1e-3f) : rtMaxf(m.ior, 1e-3f);
            float cosi = -rtDot(N, task.d);
            float k = 1.0f - eta * eta * (1.0f - cosi * cosi);
            RtRayTask& t = stack[sp++];
            if (k >= 0.0f)
            {
                t.d = rtNormalize(task.d * eta + N * (eta * cosi - sqrtf(k)));
                t.o = P - Ng * s.eps;
            }
            else
            {
                t.d = R;                      // total internal reflection
                t.o = P + Ng * s.eps;
            }
            t.weight = wRefr; t.travelled = travelled; t.pdfDiffuse = 0.0f;
            t.depth = task.depth + 1; t.giDepth = task.giDepth; t.layers = task.layers; t.primary = 0;
        }

        // PBR glossy reflection.
        if (qSpec > 0.0f && sp < RT_RAY_STACK)
        {
            RtRayTask& t = stack[sp++];
            t.o = P + Ng * s.eps; t.d = dSpec; t.weight = wSpec;
            t.travelled = travelled; t.pdfDiffuse = 0.0f;
            t.depth = task.depth + 1; t.giDepth = task.giDepth; t.layers = task.layers; t.primary = 0;
        }

        // PBR transmission (glass), rough if the material is rough.
        if (qTrans > 0.0f && sp < RT_RAY_STACK)
        {
            RtRayTask& t = stack[sp++];
            t.o = P - Ng * s.eps; t.d = dTrans; t.weight = wTrans;
            t.travelled = travelled; t.pdfDiffuse = 0.0f;
            t.depth = task.depth + 1; t.giDepth = task.giDepth; t.layers = task.layers; t.primary = 0;
        }

        // Reflection (Raytrace / Reflect-Refract / Flat Mirror map), added
        // on top as in Max's Standard material.
        if (qRefl > 0.0f && sp < RT_RAY_STACK)
        {
            RtRayTask& t = stack[sp++];
            t.o = P + Ng * s.eps; t.d = R; t.weight = wRefl;
            t.travelled = travelled; t.pdfDiffuse = 0.0f;
            t.depth = task.depth + 1; t.giDepth = task.giDepth; t.layers = task.layers; t.primary = 0;
        }
    }

    alpha = rtClamp01(1.0f - escaped);
    out = result;
}

// Total samples per pixel: aaGrid x aaGrid sub-pixel positions, each
// traced s.pathsPerSample times (more paths = less GI/soft-shadow noise).
RT_FUNC int rtSamplesPerPixel(const RtScene& s, int aa)
{
    return aa * aa * (s.pathsPerSample > 0 ? s.pathsPerSample : 1);
}

// Adds samples [s0, s1) of pixel (x, y) to sum (rgb + alpha, not yet
// divided). Splitting a pixel's samples across calls gives the same
// result as one call, so the GPU can keep each launch short.
RT_FUNC void rtRenderSamples(const RtScene& s, int x, int y, int aa, int s0, int s1, float* sum)
{
    int paths = s.pathsPerSample > 0 ? s.pathsPerSample : 1;
    bool jitter = paths > 1 || s.giEnabled;
    unsigned int pixelSeed = rtHash((unsigned int)(y * 65537 + x) ^ 0x9e3779b9u);
    for (int k = s0; k < s1; k++)
    {
        int stratum = k / paths;
        int i = stratum % aa, j = stratum / aa;
        unsigned int seed = rtHash(pixelSeed + (unsigned int)k * 0x85ebca6bu);
        unsigned int jr = seed;
        float jx = jitter ? rtRand(jr) : 0.5f, jy = jitter ? rtRand(jr) : 0.5f;
        float sx = x + (i + jx) / aa;
        float sy = y + (j + jy) / aa;
        RtVec3 o, d, c;
        float a;
        rtCameraRay(s.cam, sx, sy, o, d);
        rtShadeRay(s, o, d, sx, sy, seed, c, a);
        // Camera exposure (physical camera / manual) and vignetting.
        c = c * s.exposure;
        if (s.vignette > 0.0f && !s.cam.ortho)
        {
            RtVec3 fwd = rtNormalize(-s.cam.row2);
            float cs = rtDot(d, fwd);
            float c4 = cs * cs * cs * cs;
            c = c * (1.0f - s.vignette * (1.0f - c4));
        }
        // Clamp extreme samples so a rare bright path doesn't leave a
        // white speck (a common path-tracing safeguard).
        float mx = rtMax3(c);
        if (mx > s.sampleClamp && s.sampleClamp > 0.0f) c = c * (s.sampleClamp / mx);
        sum[0] += c.x; sum[1] += c.y; sum[2] += c.z; sum[3] += a;
    }
}

// Renders one pixel completely (all samples, averaged).
RT_FUNC void rtRenderPixel(const RtScene& s, int x, int y, int aa, float* rgba)
{
    int n = rtSamplesPerPixel(s, aa);
    float sum[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    rtRenderSamples(s, x, y, aa, 0, n, sum);
    float inv = 1.0f / (float)n;
    rgba[0] = sum[0] * inv; rgba[1] = sum[1] * inv; rgba[2] = sum[2] * inv; rgba[3] = sum[3] * inv;
}

#endif // RTCORE_H
