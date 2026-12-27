/**********************************************************************
    rtcore.h - GPU Render ray tracing core

    Plain data structures and inline tracing functions, written so the
    same code compiles both as ordinary C++ (CPU renderer, denoiser guide,
    VS2005) and as CUDA device code (gpukernel.cu). Keep it free of Max
    SDK types, STL and virtual functions.

    Contents: BVH traversal, textures and procedural map programs,
    Standard / PBR (GGX) materials with absorption, lights (area, IES,
    glowing triangles), environment importance sampling, depth of field,
    and the path tracer (rtShadeRay) with exposure.

    Conventions follow 3ds Max: row vectors, camera looks down -Z,
    X right, Y up.
 **********************************************************************/
#ifndef RTCORE_H
#define RTCORE_H

// Feature level. The GPU back ends compile this file three times (each in
// its own namespace, see gpukernel.cu) and run the smallest program that can
// draw the scene, because unused features still cost registers and stack:
//   0  everything
//   1  without the realism features of 2.1 and later: haze, fade distance, clouds,
//      voxel volumes, subsurface, clear coat, sheen, dispersion, nesting,
//      low-noise sampling, longer light paths, bounce-only clamp, light tree
//   2  also without procedural maps, atmospheres, motion blur, caustics,
//      anisotropy and render elements
// rtSceneLevel says which one a scene needs. The structs that cross to the
// back ends are the same on every level.
#ifndef RT_LEVEL
#define RT_LEVEL 0
#endif
#define RT_L1(c) (RT_LEVEL < 1 && (c))      // features only level 0 has
#define RT_L2(c) (RT_LEVEL < 2 && (c))      // features levels 0 and 1 have

#ifndef RT_NO_INCLUDES
#include <math.h>
#endif

#ifdef RT_OPTIX
// OptiX programs (cuda/optix_path.cu): rays go to the RT cores (rtOptixHit /
// rtOptixBlocked), which only inlined functions may call.
#define RT_FUNC __device__ __forceinline__
#define RT_FUNC_CALL __device__ __noinline__
#define RT_FUNC_TRACE __device__ __forceinline__
#elif defined(__CUDACC__)
#define RT_FUNC __host__ __device__ __forceinline__
#define RT_FUNC_CALL __host__ __device__ __noinline__   // real call: keeps big, rarely-hot code out of line
#define RT_FUNC_TRACE RT_FUNC_CALL                       // ... of functions that trace rays
#else
// Plain inline on the CPU: forcing everything inline makes the VS2005
// optimiser hang on the large shading function.
#define RT_FUNC inline
#define RT_FUNC_CALL inline
#define RT_FUNC_TRACE inline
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

// Per-corner shading normals (smoothing groups already resolved), each
// packed into 32 bits (rtOctEncode / rtOctDecode).
struct RtTriShade
{
    unsigned int n0, n1, n2;
    int    object;      // index into RtScene::objects (procedural maps in object space), -1 = none
    int    tag;         // the Max object it came from (render elements: Object ID), -1 = none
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
enum { RT_TEX_UWRAP = 1, RT_TEX_VWRAP = 2, RT_TEX_UMIRROR = 4, RT_TEX_VMIRROR = 8,
       // Block-compressed (4x4 texel blocks): BC1 = colour, 2 words per
       // block; BC3 = colour + alpha, 4 words per block.
       RT_TEX_BC1 = 16, RT_TEX_BC3 = 32,
       // A Bitmap map set to Mono Channel Output Alpha.
       RT_TEX_MONO_ALPHA = 64 };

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
    float procUnit;   // world length of one map unit (bump), 0 = one UV unit, < 0: that many UV units
    float amount;     // 0..1
    float uvm[6];     // u' = u*uvm[0] + v*uvm[2] + uvm[4]; v' = u*uvm[1] + v*uvm[3] + uvm[5]
};

// Procedural map operations.
enum { RT_OP_CONST = 0, RT_OP_BITMAP = 1, RT_OP_CHECKER = 2, RT_OP_NOISE = 3, RT_OP_GRADIENT = 4,
       RT_OP_MIX = 5, RT_OP_FALLOFF = 6, RT_OP_MARBLE = 7, RT_OP_WOOD = 8, RT_OP_DENT = 9,
       RT_OP_SMOKE = 10, RT_OP_CELLULAR = 11, RT_OP_OUTPUT = 12, RT_OP_TINT = 13, RT_OP_CCORRECT = 14,
       RT_OP_COMPLAYER = 15, RT_OP_PREMUL = 16, RT_OP_SPECKLE = 17, RT_OP_STUCCO = 18, RT_OP_WAVES = 19,
       RT_OP_DATA = 20, RT_OP_AO = 21, RT_OP_TILES = 22, RT_OP_CURVE = 23 };
// RT_OP_DATA ops hold numbers for the op before them (Waves: 3 waves of
// centre xyz, period, rate per op, in m[] then p[]); they are skipped.
enum { RT_PC_UV = 0, RT_PC_OBJECT = 1, RT_PC_WORLD = 2 };
#define RT_PROC_REGS 12
#define RT_CURVE_N 53     // RT_OP_CURVE: values per channel (3 x 54 numbers = 9 data ops)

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

// An instance: a mesh (object-space triangles with their own BVH, root
// node 'root') placed in the world by a transform. o2w / w2o are 3x4
// row-major (as rtXform). 'object' indexes RtScene::objects for
// object-space maps.
struct RtInstance
{
    float o2w[12];
    float w2o[12];
    int   root;
    int   object;
    int   tag;          // the Max object (render elements: Object ID)
    int   motion;       // RtScene::motions entry (motion blur), -1 = not moving
    int   deformed;     // 1: the mesh changes shape during the shutter (motion blur)
    int   deformOff;    // ... its triangle i at shutter close is deformTris[i + deformOff]
};

// Motion blur: how an instance moves while the shutter is open. Keys at
// shutter open, middle and close: rotation (unit quaternion x, y, z, w)
// and position; the rest of the 3x3 part (scale, shear) at open and
// close. world = R * P * p + T (column vectors), interpolated per ray.
struct RtInstMotion
{
    float  q[3][4];
    RtVec3 T[3];
    float  P[2][9];
    float  pad;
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
    float  reflectAmt;   // ray-traced reflection amount (0 = none); Standard: tinted by the specular colour, as Max's Blinn/Phong
    float  selfIllumAmt; // Standard, Self-Illumination amount: the diffuse colour (map included) replaces this share of the lighting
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

    // Absorption inside transmissive materials (coloured water, tinted
    // glass): the light left after one scene unit, per channel. (1,1,1) =
    // clear. Light fades with the distance travelled inside.
    RtVec3 absorb;

    // Translucency: light arriving from behind a thin surface (leaves,
    // paper, curtains) shows through on the side facing the viewer.
    // GPU PBR: translucent = colour x amount, applied to the base colour,
    // and translMix = amount takes that share away from the diffuse.
    // Standard (Translucent Shader): translucent = translucent colour,
    // translMix = 0, as in Max.
    RtVec3 translucent;
    float  translMix;
    // Translucency colour map: replaces the translucent colour (GPU PBR:
    // the tint, still scaled by the amount).
    RtMapSlot translMap;
    // GPU PBR anisotropy (brushed metal): 0 = round highlights, 1 = most
    // stretched. Highlights stretch along the UV's U direction, turned by
    // anisoRotation (radians) around the normal.
    float  anisotropy, anisoRotation;
    // 1: the object's Cast Shadows is off (Object Properties): shadow rays
    // pass through it; it still shows, reflects and takes part in GI.
    int    noShadow;
    // GPU PBR extras (0 = off): sheen amount (cloth rim), clear coat weight
    // and its roughness^2, subsurface mean free path (scene units), and
    // dispersion (IOR spread between red and blue).
    float  sheen, coat, coatAlpha, sssRadius, dispersion;
    // Glass/liquid nesting (0 = off): where two such objects overlap, the
    // higher number is what is really there (water slightly inside its glass).
    int    priority;

    // --- 3.0 ---
    int    flags;               // RT_MF_*
    // Materials made of two others (Blend, Double Sided, Top/Bottom, Composite,
    // Shellac): mixB covers mixA by the amount rtMixAmount gives. The other
    // fields are a copy of mixA's.
    int    mixKind, mixA, mixB; // RT_MIX_*
    float  mixAmt, mixLo, mixHi;
    RtMapSlot mixMap;
    float  wireSize;            // RT_MF_WIRE: line width, scene units or pixels
    float  opacFall;            // Standard, Falloff: opacity x (1 - opacFall |N.V|)
    float  matteBright;         // RT_MF_MATTE: Shadow Brightness
    // Reflectivity set by hand (Arch & Design, Architectural): reflCol x
    // refl0 seen straight on, x refl90 at the edge. refl90 0 = from the model.
    float  refl0, refl90;
    RtVec3 reflCol;
    // RT_MF_TRANSCOL: what glass lets through, and the roughness of that.
    RtVec3 transCol;
    float  transRough;
    float  reflDim;             // takes this share off the mirrored surroundings, not off highlights (Architectural)
    int    extra;               // RtScene::matExtra entry + 1; 0 = none
};

// What only some materials have (level 0): kept apart from RtMaterial, so the
// others don't carry it.
struct RtMatExtra
{
    int    flags;               // RT_X_*
    float  roundR;              // round corners: radius, world units
    float  aoDist;              // ambient occlusion: how far it looks, the darkest it gets, light it adds
    RtVec3 aoDark, aoAmbient;
    float  reflDist;            // reflections fade out over this distance, to a colour or the background
    RtVec3 reflDistCol;
    float  diffRough;           // Oren-Nayar roughness (radians)
    RtMapSlot reflColMap, reflGlossMap, refrColMap, refrGlossMap, addMap;
    // Ink 'n Paint: bands of light and shade, lines (width in pixels).
    int    paintLevels;
    RtVec3 shadeCol, inkSpecCol, inkCol;
    float  shadeAmt, inkSpecExp, inkWidth;
    // Car paint: colours at the edge and facing the light, two highlights.
    RtVec3 edgeCol, litCol, spec1Col, spec2Col;
    float  edgeBias, litBias, diffBias, spec1Exp, spec2Exp;
    // Metal flakes: how many cells hold one (0..1), their size, how far they
    // tilt, colour, roughness^2.
    float  flakes, flakeSize, flakeTilt, flakeAlpha;
    RtVec3 flakeCol;
    // Thin film (soap bubble, oil): thickness in nanometres, how much it varies.
    float  filmNm, filmVary, filmIor;
    // Hair: 1 soft (Kajiya-Kay), 2 realistic (Marschner).
    int    hair;
};
enum { RT_X_ROUND = 1, RT_X_ROUNDANY = 2, RT_X_AO = 4, RT_X_REFLDIST = 8, RT_X_REFLDISTCOL = 16, RT_X_INK = 32,
       RT_X_INKLINES = 64, RT_X_SHADECOL = 128, RT_X_INKSPEC = 256, RT_X_CAR = 512, RT_X_FLAKEENV = 1024,
       RT_X_TINT = 2048 };      // the colour map is multiplied by litCol

// RtMaterial::flags
enum { RT_MF_ONESIDED = 1,      // not 2-Sided: seen from the front only
       RT_MF_WIRE = 2, RT_MF_WIREUNITS = 4,
       RT_MF_VARY = 8,          // its opacity needs rtOpacityAll (wire, falloff, mixes)
       RT_MF_FALLOUT = 16,      // Falloff: Out
       RT_MF_MATTE = 32, RT_MF_MATTESHADOW = 64, RT_MF_MATTEALPHA = 128, RT_MF_OPAQUEALPHA = 256,
       RT_MF_MIXCURVE = 512, RT_MF_MIXLOCAL = 1024,
       RT_MF_REFLMETAL = 2048,  // reflCol is multiplied by the base colour
       RT_MF_TRANSCOL = 4096,
       RT_MF_STDMAPS = 8192,    // Standard: metalMap = Specular Color, roughMap = Glossiness map
       RT_MF_SIMAP = 16384,     // Standard: emissionMap sets the Self-Illumination amount
       RT_MF_BUMP2D = 32768,    // the bump map is a 2D procedural map
       RT_MF_SKIPINSIDE = 65536 };   // Arch & Design: no reflections on the inside of glass (but total ones)
enum { RT_MIX_NONE = 0, RT_MIX_BLEND = 1, RT_MIX_DOUBLE = 2, RT_MIX_TOPBOTTOM = 3, RT_MIX_ADD = 4 };

enum { RT_MODEL_STANDARD = 0, RT_MODEL_PBR = 1 };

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
    int    decay;        // 0 none, 1 inverse, 2 inverse square (from decayRadius on),
                         // 3 physical inverse square (photometric: colour at decayRadius = 1 m)
    float  decayRadius;
    int    useFarAtten;
    float  farStart, farEnd;
    // Area lights / area shadows: soft shadows from a shape around pos.
    int    shape;        // RT_SHAPE_*
    RtVec3 ax, ay;       // half-extent vectors (rect: both; line: ax)
    float  radius;       // disc / sphere
    // IES profile (iesNV > 0): candela table in RtScene::iesData, iesNH
    // horizontal x iesNV vertical angles (0..180 deg; 0..360 deg, or one
    // column if symmetric). Vertical 0 = along dir; horizontal 0 = ax.
    int    iesOffset, iesNV, iesNH;
    // Photometric lights. emitCos: Uniform Diffuse distribution, brightness
    // falls off with the cosine of the angle from dir (one-sided for
    // rectangles and discs). nearField: each point of the shape is its own
    // light, nearer points brighter (inverse square relative to the
    // centre, so far away it is unchanged).
    int    emitCos, nearField;
    // Atmosphere Shadows: light through Volume Fog is dimmed, by this much
    // (atmospheric opacity 0..1; 0 = off).
    float  atmos;
    int    volShadow;    // Shadow Map shadows: also shadow Volume Light

    // --- 3.0 ---
    int    flags;        // RT_LF_*
    int    excl;         // Exclude / Include list: bit in RtScene::lightMask, -1 = lights everything
    float  shDens;       // Shadow Density (1 = normal)
    RtVec3 shColor;      // Shadow Colour
    int    projTex;      // Projector Map: texture, -1 = none; projX, projY: across the beam, 1 at its edge
    RtVec3 projX, projY;
    float  minDist;      // > 0: no brighter than at this distance (light made from fire)
    int    firePt, fireNum; // fire of a volume: its light comes from these RtScene::firePts, glowing
                         // spots picked in proportion to their brightness (radius: nearest distance)
    int    group;        // light mixer: its image (0 .. RT_MAX_GROUPS - 1), -1 = none
    int    moving;       // motion blur: pos, dir, ax, ay are at shutter open, the ones below at close
    RtVec3 posB, dirB, axB, ayB;
};
enum { RT_LF_NODIFFUSE = 1, RT_LF_NOSPECULAR = 2, RT_LF_ONESIDED = 4 };   // ONESIDED: 2-Sided Shadows off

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

// The BVH as rendered (40 bytes a node; the builder's RtBVHNode is 64):
// both child boxes as 8-bit steps up from the node's origin, the step a
// power of two per axis (exponent byte e: 2^(e - 127)), rounded outward so
// a box only grows. left / right / counts as in RtBVHNode (counts < 65536).
struct RtCNode
{
    float ox, oy, oz;
    unsigned char ex, ey, ez, pad;
    unsigned char q[12];     // left min xyz, left max xyz, right min xyz, right max xyz
    int left, right;
    unsigned short lcount, rcount;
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
    // Depth of field (thin lens): lens radius and focus distance in scene
    // units; lensRadius 0 = pinhole (everything sharp).
    float  lensRadius, focusDist;
    // Aperture blades: 0 = round lens; 3 or more = a regular polygon of
    // that many sides inside the lens radius (shaped bokeh).
    int    blades;
    // Motion blur: camera -> world at shutter close (row*, trans are at
    // shutter open); moving = 0: the camera stands still.
    int    moving;
    RtVec3 row0b, row1b, row2b, transb;
    // Clipping Planes: distances along the view (clipFar 0 = off).
    float  clipNear, clipFar;
    // 360 degree picture: 1 = one, 2 = one per eye (left eye in the top half),
    // eyeDist apart. fullW x fullH: the full frame in pixels.
    int    pano;
    float  eyeDist, fullW, fullH;
};

// RT_ENV_SKYLIGHT: the lat-long image only lights the scene (a sky model);
// the camera still sees the background colour.
enum { RT_ENV_NONE = 0, RT_ENV_LATLONG = 1, RT_ENV_SCREEN = 2, RT_ENV_SKYLIGHT = 3 };

// Max's Fog atmosphere, Standard and Layered (formulas measured against
// Scanline: tests/probes/fog_fit.ms, fog_fit2.ms).
enum { RT_FOG_STANDARD = 1, RT_FOG_LAYERED = 2, RT_FOG_VOLUME = 3, RT_FOG_VLIGHT = 4, RT_FOG_FIRE = 5 };
#define RT_MAX_VLIGHTS 8
#define RT_MAX_FOGS 32
#define RT_MAX_FOG_GIZMOS 2
// Volume Fog apparatus (SphereGizmo, BoxGizmo, CylGizmo): world -> gizmo
// space, then shape 0 sphere (radius a), 1 box (half width a, half length
// b, height c from the base), 2 cylinder (radius a, height c from the base).
struct RtFogGizmo
{
    RtVec3 r0, r1, r2, t;     // world -> gizmo (Max row-vector matrix)
    int    shape;
    float  a, b, c;
};
struct RtFog
{
    RtVec3 color;
    int    type;              // RT_FOG_*
    int    fogBG;             // also fogs the background
    int    expo;              // standard: Exponential
    int    falloff;           // layered: 0 top, 1 bottom, 2 none
    float  nearAmt, farAmt;   // standard: fog at the camera's near / far range (0..1)
    float  nearR, farR;       // the camera's Environment Ranges
    float  top, bottom;       // layered: world heights
    float  density;           // layered: Density / 100; volume: Density / 1000 per unit
    // Volume Fog: steps of 'step' units (at most maxSteps), noise as Max's
    // Noise map (type, size, levels, phase, thresholds, invert) plus
    // uniformity; inside the gizmos only, if it has any.
    float  step;
    int    maxSteps;
    int    noiseType, invert;
    float  size, levels, phase, uniformity, low, high, soften;
    RtVec3 wind;              // noise offset (wind direction x strength x phase)
    // Fog's Environment Color / Opacity Maps, baked: texture index or -1;
    // screen-mapped (by pixel, mapW x mapH = the full frame) or lat-long.
    int    colorTex, opacTex, mapScreen;
    float  mapW, mapH;
    // Layered fog Horizon Noise: thins the fog towards the horizon within
    // hnAngle (radians), with noise of size hnSize along the horizon.
    int    hnoise;
    float  hnSize, hnAngle, hnPhase;
    int    numGizmos;
    RtFogGizmo gizmos[RT_MAX_FOG_GIZMOS];
    // Volume Light: glows inside these lights' beams (indices into the
    // scene's lights). density is Max's Density; maxLight / minLight and
    // noiseAmount are 0..1; attenStart / attenEnd scale the light's far
    // attenuation range for the glow.
    int    vlNum, noiseOn;
    int    vlLight[RT_MAX_VLIGHTS];
    float  maxLight, minLight, noiseAmount, attenStart, attenEnd;
    // Fire Effect: color is the Inner Color; uniformity holds Regularity,
    // size Flame Size, levels Flame Detail, density Max's Density.
    RtVec3 outerCol, smokeCol;
    int    flameType, explosion, smokeOn;
    float  stretch, drift;
};

// Caustics: a photon that reached a diffuse surface through glass or
// mirrors - where it landed and the light it carries (power x area).
struct RtPhoton
{
    RtVec3 P;
    RtVec3 power;
};

// A voxel volume (smoke, fire): a box of nx x ny x nz voxels, two bytes each
// (density, heat) in RtScene::volData from dataOffset on. blockOffset: for
// every 8 x 8 x 8 block its largest density and heat (neighbouring voxels
// included), so rays skip empty blocks and take long steps through thin ones.
struct RtVolume
{
    float  w2g[12];       // world -> voxel coordinates (0..nx, 0..ny, 0..nz)
    int    nx, ny, nz;
    int    bx, by, bz;    // blocks along each axis
    int    dataOffset, blockOffset;
    float  sigma;         // extinction per world unit at density 255
    float  g;             // phase: 0 = even, > 0 = forward
    RtVec3 albedo;        // smoke colour
    float  fire;          // brightness of fire at heat 255 (0 = none)
    float  fireLow, fireHigh;   // Kelvin at heat 0 and 255
    float  fireRate;      // samples per world unit taken in fire
};

// Light tree: a node over lights (or, left < 0, one light: ~left). Its
// brightness: 'even' without distance falloff, 'decay' x 1 / distance^2.
struct RtLightNode
{
    RtVec3 bmin; float even;
    RtVec3 bmax; float decay;
    int    left, right;
};

struct RtScene
{
    const RtTri*        tris;
    const RtTriShade*   shade;
    const RtTriUV*      uvs;
    const RtTriColor*   colors;     // may be null
    const RtCNode*      nodes;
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
    // Instancing: the BVH over tris[0, numWorldTris) starts at worldRoot
    // (-1 = none); instances are found through their own top-level BVH.
    int                 worldRoot;
    int                 numWorldTris;
    const RtInstance*   instances;
    int                 numInstances;
    const RtCNode*      tlas;        // leaves hold instance index ranges
    int                 numTlas;
    // Motion blur: moving instances (RtInstance::motion); motionBlur != 0:
    // each camera ray gets a random time in the shutter (0 = open, 1 = close).
    const RtInstMotion* motions;
    int                 numMotions;
    int                 motionBlur;
    // Shape-changing meshes: their triangles at shutter close (see
    // RtInstance::deformed); tris[] holds them at shutter open.
    const RtTri*        deformTris;
    int                 numDeformTris;
    // Ambient occlusion element: ray length (0 = not wanted).
    float               aoDist;
    unsigned int        frameSeed;   // animation: changes the noise pattern per frame (0 = still)
    // Glowing triangles, sampled as lights (GI on).
    const int*          emitTris;
    const float*        emitCdf;     // numEmit + 1 entries
    int                 numEmit;
    float               emitTotal;   // sum of area x emission level
    // IES candela tables.
    const float*        iesData;
    int                 numIesData;
    // Exposure multiplier.
    RtVec3              exposure;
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
    int                 lightPicks;       // many lights: lights shadow-tested per shading point (0 = all)
    int                 pathsPerSample;   // paths per antialiasing sample
    float               sampleClamp;      // max brightness of one sample (0 = off)
    float               eps;         // ray offset, scaled to scene size
    float               aaScale;     // 1 / antialiasing grid size
    int                 maxDepth;    // max reflection/refraction bounces
    // Caustics (numPhotons 0 = off): photons sorted into a hash grid of
    // cells photonRadius wide; photonCells holds photonTable + 1 start
    // indices (photonTable a power of two).
    const RtPhoton*     photons;
    const int*          photonCells;
    int                 numPhotons, photonTable;
    float               photonRadius;
    RtCamera            cam;
    int                 numFogs;     // Max Fog effects, in the Environment's order
    const RtFog*        fogs;
    // The sun disc of an mr Physical Sky, seen by camera rays and mirrors: radiance
    // sunDisc within the cone cos > sunDiscCos around sunDiscDir (zero
    // radiance = none). Reflections and GI get the sun from its light.
    RtVec3              sunDisc;
    RtVec3              sunDiscDir;
    float               sunDiscCos;
    // Light paths: past giBounces, diffuse bounces continue at random
    // (Russian roulette) up to giMaxBounces (0 = stop at giBounces).
    int                 giMaxBounces;
    // Aerial perspective: camera rays fade towards the sky colour near the
    // horizon, 63% at aerialDist (0 = off).
    float               aerialDist;
    // A scattering medium filling the scene (haze, sun shafts; GI on):
    // density per unit (0 = off), albedo, phase asymmetry g (-1..1), and
    // how far it reaches along rays that go to the sky.
    float               mediumDensity;
    RtVec3              mediumAlbedo;
    float               mediumG;
    float               mediumMaxDist;
    // > 0: brightest a single bounce-light contribution may be (then
    // sampleClamp is 0, and direct highlights keep their full brightness).
    float               indirectClamp;
    // 1: low-discrepancy samples (rtLds2) in place of random ones.
    int                 sampler;
    // Procedural clouds on rays that reach the sky (cloudCover 0 = off).
    // Heights and sizes in metres; cloudMetres: metres per scene unit.
    float               cloudCover, cloudBase, cloudTop, cloudSize, cloudDensity, cloudMetres;
    RtVec3              cloudOffset;    // moves the pattern (seed, wind)
    RtVec3              cloudSunDir, cloudSunCol;
    // Voxel volumes.
    const RtVolume*     volumes;
    const unsigned char* volData;
    int                 numVolumes;
    int                 numVolData;     // bytes
    // Many lights: a tree over the lights that have a position (root 0);
    // lightDistant lists the others (sun, sky dome lights). None: every light.
    const RtLightNode*  lightTree;
    const int*          lightDistant;
    int                 numLightTree, numLightDistant;
    // Exclude / Include lists: two words per object (tag) - bit i of the
    // first: list i keeps its light off the object, of the second: the object
    // casts no shadow from it.
    const unsigned int* lightMask;
    int                 numLightMask;     // words
    // Render element sums per pixel: RT_AOV_COUNT, then (when wanted) RT_AOV_EXTRA
    // and one image per light group.
    int                 numAov;
    int                 extra;            // RT_EXTRA_*
    float               velScale;         // velocity: frames per shutter time
    // Outlines: width in pixels (0 = off), colour, and the crease from which
    // edges inside an object get a line too (cosine; -1 = never).
    float               inkWidth;
    RtVec3              inkColor;
    float               inkCos;
    int                 fireLit;          // 1: the fire of volumes is also in the light list
    const RtMatExtra*   matExtra;         // (RtMaterial::extra - 1)
    int                 numMatExtra;
    const RtVec3*       firePts;          // glowing spots of fire (RtLight::firePt)
    int                 numFirePts;
};
enum { RT_EXTRA_SHADOW = 1, RT_EXTRA_VELOCITY = 2, RT_EXTRA_INK = 4 };   // INK: some material draws ink lines
#define RT_TAG(t) ((t) & 0x0fffffff)     // RtTriShade::tag: bits 28 .. 30 mark hidden edges (Wire)
#define RT_MAX_GROUPS 8

//---------------------------------------------------------------------
// Camera rays
//---------------------------------------------------------------------
// (lu, lv) in [0,1)^2 pick the point on the lens; (0.5, 0.5) is its centre.
RT_FUNC void rtCameraRay(const RtCamera& c, float sx, float sy, RtVec3& org, RtVec3& dir,
                         float lu = 0.5f, float lv = 0.5f, float time = 0.5f)
{
    RtVec3 o, d;
#if RT_LEVEL < 1
    if (c.pano)
    {
        // The whole surroundings, longitude across and latitude down; the view's
        // direction is in the middle, up is the camera's up. Two eyes: each
        // ray starts on a circle around the camera, so depth is right all around.
        float px = (c.winX0 + sx * c.winInv) / c.fullW, py = (c.winY0 + sy * c.winInv) / c.fullH, eye = 0.0f;
        if (c.pano == 2)
        {
            eye = py < 0.5f ? -0.5f * c.eyeDist : 0.5f * c.eyeDist;
            py = py < 0.5f ? 2.0f * py : 2.0f * py - 1.0f;
        }
        float lon = (px - 0.5f) * 6.28318530718f, lat = (0.5f - py) * 3.14159265358979f;
        d = rtV(cosf(lat) * sinf(lon), sinf(lat), -cosf(lat) * cosf(lon));
        o = rtV(cosf(lon), 0.0f, sinf(lon)) * (eye * cosf(lat));    // (no depth straight up and down)
    }
    else
#endif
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
        if (c.lensRadius > 0.0f)
        {
            // Thin lens: aim from a point on the lens at the point this
            // pixel sees on the focus plane (z = -focusDist).
            RtVec3 lens;
            if (c.blades >= 3)
            {
                // Polygon: pick one of its triangles (centre, corner k,
                // corner k+1), then a uniform point in it. The first
                // corner points up, as on most lenses.
                float fk = lu * c.blades;
                int k = (int)fk;
                if (k >= c.blades) k = c.blades - 1;
                float u = rtClamp01(fk - k);
                float step = 6.28318530718f / c.blades;
                float a0 = 1.570796327f + k * step, a1 = a0 + step;
                float su = sqrtf(u);
                float px = su * ((1.0f - lv) * cosf(a0) + lv * cosf(a1));
                float py = su * ((1.0f - lv) * sinf(a0) + lv * sinf(a1));
                lens = rtV(c.lensRadius * px, c.lensRadius * py, 0.0f);
            }
            else
            {
                float a = 2.0f * lu - 1.0f, b = 2.0f * lv - 1.0f, r, phi;
                if (a == 0.0f && b == 0.0f) { r = 0.0f; phi = 0.0f; }
                else if (fabsf(a) > fabsf(b)) { r = a; phi = 0.785398163f * (b / a); }
                else { r = b; phi = 1.570796327f - 0.785398163f * (a / b); }
                lens = rtV(c.lensRadius * r * cosf(phi), c.lensRadius * r * sinf(phi), 0.0f);
            }
            RtVec3 focus = d * c.focusDist;
            o = lens;
            d = focus - lens;
        }
    }
    RtVec3 r0 = c.row0, r1 = c.row1, r2 = c.row2, tr = c.trans;
    if (c.moving)
    {
        // Moving camera: blend open and close (small turns per frame).
        r0 = rtNormalize(r0 + (c.row0b - r0) * time);
        r1 = rtNormalize(r1 + (c.row1b - r1) * time);
        r2 = rtNormalize(r2 + (c.row2b - r2) * time);
        tr = tr + (c.transb - tr) * time;
    }
    org = tr + r0 * o.x + r1 * o.y + r2 * o.z;
    dir = rtNormalize(r0 * d.x + r1 * d.y + r2 * d.z);
    if (c.clipNear > 0.0f) org = org + dir * (c.clipNear / rtMaxf(-rtDot(dir, r2), 1e-3f));
}

//---------------------------------------------------------------------
// Intersection
//---------------------------------------------------------------------
struct RtHit
{
    float t, u, v;
    int   tri;
    int   inst;      // instance, or -1 for world-space triangles
    float time;      // shutter time of the ray (motion blur)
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

// 2^(e - 127) for a biased exponent e in 1..254.
RT_FUNC float rtPow2(int e)
{
#ifdef __CUDA_ARCH__
    return __int_as_float(e << 23);
#else
    union { int i; float f; } u; u.i = e << 23; return u.f;
#endif
}

// A compact node's two child boxes. (q * step is exact, so the sum rounds
// the same with or without a fused multiply-add.)
RT_FUNC void rtNodeBoxes(const RtCNode& n, RtVec3& lmin, RtVec3& lmax, RtVec3& rmin, RtVec3& rmax)
{
    float sx = rtPow2(n.ex), sy = rtPow2(n.ey), sz = rtPow2(n.ez);
    lmin = rtV(n.ox + n.q[0] * sx, n.oy + n.q[1] * sy, n.oz + n.q[2] * sz);
    lmax = rtV(n.ox + n.q[3] * sx, n.oy + n.q[4] * sy, n.oz + n.q[5] * sz);
    rmin = rtV(n.ox + n.q[6] * sx, n.oy + n.q[7] * sy, n.oz + n.q[8] * sz);
    rmax = rtV(n.ox + n.q[9] * sx, n.oy + n.q[10] * sy, n.oz + n.q[11] * sz);
}

// Unit normal <-> 32 bits (octahedral, 16 bits a coordinate; within 0.05
// degrees). 0 stands for a zero normal (never produced by a real one).
RT_FUNC unsigned int rtOctEncode(RtVec3 n)
{
    float l1 = fabsf(n.x) + fabsf(n.y) + fabsf(n.z);
    if (!(l1 > 0.0f)) return 0;
    float x = n.x / l1, y = n.y / l1;
    if (n.z < 0.0f)
    {
        float fx = (1.0f - fabsf(y)) * (x >= 0.0f ? 1.0f : -1.0f);
        float fy = (1.0f - fabsf(x)) * (y >= 0.0f ? 1.0f : -1.0f);
        x = fx; y = fy;
    }
    int qx = (int)floorf((x * 0.5f + 0.5f) * 65535.0f + 0.5f);
    int qy = (int)floorf((y * 0.5f + 0.5f) * 65535.0f + 0.5f);
    qx = qx < 0 ? 0 : (qx > 65535 ? 65535 : qx);
    qy = qy < 0 ? 0 : (qy > 65535 ? 65535 : qy);
    unsigned int p = (unsigned int)qx | ((unsigned int)qy << 16);
    return p ? p : 1;
}

RT_FUNC RtVec3 rtOctDecode(unsigned int p)
{
    if (p == 0) return rtV(0.0f, 0.0f, 0.0f);
    float x = (float)(p & 0xffffu) * (2.0f / 65535.0f) - 1.0f;
    float y = (float)(p >> 16) * (2.0f / 65535.0f) - 1.0f;
    float z = 1.0f - fabsf(x) - fabsf(y);
    if (z < 0.0f)
    {
        float fx = (1.0f - fabsf(y)) * (x >= 0.0f ? 1.0f : -1.0f);
        float fy = (1.0f - fabsf(x)) * (y >= 0.0f ? 1.0f : -1.0f);
        x = fx; y = fy;
    }
    float l = sqrtf(x * x + y * y + z * z);
    return rtV(x / l, y / l, z / l);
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
// 3x4 row-major transforms (rows give x', y', z'): point, direction, and
// normal (with the inverse matrix: transpose of its 3x3 part).
RT_FUNC RtVec3 rtXform(const float* m, RtVec3 p)
{
    return rtV(m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3],
               m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
               m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]);
}
RT_FUNC RtVec3 rtXformDir(const float* m, RtVec3 v)
{
    return rtV(m[0] * v.x + m[1] * v.y + m[2] * v.z,
               m[4] * v.x + m[5] * v.y + m[6] * v.z,
               m[8] * v.x + m[9] * v.y + m[10] * v.z);
}
RT_FUNC RtVec3 rtXformNormal(const float* inv, RtVec3 n)
{
    return rtV(inv[0] * n.x + inv[4] * n.y + inv[8] * n.z,
               inv[1] * n.x + inv[5] * n.y + inv[9] * n.z,
               inv[2] * n.x + inv[6] * n.y + inv[10] * n.z);
}

// A shape-changing triangle at shutter time 'time' (open a, close b).
RT_FUNC RtTri rtLerpTri(const RtTri& a, const RtTri& b, float time)
{
    RtTri t = a;
    t.v0 = a.v0 + (b.v0 - a.v0) * time;
    t.e1 = a.e1 + (b.e1 - a.e1) * time;
    t.e2 = a.e2 + (b.e2 - a.e2) * time;
    return t;
}

// Rotation matrix (3x3 row-major, column vectors) of a unit quaternion.
RT_FUNC void rtQuatToMat(const float* q, float* R)
{
    float x = q[0], y = q[1], z = q[2], w = q[3];
    R[0] = 1.0f - 2.0f * (y * y + z * z); R[1] = 2.0f * (x * y - w * z);        R[2] = 2.0f * (x * z + w * y);
    R[3] = 2.0f * (x * y + w * z);        R[4] = 1.0f - 2.0f * (x * x + z * z); R[5] = 2.0f * (y * z - w * x);
    R[6] = 2.0f * (x * z - w * y);        R[7] = 2.0f * (y * z + w * x);        R[8] = 1.0f - 2.0f * (x * x + y * y);
}

// A moving instance's transforms (3x4, as rtXform) at shutter time 0..1.
// Out of line, so scenes without motion don't pay for it in registers.
RT_FUNC_CALL void rtMotionXform(const RtInstMotion& m, float time, float* o2w, float* w2o)
{
    time = time < 0.0f ? 0.0f : (time > 1.0f ? 1.0f : time);
    int seg = time < 0.5f ? 0 : 1;
    float f = time * 2.0f - (float)seg;
    // Normalised lerp between the keys of this half of the shutter.
    float q[4], len = 0.0f;
    for (int i = 0; i < 4; i++) { q[i] = m.q[seg][i] + (m.q[seg + 1][i] - m.q[seg][i]) * f; len += q[i] * q[i]; }
    len = len > 1e-20f ? 1.0f / sqrtf(len) : 1.0f;
    for (int i = 0; i < 4; i++) q[i] *= len;
    float R[9], A[9];
    rtQuatToMat(q, R);
    float P[9];
    for (int i = 0; i < 9; i++) P[i] = m.P[0][i] + (m.P[1][i] - m.P[0][i]) * time;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            A[r * 3 + c] = R[r * 3 + 0] * P[0 * 3 + c] + R[r * 3 + 1] * P[1 * 3 + c] + R[r * 3 + 2] * P[2 * 3 + c];
    RtVec3 T = m.T[seg] + (m.T[seg + 1] - m.T[seg]) * f;
    float t3[3] = { T.x, T.y, T.z };
    for (int r = 0; r < 3; r++)
    {
        o2w[r * 4 + 0] = A[r * 3 + 0]; o2w[r * 4 + 1] = A[r * 3 + 1]; o2w[r * 4 + 2] = A[r * 3 + 2];
        o2w[r * 4 + 3] = t3[r];
    }
    // Inverse: adjugate / determinant.
    float I[9];
    I[0] = A[4] * A[8] - A[5] * A[7]; I[1] = A[2] * A[7] - A[1] * A[8]; I[2] = A[1] * A[5] - A[2] * A[4];
    I[3] = A[5] * A[6] - A[3] * A[8]; I[4] = A[0] * A[8] - A[2] * A[6]; I[5] = A[2] * A[3] - A[0] * A[5];
    I[6] = A[3] * A[7] - A[4] * A[6]; I[7] = A[1] * A[6] - A[0] * A[7]; I[8] = A[0] * A[4] - A[1] * A[3];
    float det = A[0] * I[0] + A[1] * I[3] + A[2] * I[6];
    float id = fabsf(det) > 1e-30f ? 1.0f / det : 0.0f;
    for (int r = 0; r < 3; r++)
    {
        float a = I[r * 3 + 0] * id, b = I[r * 3 + 1] * id, c = I[r * 3 + 2] * id;
        w2o[r * 4 + 0] = a; w2o[r * 4 + 1] = b; w2o[r * 4 + 2] = c;
        w2o[r * 4 + 3] = -(a * t3[0] + b * t3[1] + c * t3[2]);
    }
}

// A ray (o, d) in a moving instance's object space at shutter time 'time'.
RT_FUNC_CALL void rtMotionRay(const RtInstMotion& m, float time, RtVec3 o, RtVec3 d, RtVec3& o2, RtVec3& d2)
{
    float a[12], w[12];
    rtMotionXform(m, time, a, w);
    o2 = rtXform(w, o);
    d2 = rtXformDir(w, d);
}

// Transforms of instance k at a shutter time (static instances: as stored).
RT_FUNC void rtInstanceXform(const RtScene& s, int k, float time, const float*& o2w, const float*& w2o,
                             float* o2wBuf, float* w2oBuf)
{
    const RtInstance& I = s.instances[k];
    if (RT_L2(I.motion >= 0 && s.motions))
    {
        rtMotionXform(s.motions[I.motion], time, o2wBuf, w2oBuf);
        o2w = o2wBuf; w2o = w2oBuf;
    }
    else { o2w = I.o2w; w2o = I.w2o; }
}

// Seen from behind, on a material that isn't 2-Sided: not there, as in Max.
// (tr, d in the same space; a mirrored object's outside stays its outside.)
RT_FUNC bool rtCulled(const RtScene& s, const RtTri& tr, RtVec3 d)
{
    return rtDot(rtCross(tr.e1, tr.e2), d) > 0.0f && (s.materials[tr.material].flags & RT_MF_ONESIDED) != 0;
}

// One BVH (the world's, or an instance's mesh in object space) from node
// 'root'. hit.t limits the search and is updated; returns true if a closer
// triangle was found. (d need not be unit length: t is the same in both spaces.)
RT_FUNC_CALL bool rtTraverse(const RtScene& s, int root, RtVec3 o, RtVec3 d, bool anyHit, int inst, RtHit& hit)
{
    RtVec3 invD = rtV(rtSafeInv(d.x), rtSafeInv(d.y), rtSafeInv(d.z));
    int   stack[RT_TRAVERSAL_STACK];
    float stackT[RT_TRAVERSAL_STACK];
    int sp = 0;
    int cur = root;
    bool found = false;
    // Shape-changing mesh: its triangles at shutter close.
    const RtTri* close = RT_L2(inst >= 0 && s.instances[inst].deformed && s.deformTris)
                         ? s.deformTris + s.instances[inst].deformOff : 0;

    for (;;)
    {
        const RtCNode& n = s.nodes[cur];
        RtVec3 lmin, lmax, rmin, rmax;
        rtNodeBoxes(n, lmin, lmax, rmin, rmax);
        float tl = 0.0f, tr = 0.0f;
        bool hl = n.left >= 0 && rtIntersectBox(lmin, lmax, o, invD, hit.t, tl);
        bool hr = n.right >= 0 && rtIntersectBox(rmin, rmax, o, invD, hit.t, tr);

        // Leaf children: test their triangles right away.
        if (hl && n.lcount > 0)
        {
            for (int i = n.left; i < n.left + n.lcount; i++)
            {
                float t, u, v;
                if (close ? rtIntersectTri(rtLerpTri(s.tris[i], close[i], hit.time), o, d, hit.t, t, u, v)
                          : rtIntersectTri(s.tris[i], o, d, hit.t, t, u, v))
                {
                    if (rtCulled(s, s.tris[i], d)) continue;
                    hit.t = t; hit.u = u; hit.v = v; hit.tri = i; hit.inst = inst; found = true;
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
                if (close ? rtIntersectTri(rtLerpTri(s.tris[i], close[i], hit.time), o, d, hit.t, t, u, v)
                          : rtIntersectTri(s.tris[i], o, d, hit.t, t, u, v))
                {
                    if (rtCulled(s, s.tris[i], d)) continue;
                    hit.t = t; hit.u = u; hit.v = v; hit.tri = i; hit.inst = inst; found = true;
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

// Closest (or any) hit: world triangles, then instances through the
// top-level BVH, each tested in its own object space.
// Real calls (not inlined) for the big traversal, shadow and lighting
// functions: inlined into the path tracer they made one huge function
// whose registers spilled to slow local memory on Fermi.
RT_FUNC_TRACE bool rtTrace(const RtScene& s, RtVec3 o, RtVec3 d, float tmax, bool anyHit, RtHit& hit,
                     float time = 0.5f)
{
    hit.t = tmax;
    hit.inst = -1;
    hit.time = time;
#ifdef RT_OPTIX
    return rtOptixHit(o.x, o.y, o.z, d.x, d.y, d.z, tmax, hit.t, hit.u, hit.v, hit.tri, hit.inst);
#else
    bool found = false;
    if (s.worldRoot >= 0 && rtTraverse(s, s.worldRoot, o, d, anyHit, -1, hit))
    {
        found = true;
        if (anyHit) return true;
    }
    if (s.numInstances <= 0 || s.numTlas <= 0) return found;

    RtVec3 invD = rtV(rtSafeInv(d.x), rtSafeInv(d.y), rtSafeInv(d.z));
    int stack[RT_TRAVERSAL_STACK];
    int sp = 0, cur = 0;
    for (;;)
    {
        const RtCNode& n = s.tlas[cur];
        RtVec3 lmin, lmax, rmin, rmax;
        rtNodeBoxes(n, lmin, lmax, rmin, rmax);
        float tl = 0.0f, tr = 0.0f;
        bool hl = n.left >= 0 && rtIntersectBox(lmin, lmax, o, invD, hit.t, tl);
        bool hr = n.right >= 0 && rtIntersectBox(rmin, rmax, o, invD, hit.t, tr);
        for (int side = 0; side < 2; side++)
        {
            bool h = side == 0 ? hl : hr;
            int cnt = side == 0 ? n.lcount : n.rcount;
            if (!h || cnt <= 0) continue;
            int first = side == 0 ? n.left : n.right;
            for (int k = first; k < first + cnt; k++)
            {
                const RtInstance& I = s.instances[k];
                RtVec3 o2, d2;
                if (!RT_L2(I.motion >= 0)) { o2 = rtXform(I.w2o, o); d2 = rtXformDir(I.w2o, d); }
                else rtMotionRay(s.motions[I.motion], time, o, d, o2, d2);
                if (rtTraverse(s, I.root, o2, d2, anyHit, k, hit))
                {
                    found = true;
                    if (anyHit) return true;
                }
            }
            if (side == 0) hl = false; else hr = false;
        }
        if (hl && hr)
        {
            bool leftFirst = tl <= tr;
            cur = leftFirst ? n.left : n.right;
            if (sp < RT_TRAVERSAL_STACK) stack[sp++] = leftFirst ? n.right : n.left;
            continue;
        }
        if (hl) { cur = n.left; continue; }
        if (hr) { cur = n.right; continue; }
        if (sp == 0) break;
        cur = stack[--sp];
    }
    return found;
#endif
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

RT_FUNC RtVec3 rtColor565(unsigned int c)
{
    return rtV(((c >> 11) & 31) * (1.0f / 31.0f), ((c >> 5) & 63) * (1.0f / 63.0f), (c & 31) * (1.0f / 31.0f));
}

// One texel of a BC1 / BC3 compressed level.
RT_FUNC void rtTexelBc(const RtScene& s, const RtTexture& tx, int level, int x, int y, RtVec3& c, float& a)
{
    int w = tx.width >> level; if (w < 1) w = 1;
    int bw = (w + 3) >> 2;
    bool bc3 = (tx.flags & RT_TEX_BC3) != 0;
    const unsigned int* b = s.texels + tx.offset[level] + (size_t)((y >> 2) * bw + (x >> 2)) * (bc3 ? 4 : 2);
    int px = (x & 3) + 4 * (y & 3);
    a = 1.0f;
    if (bc3)
    {
        unsigned int lo = b[0], hi = b[1];
        int a0 = lo & 255, a1 = (lo >> 8) & 255;
        int bit = 16 + 3 * px;
        unsigned int i;
        if (bit + 3 <= 32) i = (lo >> bit) & 7;
        else if (bit >= 32) i = (hi >> (bit - 32)) & 7;
        else i = ((lo >> bit) | (hi << (32 - bit))) & 7;
        float av;
        if (i == 0) av = (float)a0;
        else if (i == 1) av = (float)a1;
        else if (a0 > a1) av = ((8 - i) * a0 + (i - 1) * a1) * (1.0f / 7.0f);
        else if (i == 6) av = 0.0f;
        else if (i == 7) av = 255.0f;
        else av = ((6 - i) * a0 + (i - 1) * a1) * (1.0f / 5.0f);
        a = av * (1.0f / 255.0f);
        b += 2;
    }
    unsigned int c0 = b[0] & 0xffff, c1 = b[0] >> 16;
    unsigned int i = (b[1] >> (2 * px)) & 3;
    RtVec3 e0 = rtColor565(c0), e1 = rtColor565(c1);
    if (c0 > c1 || bc3)
        c = i == 0 ? e0 : (i == 1 ? e1 : (i == 2 ? (e0 * 2.0f + e1) * (1.0f / 3.0f) : (e0 + e1 * 2.0f) * (1.0f / 3.0f)));
    else
    {
        c = i == 0 ? e0 : (i == 1 ? e1 : (e0 + e1) * 0.5f);
        if (i == 3) { c = rtV(0.0f, 0.0f, 0.0f); a = 0.0f; }
    }
}

RT_FUNC void rtTexel(const RtScene& s, const RtTexture& tx, int level, int x, int y, RtVec3& c, float& a)
{
    if (tx.flags & (RT_TEX_BC1 | RT_TEX_BC3)) { rtTexelBc(s, tx, level, x, y, c, a); return; }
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
    int    object;         // RtScene::objects entry (object-space maps), -1 = none
    RtVec3 e1, e2;         // world-space triangle edges
    float  bu, bv;         // barycentrics
    float  u, v;           // mesh UVs (material's map channel)
    float  footprint;      // world-space size of one sample's footprint
    float  invCos;         // 1 / |cos(view angle)|, clamped
    RtVec3 P;              // world-space hit point
    RtVec3 N;              // shading normal (before bump), facing the viewer
    RtVec3 V;              // direction towards the viewer
    int    inst;           // instance hit, -1 = world triangle
    float  time;           // shutter time (motion blur)
};

//---------------------------------------------------------------------
// Procedural maps (evaluated per shading point, on the GPU too)
//
// A map tree is compiled on the CPU into a short program of RtProcOps.
// Each op writes a colour into a register; its inputs are registers
// written by earlier ops. The last op holds the result.
//---------------------------------------------------------------------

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
// Max's noise4(p, phase): phase moves through the noise, at the rate
// measured on Max's Noise map (the pattern decorrelates as in Scanline).
RT_FUNC float rtNoise4(RtVec3 p, float phase)
{
    phase *= 0.76f;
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
// low/high thresholds. amp scales the noise before the thresholds (Max's
// Noise map: 0.6, measured; Volume Fog is calibrated on amp 1).
RT_FUNC float rtNoiseValue(RtVec3 p, int type, float levels, float phase, float low, float high, float amp = 1.0f)
{
    float res = type == 2 ? amp * rtOctaves(p, levels, phase, true)
              : 0.5f + 0.5f * amp * (type == 1 ? rtOctaves(p, levels, phase, false) : rtNoise4(p, phase));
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
// Fitted to Scanline (feature size, and the spread of values at 1, 2 and
// 6 iterations and strengths 5 to 60): 0.57 x the frequency, then
// 5.56 x (strength / 20) x t^2.5.
RT_FUNC float rtDent(RtVec3 p, float strength, int iterations)
{
    float t = rtOctaves(p * 0.57f + rtV(41.0f, 13.0f, 7.0f), (float)(iterations < 1 ? 1 : iterations), 0.0f, true);
    return 0.278f * strength * t * t * sqrtf(t);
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
        // 1.2: Max's Smoke changes faster with phase (measured; its curve has
        // a different shape, this splits the difference).
        sum += fabsf(rtNoise4(p * f, 1.2f * phase)) / f;
        wsum += 1.0f / f;
        f *= 2.0f;
    }
    // Normalised turbulence (mean ~0.25), stretched, then the exponent. The
    // stretch (1.29) gives Scanline's brightness and contrast (measured with
    // the default exponent 1.5).
    float v = wsum > 0.0f ? sum / wsum * 1.29f : 0.0f;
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
        int ob = sf.object;
        p = (s.objects && ob >= 0 && ob < s.numObjects) ? rtXform(s.objects[ob].w2o, sf.P) : sf.P;
        // A moving instance: its object space at the time of the ray.
        if (RT_L2(ob >= 0 && sf.inst >= 0 && sf.inst < s.numInstances && s.instances[sf.inst].motion >= 0))
        {
            const float *xo, *xw;
            float bo[12], bw[12];
            rtInstanceXform(s, sf.inst, sf.time, xo, xw, bo, bw);
            p = rtXform(xw, sf.P);
        }
    }
    else p = sf.P;
    return rtXform(o.m, p);
}

// Mip level for a bitmap op, from the sample footprint (as rtSlotLod).
RT_FUNC float rtProcLod(const RtScene& s, const RtProcOp& o, const RtSurface& sf)
{
    const RtTexture& tx = s.textures[o.tex];
    const RtTriUV& t = s.uvs[sf.tri];
    float du1 = t.u1 - t.u0, dv1 = t.v1 - t.v0, du2 = t.u2 - t.u0, dv2 = t.v2 - t.v0;
    float uvArea = fabsf(du1 * dv2 - du2 * dv1);
    float det = fabsf(o.m[0] * o.m[5] - o.m[1] * o.m[4]);
    float worldArea = rtLength(rtCross(sf.e1, sf.e2));
    if (worldArea <= 0.0f || uvArea <= 0.0f) return 0.0f;
    float texelsPerUnit = sqrtf(uvArea * det * (float)tx.width * (float)tx.height / worldArea);
    float size = sf.footprint * sf.invCos * texelsPerUnit;
    return size > 1.0f ? logf(size) * 1.44269504f : 0.0f;
}

// Defined further down; used by the ambient-occlusion map.
RT_FUNC unsigned int rtHash(unsigned int x);
RT_FUNC float rtRand(unsigned int& state);
RT_FUNC RtVec3 rtCosineSample(RtVec3 N, float u1, float u2);
// lightRay: towards one of the scene's lights (with caustics, glass blocks it).
RT_FUNC_TRACE float rtShadow(const RtScene& s, RtVec3 P, RtVec3 dir, float maxDist, float time, int how = 0);
RT_FUNC_CALL float rtAtmosShadow(const RtScene& s, const RtLight& L, RtVec3 P, RtVec3 Ldir, float dist);

// Max's colour helpers (Color Correction: HSL; Composite: HSV).
RT_FUNC unsigned int rtFloatBits(float f) { union { float f; unsigned int u; } x; x.f = f; return x.u; }
RT_FUNC float rtWrap(float x, float range) { return x - range * floorf(x / range); }
RT_FUNC float rtMax3f(RtVec3 c) { return rtMaxf(c.x, rtMaxf(c.y, c.z)); }
RT_FUNC float rtMin3f(RtVec3 c) { return rtMinf(c.x, rtMinf(c.y, c.z)); }
RT_FUNC float rtCcHue(RtVec3 c)
{
    float mn = rtMin3f(c), mx = rtMax3f(c), d = mx - mn;
    if (d < 0.00001f) return 0.0f;
    float h;
    if (c.x == mx) h = (c.y - c.z) / d;
    else if (c.y == mx) h = 2.0f + (c.z - c.x) / d;
    else h = 4.0f + (c.x - c.y) / d;
    return rtWrap(h * 60.0f, 360.0f);
}
RT_FUNC RtVec3 rtRgbToHsl(RtVec3 c)
{
    float mn = rtMin3f(c), mx = rtMax3f(c);
    float l = rtClamp01((mx + mn) * 0.5f), s = 0.0f;
    if (mn != mx && l != 0.0f)
        s = rtClamp01(l <= 0.5f ? (mx - mn) / (2.0f * l) : (mx - mn) / (2.0f - 2.0f * l));
    return rtV(rtCcHue(c), s, l);
}
RT_FUNC float rtHueToRgb(float v1, float v2, float h)
{
    h = rtWrap(h, 1.0f);
    if (h < 1.0f / 6.0f) return v1 + (v2 - v1) * 6.0f * h;
    if (h < 0.5f) return v2;
    if (h < 2.0f / 3.0f) return v1 + (v2 - v1) * (2.0f / 3.0f - h) * 6.0f;
    return v1;
}
RT_FUNC RtVec3 rtHslToRgb(RtVec3 hsl)
{
    float L = hsl.z, S = hsl.y;
    float Q = L < 0.5f ? L * (1.0f + S) : L + S - L * S, P = 2.0f * L - Q, H = hsl.x / 360.0f;
    return rtV(rtClamp01(rtHueToRgb(P, Q, H + 1.0f / 3.0f)), rtClamp01(rtHueToRgb(P, Q, H)),
               rtClamp01(rtHueToRgb(P, Q, H - 1.0f / 3.0f)));
}
RT_FUNC RtVec3 rtRgbToHsv(RtVec3 c)
{
    float V = rtMax3f(c), X = rtMin3f(c), h = 0.0f, s = 0.0f;
    if (V != X)
    {
        float vmx = V - X;
        s = vmx / V;
        float r = (V - c.x) / vmx, g = (V - c.y) / vmx, b = (V - c.z) / vmx;
        if (c.x == V) h = (c.y == X) ? 5.0f + b : 1.0f - g;
        else if (c.y == V) h = (c.z == X) ? 1.0f + r : 3.0f - b;
        else h = (c.x == X) ? 3.0f + g : 5.0f - r;
        h /= 6.0f;
    }
    return rtV(h, s, V);
}
RT_FUNC RtVec3 rtHsvToRgb(RtVec3 hsv)
{
    float h = hsv.x, s = hsv.y, v = hsv.z;
    if (s <= 0.0f) return rtV(v, v, v);
    h = rtWrap(h, 1.0f) * 6.0f;
    int i = (int)floorf(h);
    float f = h - i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    switch (i)
    {
    case 0: return rtV(v, t, p);
    case 1: return rtV(q, v, p);
    case 2: return rtV(p, v, t);
    case 3: return rtV(p, q, v);
    case 4: return rtV(t, p, v);
    default: return rtV(v, p, q);
    }
}
// Color Correction's channel sources: r g b a, inverted r g b a, mono, 1, 0.
RT_FUNC float rtRewire(int code, RtVec4p c)
{
    switch (code)
    {
    case 0: return c.c.x; case 1: return c.c.y; case 2: return c.c.z; case 3: return c.a;
    case 4: return 1.0f - c.c.x; case 5: return 1.0f - c.c.y; case 6: return 1.0f - c.c.z; case 7: return 1.0f - c.a;
    case 8: return (c.c.x + c.c.y + c.c.z) * (1.0f / 3.0f);
    case 9: return 1.0f;
    default: return 0.0f;
    }
}
// Composite's blend modes, per channel (fg over bg).
RT_FUNC float rtBlend1(int mode, float fg, float bg)
{
    switch (mode)
    {
    case 1:  return (fg + bg) * 0.5f;
    case 2:  return bg + fg;
    case 3:  return bg - fg;
    case 4:  return rtMinf(fg, bg);
    case 5:  return bg * fg;
    case 6:  return fg == 0.0f ? 0.0f : rtMaxf(1.0f - (1.0f - bg) / fg, 0.0f);
    case 7:  return rtMaxf(fg + bg - 1.0f, 0.0f);
    case 8:  return rtMaxf(fg, bg);
    case 9:  return fg + bg - fg * bg;
    case 10: return fg == 1.0f ? 1.0f : rtMinf(bg / (1.0f - fg), 1.0f);
    case 11: return rtMinf(fg + bg, 1.0f);
    case 12: return rtMinf(2.0f * fg * bg, 1.0f);
    case 13: return rtMinf(fg * bg + bg, 1.0f);
    case 14: return rtClamp01(bg <= 0.5f ? 2.0f * fg * bg : 1.0f - 2.0f * (1.0f - fg) * (1.0f - bg));
    case 15: return rtClamp01(fg <= 0.5f ? bg * (bg + 2.0f * fg * (1.0f - bg)) : bg + (2.0f * fg - 1.0f) * (sqrtf(rtMaxf(bg, 0.0f)) - bg));
    case 16: return rtClamp01(fg <= 0.5f ? 2.0f * fg * bg : 1.0f - 2.0f * (1.0f - fg) * (1.0f - bg));
    case 17: return ((fg > 0.5f && fg > bg) || (fg < 0.5f && fg < bg)) ? fg : bg;
    case 18: return fg + bg <= 1.0f ? 0.0f : 1.0f;
    case 19: return fabsf(fg - bg);
    case 20: return fg + bg - 2.0f * fg * bg;
    default: return fg;
    }
}
RT_FUNC RtVec3 rtBlend(int mode, RtVec3 fg, RtVec3 bg)
{
    if (mode >= 21)
    {
        RtVec3 f = rtRgbToHsv(fg), b = rtRgbToHsv(bg);
        if (mode == 21) return rtHsvToRgb(rtV(f.x, b.y, b.z));
        if (mode == 22) return rtHsvToRgb(rtV(b.x, f.y, b.z));
        if (mode == 23) return rtHsvToRgb(rtV(f.x, f.y, b.z));
        return rtHsvToRgb(rtV(b.x, b.y, f.z));
    }
    return rtV(rtBlend1(mode, fg.x, bg.x), rtBlend1(mode, fg.y, bg.y), rtBlend1(mode, fg.z, bg.z));
}
// Max's NOISE(): 0..1 (our gradient noise; Max's own is not public).
RT_FUNC float rtNoise01(RtVec3 p) { return 0.5f * (1.0f + rtPerlin(p)); }
RT_FUNC float rtDataF(const RtProcOp& d, int j) { return j < 12 ? d.m[j] : d.p[j - 12]; }
// Number k of the data ops after op i (18 numbers per op).
RT_FUNC float rtOpStream(const RtScene& s, int i, int k) { return rtDataF(s.procOps[i + 1 + k / 18], k % 18); }

// Runs a map program. Returns false if there is nothing to sample.
RT_FUNC_CALL bool rtEvalProc(const RtScene& s, int first, int count, const RtSurface& sf, RtVec3& outC, float& outA)
{
    if (first < 0 || count <= 0 || !s.procOps) return false;
    RtVec4p r[RT_PROC_REGS];
    int last = 0;
    for (int i = first; i < first + count; i++)
    {
        const RtProcOp& o = s.procOps[i];
        if (o.op == RT_OP_DATA) continue;
        RtVec4p v = rtV4(o.col, o.alpha);
        switch (o.op)
        {
        case RT_OP_CONST:
            break;
        case RT_OP_BITMAP:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            RtVec3 c; float a;
            if (o.tex >= 0 && rtSampleTexture(s, o.tex, q.x, q.y, rtProcLod(s, o, sf), c, a))
            {
                // flags 2: alpha ignored (opaque). Otherwise colour and alpha
                // as Max's Bitmap map returns them (not premultiplied); the
                // slot lays the map over its base colour by the alpha
                if (o.flags & 2) a = 1.0f;
                v = rtV4(c, a);
            }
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
            float d = rtNoiseValue(q, o.flags, o.p[0], o.p[1], o.p[2], o.p[3], 0.6f);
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
        case RT_OP_OUTPUT:
        {
            // Max's Output rollout: invert, RGB level and offset, clamp,
            // alpha from RGB, output amount.
            // Order measured against Max: level and offset, amount, invert, clamp.
            v = r[o.a];
            v.c = (v.c * o.p[0] + rtV(o.p[1], o.p[1], o.p[1])) * o.p[2];
            if (o.flags & 1) v.c = rtV(1.0f - v.c.x, 1.0f - v.c.y, 1.0f - v.c.z);
            if (o.flags & 2) v.c = rtV(rtClamp01(v.c.x), rtClamp01(v.c.y), rtClamp01(v.c.z));
            if (o.flags & 4) v.a = (v.c.x + v.c.y + v.c.z) * (1.0f / 3.0f);
            v.a *= o.p[2];
            break;
        }
        case RT_OP_CURVE:
        {
            // Each channel through a table of RT_CURVE_N values over 0..1 (then
            // the slope beyond 1), sampled from Max: Output's colour map,
            // Color Correction's Advanced lightness.
            v = r[o.a];
            float c[3] = { v.c.x, v.c.y, v.c.z };
            for (int ch = 0; ch < 3; ch++)
            {
                float x = c[ch], q = rtClamp01(x) * (RT_CURVE_N - 1);
                int j = (int)q; if (j > RT_CURVE_N - 2) j = RT_CURVE_N - 2;
                float y0 = rtOpStream(s, i, ch * (RT_CURVE_N + 1) + j), y1 = rtOpStream(s, i, ch * (RT_CURVE_N + 1) + j + 1);
                c[ch] = y0 + (y1 - y0) * (q - j);
                if (x > 1.0f) c[ch] += (x - 1.0f) * rtOpStream(s, i, ch * (RT_CURVE_N + 1) + RT_CURVE_N);
            }
            v.c = rtV(c[0], c[1], c[2]);
            if (o.flags & 4) v.a = (c[0] + c[1] + c[2]) * (1.0f / 3.0f);
            v.a *= o.p[2];
            break;
        }
        case RT_OP_TINT:
        {
            RtVec3 c = r[o.a].c;
            v.c = rtV(o.p[0], o.p[1], o.p[2]) * c.x + rtV(o.p[3], o.p[4], o.p[5]) * c.y + o.col * c.z;
            v.a = r[o.a].a;
            break;
        }
        case RT_OP_CCORRECT:
        {
            RtVec4p c = r[o.a];
            v.c = rtV(rtRewire(o.flags & 15, c), rtRewire((o.flags >> 4) & 15, c), rtRewire((o.flags >> 8) & 15, c));
            v.a = rtRewire((o.flags >> 12) & 15, c);
            RtVec3 hsl = rtRgbToHsl(v.c);
            hsl.x = rtWrap(hsl.x + o.p[0], 360.0f);
            hsl.y = rtClamp01(hsl.y + o.p[1]);
            hsl.x = hsl.x + (o.p[2] - hsl.x) * o.p[3];
            v.c = rtHslToRgb(hsl);
            float k = 1.0f + o.p[5], off = 0.5f + o.p[4];
            v.c = rtV(rtClamp01((v.c.x - 0.5f) * k + off), rtClamp01((v.c.y - 0.5f) * k + off),
                      rtClamp01((v.c.z - 0.5f) * k + off));
            v.a = rtClamp01(v.a);
            break;
        }
        case RT_OP_COMPLAYER:
        {
            // One Composite layer over the layers below (a), as Max does it.
            RtVec4p fg = r[o.b], bg = r[o.a];
            if (fg.a != 1.0f && fg.a != 0.0f) fg.c = fg.c * (1.0f / fg.a);
            if (o.c >= 0) fg.a *= (r[o.c].c.x + r[o.c].c.y + r[o.c].c.z) * (1.0f / 3.0f);
            fg.a *= o.p[0];
            if (bg.a == 0.0f) { v = fg; break; }
            RtVec3 bl = rtBlend(o.flags, fg.c, bg.c);
            float al = fg.a + (1.0f - fg.a) * bg.a;
            if (al <= 0.0f) { v = rtV4(rtV(0.0f, 0.0f, 0.0f), 0.0f); break; }
            v.c = (bl * (fg.a * bg.a) + fg.c * (fg.a * (1.0f - bg.a)) + bg.c * ((1.0f - fg.a) * bg.a)) * (1.0f / al);
            v.a = al;
            break;
        }
        case RT_OP_PREMUL:
            v = r[o.a];
            if (v.a != 1.0f) v.c = v.c * v.a;
            break;
        case RT_OP_SPECKLE:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            float sum = 0.0f, sc = 1.0f;
            for (int k = 0; k < 6; k++) { sum += rtNoise01(q) / sc; sc *= 2.0f; q = q * 2.0f; }
            v = rtLerp4(r[o.a], r[o.b], rtMinf(sum, 1.0f));
            break;
        }
        case RT_OP_STUCCO:
        {
            RtVec3 q = rtProcCoord(s, o, sf);
            float f = rtNoise01(q), th = o.p[0], thick = rtMaxf(o.p[1], 1e-5f), k;
            const float CRV = 0.2f, K = 0.5f / (1.0f - CRV), K1 = K / CRV;
            if (f <= th) k = 0.0f;
            else
            {
                f = (f - th) / thick;
                if (f >= 1.0f) k = 1.0f;
                else if (f < CRV) k = K1 * f * f;
                else if (f < 1.0f - CRV) k = K * (2.0f * f - CRV);
                else { f = 1.0f - f; k = 1.0f - K1 * f * f; }
            }
            v = rtLerp4(r[o.a], r[o.b], k);
            break;
        }
        case RT_OP_WAVES:
        {
            // Max's Waves: circular waves from random centres (data ops follow).
            RtVec3 q = rtProcCoord(s, o, sf);
            int n = o.flags;
            float sum = 0.0f;
            for (int k = 0; k < n; k++)
            {
                const RtProcOp& d = s.procOps[i + 1 + k / 3];
                int b = (k % 3) * 5;
                float pd = rtDataF(d, b + 3), rate = rtDataF(d, b + 4);
                RtVec3 w = rtV((q.x - rtDataF(d, b)) / pd, (q.y - rtDataF(d, b + 1)) / pd, (q.z - rtDataF(d, b + 2)) / pd);
                float dist = sqrtf(rtDot(w, w));
                sum += 0.5f * (1.0f + sinf((dist - o.p[1] * rate) * 6.28318530718f)) * pd / o.p[2];
            }
            float dv = n > 0 ? sum * o.p[0] / (float)n : 0.0f;
            v = rtLerp4(r[o.a], r[o.b], rtMinf(dv, 1.0f));
            break;
        }
        case RT_OP_TILES:
        {
            // Max's Tiles, laid out from Max's own map: o.flags rows of
            // [v0, v1, first tile, tile count], then tiles of [u0, u1, r, g, b]
            // (data ops follow). Outside every tile: the mortar (a).
            RtVec3 q = rtTile2D(o, rtProcCoord(s, o, sf));
            float u = q.x - floorf(q.x), w = q.y - floorf(q.y);
            v = r[o.a];
            int nb = o.flags, lo = 0, hi = nb - 1, band = -1;
            while (lo <= hi)
            {
                int mid = (lo + hi) >> 1;
                if (w < rtOpStream(s, i, mid * 4)) hi = mid - 1; else { band = mid; lo = mid + 1; }
            }
            if (band >= 0 && w <= rtOpStream(s, i, band * 4 + 1))
            {
                int first = (int)rtOpStream(s, i, band * 4 + 2), cnt = (int)rtOpStream(s, i, band * 4 + 3);
                int base = nb * 4, tile = -1;
                lo = 0; hi = cnt - 1;
                while (lo <= hi)
                {
                    int mid = (lo + hi) >> 1;
                    if (u < rtOpStream(s, i, base + (first + mid) * 5)) hi = mid - 1; else { tile = mid; lo = mid + 1; }
                }
                if (tile >= 0)
                {
                    int k = base + (first + tile) * 5;
                    if (u <= rtOpStream(s, i, k + 1))
                        v = rtV4(rtV(rtOpStream(s, i, k + 2), rtOpStream(s, i, k + 3), rtOpStream(s, i, k + 4)), 1.0f);
                }
            }
            break;
        }
#ifndef RT_OPTIX                 // (recursion: such scenes don't use OptiX)
        case RT_OP_AO:
        {
            // Ambient occlusion map: a few rays around the normal, open = b
            // (bright), blocked = a (dark). Random per shading point.
            if (!s.nodes) { v = r[o.b]; break; }
            unsigned int seed = rtHash(rtFloatBits(sf.P.x) ^ rtHash(rtFloatBits(sf.P.y) ^
                                rtHash(rtFloatBits(sf.P.z) + (unsigned int)(sf.time * 65536.0f))));
            int n = o.flags < 1 ? 1 : o.flags;
            float open = 0.0f;
            for (int k = 0; k < n; k++)
            {
                RtVec3 d = rtCosineSample(sf.N, rtRand(seed), rtRand(seed));
                d = rtNormalize(sf.N * (1.0f - o.p[1]) + d * o.p[1]);
                open += rtShadow(s, sf.P + sf.N * s.eps, d, o.p[0] > 0.0f ? o.p[0] : RT_INF, sf.time);
            }
            v = rtLerp4(r[o.a], r[o.b], open / (float)n);
            break;
        }
#endif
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
    float du1 = t.u1 - t.u0, dv1 = t.v1 - t.v0, du2 = t.u2 - t.u0, dv2 = t.v2 - t.v0;
    float uvArea = fabsf(du1 * dv2 - du2 * dv1);
    float det = fabsf(m.uvm[0] * m.uvm[3] - m.uvm[1] * m.uvm[2]);
    float worldArea = rtLength(rtCross(sf.e1, sf.e2));
    if (worldArea <= 0.0f || uvArea <= 0.0f) return 0.0f;
    float texelsPerUnit = sqrtf(uvArea * det * (float)tx.width * (float)tx.height / worldArea);
    float size = sf.footprint * sf.invCos * texelsPerUnit;
    return size > 1.0f ? logf(size) * 1.44269504f : 0.0f;
}

RT_FUNC bool rtSlotSample(const RtScene& s, const RtMapSlot& m, const RtSurface& sf, RtVec3& c, float& a)
{
    if (m.amount <= 0.0f) return false;
#if RT_LEVEL < 2
    if (m.proc >= 0) return rtEvalProc(s, m.proc, m.procLen, sf, c, a);
#endif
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
        // A map with alpha below 1 lies over the diffuse colour (Max).
        if (a < 1.0f) c = c + d * (1.0f - rtClamp01(a));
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
#if RT_LEVEL < 1
    if (m.extra && (s.matExtra[m.extra - 1].flags & RT_X_TINT)) d = d * s.matExtra[m.extra - 1].litCol;
#endif
    return d;
}

// A map's mono value as the material reads it: Standard uses Max's EvalMono
// (RGB intensity, or alpha for a Bitmap with Mono Channel Output Alpha),
// GPU PBR its own luminance.
RT_FUNC float rtSlotMono(const RtScene& s, const RtMaterial& m, const RtMapSlot& slot, RtVec3 c, float a)
{
    if (m.model != RT_MODEL_STANDARD) return rtLuminance(c);
    if (slot.proc < 0 && slot.tex >= 0 && (s.textures[slot.tex].flags & RT_TEX_MONO_ALPHA)) return a;
    return (c.x + c.y + c.z) * (1.0f / 3.0f);
}

RT_FUNC float rtOpacity(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float op = m.opacity;
    RtVec3 c; float a;
    if (rtSlotSample(s, m.opacityMap, sf, c, a))
    {
        float k = rtClamp01(m.opacityMap.amount);
        op = op * (1.0f - k) + rtSlotMono(s, m, m.opacityMap, c, a) * k;
    }
    return rtClamp01(op);
}

#if RT_LEVEL < 1
// Wire: 1 on the lines along the triangle's visible edges, 0 between them.
RT_FUNC float rtWire(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float w = 0.5f * m.wireSize;
    if (!(m.flags & RT_MF_WIREUNITS))
        w = (w + 0.2f) * s.cam.pixelSpread * (s.cam.ortho ? 1.0f : rtLength(sf.P - s.cam.trans));
    float area = rtLength(rtCross(sf.e1, sf.e2));
    int hide = s.shade[sf.tri].tag >> 28;
    if (!(hide & 1) && sf.bv * area < w * rtLength(sf.e1)) return 1.0f;
    if (!(hide & 2) && (1.0f - sf.bu - sf.bv) * area < w * rtLength(sf.e2 - sf.e1)) return 1.0f;
    if (!(hide & 4) && sf.bu * area < w * rtLength(sf.e2)) return 1.0f;
    return 0.0f;
}

// How much of mixB shows here (0..1; formulas of Max's own materials).
RT_FUNC_CALL float rtMixAmount(const RtScene& s, const RtMaterial& m, const RtSurface& sf, bool front)
{
    if (m.mixKind == RT_MIX_DOUBLE) return front ? 0.0f : 1.0f;
    if (m.mixKind == RT_MIX_TOPBOTTOM)
    {
        RtVec3 n = sf.N;
        if ((m.flags & RT_MF_MIXLOCAL) && sf.object >= 0) n = rtNormalize(rtXformDir(s.objects[sf.object].w2o, n));
        if (n.z > m.mixLo + m.mixHi) return 0.0f;
        if (n.z < m.mixLo - m.mixHi || m.mixHi <= 0.0f) return 1.0f;
        return 1.0f - (n.z - m.mixLo + m.mixHi) / (2.0f * m.mixHi);
    }
    float k = m.mixAmt;
    RtVec3 c; float a;
    if (rtSlotSample(s, m.mixMap, sf, c, a))
    {
        k = rtSlotMono(s, m, m.mixMap, c, a);
        if (m.flags & RT_MF_MIXCURVE) k = k < m.mixLo ? 0.0f : rtSmoothstep(m.mixLo, m.mixHi, k);
    }
    return rtClamp01(k);
}

// Opacity with everything Max adds to it: Falloff, Wire, mixed materials.
RT_FUNC float rtOpacityOne(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float op = rtOpacity(s, m, sf);
    if (m.opacFall > 0.0f)
    {
        float d = fabsf(rtDot(sf.N, sf.V));
        op *= 1.0f - rtClamp01(m.opacFall) * ((m.flags & RT_MF_FALLOUT) ? 1.0f - d : d);
    }
    if (m.flags & RT_MF_WIRE) op *= rtWire(s, m, sf);
    return op;
}
RT_FUNC_CALL float rtOpacityAll(const RtScene& s, const RtMaterial& m, const RtSurface& sf, bool front)
{
    if (!m.mixKind) return rtOpacityOne(s, m, sf);
    float k = rtMixAmount(s, m, sf, front);
    float a = rtOpacityOne(s, s.materials[m.mixA], sf), b = rtOpacityOne(s, s.materials[m.mixB], sf);
    return m.mixKind == RT_MIX_ADD ? 1.0f - (1.0f - a) * (1.0f - b * k) : a * (1.0f - k) + b * k;
}
#endif

RT_FUNC float rtSpecLevel(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float lv = m.specLevel;
    RtVec3 c; float a;
    if (rtSlotSample(s, m.specLevelMap, sf, c, a))
    {
        float k = rtClamp01(m.specLevelMap.amount);
        lv = lv * (1.0f - k) + rtSlotMono(s, m, m.specLevelMap, c, a) * k;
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
        RtTri tr; tr.e1 = sf.e1; tr.e2 = sf.e2;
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
        float unitU = b.procUnit > 0.0f ? b.procUnit : b.procUnit < 0.0f ? -b.procUnit * lu : lu;
        float unitV = b.procUnit > 0.0f ? b.procUnit : b.procUnit < 0.0f ? -b.procUnit * lv : lv;
        RtVec3 c; float a;
        float h0 = 0.0f, h1 = 0.0f, h2 = 0.0f;
        if (m.flags & RT_MF_BUMP2D)
        {
            // 2D maps (Checker, Gradient, Tiles, ...): white is raised, and edges
            // are a pixel wide (measured against Scanline: probes/bump2d_fit.ms).
            float fp = sf.footprint * sf.invCos;
            float du = rtMinf(0.1f, rtMaxf(fp / unitU, 0.002f)), dv = rtMinf(0.1f, rtMaxf(fp / unitV, 0.002f));
            float g[2];
            for (int k = 0; k < 2; k++)
            {
                RtVec3 st = k == 0 ? T * (0.5f * du * unitU) : B * (0.5f * dv * unitV);
                float su = k == 0 ? 0.5f * du * unitU / lu : 0.0f, sv = k == 1 ? 0.5f * dv * unitV / lv : 0.0f;
                RtSurface q = sf;
                h0 = h1 = 0.0f;
                q.P = sf.P + st; q.u = sf.u + su; q.v = sf.v + sv;
                if (rtEvalProc(s, b.proc, b.procLen, q, c, a)) h1 = rtLuminance(c);
                q.P = sf.P - st; q.u = sf.u - su; q.v = sf.v - sv;
                if (rtEvalProc(s, b.proc, b.procLen, q, c, a)) h0 = rtLuminance(c);
                g[k] = (h1 - h0) / (k == 0 ? du : dv);
            }
            return rtNormalize(N - (T * g[0] + B * g[1]) * (b.amount * m.bumpAmount));
        }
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
    RtTri tr; tr.e1 = sf.e1; tr.e2 = sf.e2;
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
    RtTri tr; tr.e1 = sf.e1; tr.e2 = sf.e2;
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
    RtVec3 kt;          // diffuse transmission (translucency): light from behind
    // Standard material: Blinn highlight.
    RtVec3 specular;
    float  specLevel, specExp;
    // PBR: GGX lobes.
    RtVec3 F0, F90;
    float  alpha;       // roughness^2
    float  trans;       // transmission weight
    RtVec3 transTint;
    float  msComp;      // multiple-scattering energy compensation for rough specular
    float  alphaT;      // transmission roughness^2
    // Glowing triangles sampled for the glossy (GGX) reflection too:
    // 0 = no, 1 = weighted against the glossy bounce (MIS), 2 = alone
    // (no glossy bounce follows: maximum depth reached).
    int    glossLights;
    // Anisotropic GGX (aniso = 1): roughness^2 along T and along N x T.
    int    aniso;
    float  ax, ay;
    RtVec3 T;
    // Clear coat over the base: weight, roughness^2, and the share of
    // light that gets through the coat to the base (1 = no coat).
    float  coat, coatAlpha, baseK;
    // Low-discrepancy sampling: pixel seed (0 = random), sample number and
    // the first of this hit's dimension pairs.
    unsigned int ldsSeed;
    int    ldsK, ldsPair;
    int    tag;         // the object (Exclude / Include lists)
    bool   ownLight;    // lamps are left to rtExtraLight
};

// Specular Fresnel including the energy that single-scattering GGX loses
// on rough surfaces (light bouncing between microfacets), so rough metals
// don't come out too dark.
RT_FUNC RtVec3 rtSpecF(const RtBsdf& b, float vdh)
{
#if RT_LEVEL < 1
    float k = 1.0f - rtClamp01(vdh), k5 = k * k * k * k * k;
    RtVec3 F = b.F0 + (b.F90 - b.F0) * k5;
#else
    RtVec3 F = rtSchlick(b.F0, vdh);
#endif
    return F * (rtV(1.0f, 1.0f, 1.0f) + b.F0 * (b.msComp - 1.0f)) * b.baseK;
}

// A colour slot: map blended over the base colour by the amount.
RT_FUNC RtVec3 rtSlotColor(const RtScene& s, const RtMapSlot& slot, const RtSurface& sf, RtVec3 base)
{
    RtVec3 c; float a;
    if (!rtSlotSample(s, slot, sf, c, a)) return base;
    // A map with alpha below 1 lies over the base colour, as in Max's
    // materials: c + base * (1 - a), the colour taken as premultiplied.
    if (a < 1.0f) c = c + base * (1.0f - rtClamp01(a));
    float k = rtClamp01(slot.amount);
    return base * (1.0f - k) + c * k;
}

// Translucent colour at this point, with its map.
RT_FUNC RtVec3 rtTranslColor(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    RtVec3 c; float a;
    if (!rtSlotSample(s, m.translMap, sf, c, a)) return m.translucent;
    if (a < 1.0f) c = c + m.translucent * (1.0f - rtClamp01(a));   // over the colour, as Max
    float k = rtClamp01(m.translMap.amount);
    float scale = m.model != RT_MODEL_STANDARD ? m.translMix : 1.0f;
    return m.translucent * (1.0f - k) + c * (k * scale);
}

RT_FUNC void rtMakeBsdf(const RtScene& s, const RtMaterial& m, const RtSurface& sf, RtVec3 base,
                        float specLevel, float ndv, RtBsdf& b, float f0 = 0.04f)
{
    b.pbr = m.model != RT_MODEL_STANDARD;
    b.glossLights = 0;
    b.aniso = 0; b.ax = b.ay = 1.0f; b.T = rtV(1.0f, 0.0f, 0.0f);
    b.coat = 0.0f; b.coatAlpha = 1.0f; b.baseK = 1.0f;
    b.ldsSeed = 0u; b.ldsK = 0; b.ldsPair = 0; b.tag = 0; b.ownLight = false;
    b.F90 = rtV(1.0f, 1.0f, 1.0f);
    if (!b.pbr)
    {
        b.kd = base;
        b.kt = rtTranslColor(s, m, sf);
        b.specular = m.specular; b.specLevel = specLevel; b.specExp = m.specExp;
#if RT_LEVEL < 1
        if (m.flags & RT_MF_STDMAPS)
        {
            b.specular = rtSlotColor(s, m.metalMap, sf, m.specular);
            RtVec3 c; float a;
            if (rtSlotSample(s, m.roughMap, sf, c, a))
            {
                float k = rtClamp01(m.roughMap.amount), g = 0.1f * (logf(rtMaxf(m.specExp, 1.0f)) * 1.442695041f - 1.0f);
                g = g * (1.0f - k) + rtSlotMono(s, m, m.roughMap, c, a) * k;
                b.specExp = powf(2.0f, 1.0f + 10.0f * rtClamp01(g));
            }
        }
#endif
        b.F0 = rtV(0.0f, 0.0f, 0.0f); b.alpha = 1.0f; b.alphaT = 1.0f; b.trans = 0.0f; b.transTint = b.F0;
        b.msComp = 1.0f;
        return;
    }
    float metal = rtClamp01(rtSlotScalar(s, m.metalMap, sf, m.metallic));
    float rough = rtClamp01(rtSlotScalar(s, m.roughMap, sf, m.roughness));
    float trans = rtClamp01(m.transmission) * (1.0f - metal);
    if (RT_L1(m.sssRadius > 0.0f)) trans = 1.0f - metal;   // subsurface: all light goes in (rtShadeTask walks it)
    b.alpha = rtMaxf(rough * rough, 0.002f);
    b.alphaT = b.alpha;
    b.ax = b.ay = b.alpha;
    // Single-scattering albedo of our GGX lobe, fitted (white furnace test).
    float E = 1.0f - 0.684f * powf(b.alpha, 1.26f);
    b.msComp = 1.0f / rtMaxf(E, 0.2f);
    b.F0 = rtV(f0, f0, f0) * (1.0f - metal) + base * metal;
    RtVec3 F = rtSchlick(b.F0, ndv);
#if RT_LEVEL < 1
    const RtMatExtra* x = m.extra ? &s.matExtra[m.extra - 1] : 0;
    if (x && rtSlotOn(x->reflGlossMap))
    {
        rough = 1.0f - rtClamp01(rtSlotScalar(s, x->reflGlossMap, sf, 1.0f - rough));
        b.alpha = b.alphaT = b.ax = b.ay = rtMaxf(rough * rough, 0.002f);
        b.msComp = 1.0f / rtMaxf(1.0f - 0.684f * powf(b.alpha, 1.26f), 0.2f);
    }
    if (m.refl90 > 0.0f)
    {
        RtVec3 rc = (m.flags & RT_MF_REFLMETAL) ? m.reflCol * base : m.reflCol;
        if (x) rc = rtSlotColor(s, x->reflColMap, sf, rc);
        b.F0 = rc * m.refl0; b.F90 = rc * m.refl90;
        float k = 1.0f - rtClamp01(ndv); k = k * k * k * k * k;
        F = b.F0 + (b.F90 - b.F0) * k;
        if (m.flags & RT_MF_REFLMETAL)
        {
            // Measured from Arch & Design's metal: what is left for the diffuse colour.
            float u = 1.0f - (m.refl0 + (m.refl90 - m.refl0) * k);
            u = rtClamp01(1.0f - u * u);
            F = rtV(u, u, u);
        }
    }
    if (m.flags & RT_MF_TRANSCOL) b.alphaT = rtMaxf(m.transRough * m.transRough, 0.002f);
    if (x && rtSlotOn(x->refrGlossMap))
    {
        float r = 1.0f - rtClamp01(rtSlotScalar(s, x->refrGlossMap, sf, 1.0f - m.transRough));
        b.alphaT = rtMaxf(r * r, 0.002f);
    }
#endif
    float notF = 1.0f - rtMax3(F);
    RtVec3 kdAll = base * ((1.0f - metal) * (1.0f - trans) * notF);
    b.kd = kdAll * (1.0f - rtClamp01(m.translMix));
    b.kt = m.translMix > 0.0f ? kdAll * rtTranslColor(s, m, sf) : rtV(0.0f, 0.0f, 0.0f);
    b.trans = trans * notF;
    b.transTint = RT_L1(m.sssRadius > 0.0f) ? rtV(1.0f, 1.0f, 1.0f) : base;
#if RT_LEVEL < 1
    if (m.flags & RT_MF_TRANSCOL) b.transTint = x ? rtSlotColor(s, x->refrColMap, sf, m.transCol) : m.transCol;
#endif
    b.specular = rtV(0.0f, 0.0f, 0.0f); b.specLevel = 0.0f; b.specExp = 0.0f;
    // Sheen: a soft rim at grazing angles (velvet, cloth).
    if (RT_L1(m.sheen > 0.0f))
    {
        float f = 1.0f - ndv; f = f * f; f = f * f;
        b.kd = b.kd + (base * 0.5f + rtV(0.5f, 0.5f, 0.5f)) * (rtClamp01(m.sheen) * f * (1.0f - metal));
    }
    // Clear coat: a smooth dielectric layer on top (IOR 1.5); what it
    // reflects doesn't reach the base.
    if (RT_L1(m.coat > 0.0f))
    {
        b.coat = rtClamp01(m.coat);
        b.coatAlpha = rtMaxf(m.coatAlpha, 0.002f);
        float f = 1.0f - ndv, f5 = f * f * f * f * f;
        b.baseK = 1.0f - b.coat * (0.04f + 0.96f * f5);
        b.kd = b.kd * b.baseK; b.kt = b.kt * b.baseK; b.trans = b.trans * b.baseK;
    }
}

// Subsurface: the single-scattering albedo that gives this overall colour
// after many scattering events (van de Hulst inversion, as in PBRT).
RT_FUNC float rtSssAlbedo1(float A)
{
    A = rtClamp01(A);
    float k = 4.09712f + 4.20863f * A - sqrtf(9.59217f + 41.6808f * A + 17.7126f * A * A);
    return rtClamp01(1.0f - k * k);
}

// Smith G1 for GGX (separable), alpha = roughness^2.
RT_FUNC float rtSmithG1(float ndx, float alpha)
{
    float a2 = alpha * alpha;
    return 2.0f * ndx / (ndx + sqrtf(a2 + (1.0f - a2) * ndx * ndx));
}

// Henyey-Greenstein phase function: cosT between the light's direction of
// travel before and after scattering; and a direction sampled from it
// around the direction of travel d (its weight, phase / pdf, is 1).
RT_FUNC float rtHgPhase(float cosT, float g)
{
    float d = 1.0f + g * g - 2.0f * g * cosT;
    return (1.0f - g * g) / (12.5663706f * d * sqrtf(rtMaxf(d, 1e-6f)));
}
RT_FUNC RtVec3 rtHgSample(RtVec3 d, float g, float r1, float r2)
{
    float c;
    if (fabsf(g) < 1e-3f) c = 1.0f - 2.0f * r1;
    else
    {
        float q = (1.0f - g * g) / (1.0f - g + 2.0f * g * r1);
        c = (1.0f + g * g - q * q) / (2.0f * g);
    }
    c = rtMaxf(-1.0f, rtMinf(1.0f, c));
    float sn = sqrtf(rtMaxf(0.0f, 1.0f - c * c)), ph = 6.28318530718f * r2;
    RtVec3 T, B;
    rtBasis(d, T, B);
    return rtNormalize(T * (sn * cosf(ph)) + B * (sn * sinf(ph)) + d * c);
}

// Low-discrepancy samples: the (0,2)-sequence, Owen-scrambled and shuffled by
// hashing (Burley, "Practical Hash-based Owen Scrambling"). Sample k of a
// pixel, dimension pair 'pair': spreads a pixel's samples evenly.
RT_FUNC unsigned int rtBrev(unsigned int x)
{
#ifdef __CUDA_ARCH__
    return __brev(x);
#else
    x = (x << 16) | (x >> 16);
    x = ((x & 0x00ff00ffu) << 8) | ((x & 0xff00ff00u) >> 8);
    x = ((x & 0x0f0f0f0fu) << 4) | ((x & 0xf0f0f0f0u) >> 4);
    x = ((x & 0x33333333u) << 2) | ((x & 0xccccccccu) >> 2);
    return ((x & 0x55555555u) << 1) | ((x & 0xaaaaaaaau) >> 1);
#endif
}
RT_FUNC unsigned int rtOwen(unsigned int x, unsigned int seed)
{
    x = rtBrev(x);
    x += seed;
    x ^= x * 0x6c50b47cu; x ^= x * 0xb82f1e52u; x ^= x * 0xc7afe638u; x ^= x * 0x8d22f6e6u;
    return rtBrev(x);
}
RT_FUNC unsigned int rtPixelSeed(const RtScene& s, float sx, float sy)
{
    return rtHash((unsigned int)((int)floorf(sy) * 65537 + (int)floorf(sx)) ^ 0x2545f491u ^ s.frameSeed) | 1u;
}
// (Real calls: used in many places, and inlining them all crashed CUDA 8's ptxas.)
RT_FUNC_CALL void rtLds2(unsigned int seed, int k, int pair, float& u, float& v)
{
    unsigned int h = rtHash(seed + (unsigned int)pair * 0x9e3779b9u);
    unsigned int i = rtOwen((unsigned int)k, h), y = 0u;
    unsigned int x = rtOwen(rtBrev(i), rtHash(h ^ 0x51633e2du));
    for (unsigned int d = 0x80000000u; i; i >>= 1, d ^= d >> 1) if (i & 1u) y ^= d;
    y = rtOwen(y, rtHash(h ^ 0x68bc21ebu));
    u = (float)(x >> 8) * 5.9604645e-8f;
    v = (float)(y >> 8) * 5.9604645e-8f;
}

// Anisotropy: the tangent frame (U direction of the mesh UVs, turned by
// the rotation) and the two roughnesses. N is the final shading normal.
RT_FUNC void rtAnisoFrame(const RtScene& s, const RtMaterial& m, const RtSurface& sf, RtVec3 N, RtBsdf& b)
{
    float k = rtClamp01(m.anisotropy);
    if (RT_LEVEL >= 2 || !b.pbr || k <= 0.0f) return;
    RtVec3 T, B;
    const RtTriUV& t = s.uvs[sf.tri];
    float du1 = t.u1 - t.u0, dv1 = t.v1 - t.v0, du2 = t.u2 - t.u0, dv2 = t.v2 - t.v0;
    float det = du1 * dv2 - du2 * dv1;
    RtVec3 dPdu = rtV(0.0f, 0.0f, 0.0f);
    if (fabsf(det) > 1e-20f) dPdu = (sf.e1 * dv2 - sf.e2 * dv1) * (1.0f / det);
    dPdu = dPdu - N * rtDot(N, dPdu);
    if (rtDot(dPdu, dPdu) > 1e-20f) T = rtNormalize(dPdu);
    else rtBasis(N, T, B);
    if (m.anisoRotation != 0.0f)
        T = T * cosf(m.anisoRotation) + rtCross(N, T) * sinf(m.anisoRotation);
    float aspect = sqrtf(1.0f - 0.9f * k);
    b.ax = rtMinf(rtMaxf(b.alpha / aspect, 0.002f), 1.0f);
    b.ay = rtMaxf(b.alpha * aspect, 0.002f);
    b.T = T;
    // Energy compensation for the rougher direction (see rtMakeBsdf).
    float arms = sqrtf(0.5f * (b.ax * b.ax + b.ay * b.ay));
    b.msComp = 1.0f / rtMaxf(1.0f - 0.684f * powf(arms, 1.26f), 0.2f);
    b.aniso = 1;
}

// GGX normal distribution, anisotropic when the material is.
RT_FUNC float rtSpecD(const RtBsdf& b, RtVec3 N, RtVec3 H, float ndh)
{
    if (!RT_L2(b.aniso)) return rtGgxD(ndh, b.alpha * b.alpha);
    const float kPi = 3.14159265358979f;
    RtVec3 Bt = rtCross(N, b.T);
    float hx = rtDot(H, b.T) / b.ax, hy = rtDot(H, Bt) / b.ay;
    float d = hx * hx + hy * hy + ndh * ndh;
    return 1.0f / (kPi * b.ax * b.ay * d * d);
}

// Roughness seen along direction w (anisotropic Smith).
RT_FUNC float rtAnisoAlpha(const RtBsdf& b, RtVec3 N, RtVec3 w)
{
    RtVec3 Bt = rtCross(N, b.T);
    float x = rtDot(w, b.T), y = rtDot(w, Bt);
    float r = x * x + y * y;
    if (r < 1e-12f) return b.alpha;
    return sqrtf((x * x * b.ax * b.ax + y * y * b.ay * b.ay) / r);
}

RT_FUNC float rtG1(float c, float alpha) { float k = alpha * 0.5f; return c / (c * (1.0f - k) + k); }

// Shadowing-masking, matching rtGgxG when isotropic.
RT_FUNC float rtSpecG(const RtBsdf& b, RtVec3 N, RtVec3 V, RtVec3 L, float ndv, float ndl)
{
    if (!RT_L2(b.aniso)) return rtGgxG(ndv, ndl, b.alpha);
    return rtG1(ndv, rtAnisoAlpha(b, N, V)) * rtG1(ndl, rtAnisoAlpha(b, N, L));
}

// Samples a microfacet normal with pdf rtSpecD * (N.H).
RT_FUNC RtVec3 rtSpecSampleH(const RtBsdf& b, RtVec3 N, float r1, float r2)
{
    if (!RT_L2(b.aniso)) return rtGgxSampleH(N, b.alpha, r1, r2);
    const float kTwoPi = 6.28318530718f;
    float sl = sqrtf(r2 / rtMaxf(1.0f - r2, 1e-7f));
    float phi = kTwoPi * r1;
    RtVec3 Bt = rtCross(N, b.T);
    return rtNormalize(N - b.T * (b.ax * sl * cosf(phi)) - Bt * (b.ay * sl * sinf(phi)));
}

// How strongly a material glows, for picking glowing triangles to sample.
RT_FUNC float rtEmitLevel(const RtMaterial& m)
{
    if (m.flags & RT_MF_SIMAP) return 0.0f;      // (which parts glow is only known on hitting them)
    float e = 0.3f * m.selfIllum.x + 0.59f * m.selfIllum.y + 0.11f * m.selfIllum.z;
    if (m.emissionMap.tex >= 0 || m.emissionMap.proc >= 0)
        e = rtMaxf(e, m.emissionStrength * m.emissionMap.amount);
    return e;
}

// Standard, Self-Illumination as an amount: the share of the lighting it replaces.
RT_FUNC float rtSelfIllum(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    float v = m.selfIllumAmt;
#if RT_LEVEL < 1
    if (m.flags & RT_MF_SIMAP)
    {
        RtVec3 c; float a;
        if (rtSlotSample(s, m.emissionMap, sf, c, a))
        {
            float k = rtClamp01(m.emissionMap.amount);
            v = v * (1.0f - k) + rtSlotMono(s, m, m.emissionMap, c, a) * k;
        }
    }
#endif
    return rtClamp01(v);
}

// Emitted light (Standard self-illumination or PBR emission).
RT_FUNC RtVec3 rtEmission(const RtScene& s, const RtMaterial& m, const RtSurface& sf)
{
    if (m.model == RT_MODEL_STANDARD && (m.selfIllumAmt > 0.0f || (m.flags & RT_MF_SIMAP)))
        return rtDiffuseColor(s, m, sf) * rtSelfIllum(s, m, sf);
    RtVec3 c; float a;
    if (rtSlotSample(s, m.emissionMap, sf, c, a))
    {
        float k = rtClamp01(m.emissionMap.amount);
        RtVec3 e = c * m.emissionStrength;
        if (a < 1.0f) e = e + m.selfIllum * (1.0f - rtClamp01(a));   // over the colour
        return m.selfIllum * (1.0f - k) + e * k;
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
    if (s.envMode == RT_ENV_LATLONG || s.envMode == RT_ENV_SKYLIGHT)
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

// time: in the shutter, for lights that move (motion blur).
RT_FUNC float rtLightSample(const RtScene& s, const RtLight& L, RtVec3 P, float r1, float r2, RtVec3& toLight, float& dist,
                            float time = 0.5f)
{
    RtVec3 Lpos = L.pos, Ldir = L.dir, Lax = L.ax, Lay = L.ay;
#if RT_LEVEL < 1
    if (L.moving)
    {
        Lpos = Lpos + (L.posB - Lpos) * time;
        Ldir = rtNormalize(Ldir + (L.dirB - Ldir) * time);
        Lax = Lax + (L.axB - Lax) * time;
        Lay = Lay + (L.ayB - Lay) * time;
    }
#endif
    RtVec3 lp = Lpos;
#if RT_LEVEL < 1
    if (L.fireNum > 0)
    {
        int k = (int)(r1 * L.fireNum);
        lp = Lpos = s.firePts[L.firePt + (k < L.fireNum ? k : L.fireNum - 1)];
    }
    else
#endif
    if (L.shape == RT_SHAPE_RECT)
        lp = lp + Lax * (2.0f * r1 - 1.0f) + Lay * (2.0f * r2 - 1.0f);
    else if (L.shape == RT_SHAPE_LINE)
        lp = lp + Lax * (2.0f * r1 - 1.0f);
    else if (L.shape == RT_SHAPE_DISC || L.shape == RT_SHAPE_SPHERE)
    {
        const float kTwoPi = 6.28318530718f;
        float r = sqrtf(r1) * L.radius, phi = kTwoPi * r2;
        if (L.shape == RT_SHAPE_DISC)
            lp = lp + rtNormalize(Lax) * (r * cosf(phi)) + rtNormalize(Lay) * (r * sinf(phi));
        else
        {
            // Disc facing P approximates the sphere's silhouette.
            RtVec3 n = rtNormalize(P - Lpos), T, B;
            rtBasis(n, T, B);
            lp = lp + T * (r * cosf(phi)) + B * (r * sinf(phi));
        }
    }

    float atten = 1.0f;
    if (L.type == RT_LIGHT_DIRECT)
    {
        toLight = -Ldir;
        dist = RT_INF;
        if (!L.overshoot)
        {
            RtVec3 rel = P - Lpos;
            RtVec3 axial = Ldir * rtDot(rel, Ldir);
            float r = rtLength(rel - axial);
            atten *= 1.0f - rtSmoothstep(L.hot, L.fall, r);
        }
        return atten;
    }

    RtVec3 d = lp - P;
    dist = rtLength(d);
    toLight = dist > 0.0f ? d * (1.0f / dist) : rtV(0.0f, 0.0f, 1.0f);

    // Cone and decay are measured from the light's centre, as in Max.
    RtVec3 dc = Lpos - P;
    float distC = rtLength(dc);
#if RT_LEVEL < 1
    const float md = L.fireNum > 0 ? L.radius : L.minDist;
    if (distC < md) { atten *= distC * distC / (md * md); }
#endif
    if (L.type == RT_LIGHT_SPOT && !L.overshoot)
    {
        float c = distC > 0.0f ? rtDot(-dc * (1.0f / distC), Ldir) : 1.0f;
        atten *= rtSmoothstep(L.fall, L.hot, c);
    }
    if (L.decay == 3 && L.decayRadius > 0.0f)
    {
        float k = L.decayRadius / rtMaxf(distC, 0.01f * L.decayRadius);
        atten *= k * k;
    }
    else if (L.decay > 0 && L.decayRadius > 0.0f && distC > L.decayRadius)
    {
        float k = L.decayRadius / distC;
        atten *= (L.decay == 1) ? k : k * k;
    }
    if (L.useFarAtten)
        atten *= 1.0f - rtSmoothstep(L.farStart, L.farEnd, distC);
    if (L.iesNV > 0)
        atten *= rtIesLookup(s, L, -toLight);
    if (L.emitCos)
    {
        // Lambertian emitter: the sphere from its centre, other shapes from
        // the sampled point.
        RtVec3 out = L.shape == RT_SHAPE_SPHERE ? (distC > 0.0f ? -dc * (1.0f / distC) : Ldir) : -toLight;
        atten *= rtMaxf(0.0f, rtDot(Ldir, out));
    }
    if (L.nearField && L.shape != RT_SHAPE_POINT && L.shape != RT_SHAPE_SPHERE)
    {
        float r = distC / rtMaxf(dist, 1e-6f);
        atten *= rtMinf(r * r, 25.0f);
    }
    return atten;
}

// Fills the parts of RtSurface that depend on the hit.
// The hit triangle in world space: edges and corner normals (instances
// are transformed; world triangles are copied).
RT_FUNC void rtHitGeometry(const RtScene& s, const RtHit& h, RtVec3& e1, RtVec3& e2,
                           RtVec3& n0, RtVec3& n1, RtVec3& n2, int& object)
{
    const RtTri& tr = s.tris[h.tri];
    const RtTriShade& sh = s.shade[h.tri];
    if (h.inst < 0)
    {
        e1 = tr.e1; e2 = tr.e2; n0 = rtOctDecode(sh.n0); n1 = rtOctDecode(sh.n1); n2 = rtOctDecode(sh.n2);
        object = sh.object;
        return;
    }
    const RtInstance& I = s.instances[h.inst];
    const float *xo, *xw;
    float bo[12], bw[12];
    rtInstanceXform(s, h.inst, h.time, xo, xw, bo, bw);
    if (RT_L2(I.deformed && s.deformTris))
    {
        RtTri lt = rtLerpTri(tr, s.deformTris[h.tri + I.deformOff], h.time);
        e1 = rtXformDir(xo, lt.e1);
        e2 = rtXformDir(xo, lt.e2);
    }
    else
    {
        e1 = rtXformDir(xo, tr.e1);
        e2 = rtXformDir(xo, tr.e2);
    }
    n0 = rtXformNormal(xw, rtOctDecode(sh.n0));
    n1 = rtXformNormal(xw, rtOctDecode(sh.n1));
    n2 = rtXformNormal(xw, rtOctDecode(sh.n2));
    object = I.object;
}

RT_FUNC void rtMakeSurface(const RtScene& s, const RtHit& h, RtVec3 d, RtVec3 Ng, float footprint, RtSurface& sf)
{
    sf.tri = h.tri;
    sf.inst = h.inst;
    sf.time = h.time;
    RtVec3 n0, n1, n2;
    rtHitGeometry(s, h, sf.e1, sf.e2, n0, n1, n2, sf.object);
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
    return m.opacity >= 1.0f && !rtSlotOn(m.opacityMap) && !(m.flags & RT_MF_VARY) && rtTransmits(m) <= 0.0f;
}

// Shadow triangles in a leaf. Multiplies their transmission into trans;
// returns false once (almost) no light gets through.
// Absorption per scene unit, averaged over the channels (0 = clear).
RT_FUNC bool rtHasAbsorb(const RtMaterial& m)
{
    return m.absorb.x < 1.0f || m.absorb.y < 1.0f || m.absorb.z < 1.0f;
}
RT_FUNC float rtAbsorbAvg(const RtMaterial& m)
{
    if (!rtHasAbsorb(m)) return 0.0f;
    return -(logf(rtMaxf(m.absorb.x, 1e-6f)) + logf(rtMaxf(m.absorb.y, 1e-6f))
             + logf(rtMaxf(m.absorb.z, 1e-6f))) * (1.0f / 3.0f);
}
RT_FUNC RtVec3 rtAbsorbSigma(const RtMaterial& m)
{
    return rtV(-logf(rtClamp01(rtMaxf(m.absorb.x, 1e-6f))), -logf(rtClamp01(rtMaxf(m.absorb.y, 1e-6f))),
               -logf(rtClamp01(rtMaxf(m.absorb.z, 1e-6f))));
}

// Absorption along a shadow ray: the length inside an object is the sum of
// its exit distances minus its entry distances, which doesn't depend on
// the order the hits are found in. tau collects sigma x length; entered and
// exited sum the sigmas, to close an object the ray ends inside.
struct RtShadowFog { float tau, entered, exited; };

// How much light gets through one face of glass in a shadow ray (which goes
// straight on): less at grazing angles (Fresnel), and on curved glass also less
// towards the edge, where it bends the light away - a stand-in for the
// shadow under a glass ball when caustics are off. Flat panes stay clear.
RT_FUNC float rtGlassShade(const RtScene& s, int tri, float u, float v, const RtTri& tr, RtVec3 d, float ior)
{
    const RtTriShade& sh = s.shade[tri];
    float dl = rtDot(d, d);
    RtVec3 n;
    bool curved = sh.n0 != sh.n1 || sh.n0 != sh.n2;
    if (curved) n = rtOctDecode(sh.n0) * (1.0f - u - v) + rtOctDecode(sh.n1) * u + rtOctDecode(sh.n2) * v;
    else n = rtCross(tr.e1, tr.e2);
    float nl = rtDot(n, n);
    if (nl <= 0.0f || dl <= 0.0f) return 1.0f;
    float c = rtMinf(1.0f, fabsf(rtDot(n, d)) / sqrtf(nl * dl));
    float f0 = (ior - 1.0f) / rtMaxf(ior + 1.0f, 1e-3f), k = 1.0f - c;
    f0 = f0 * f0;
    float T = 1.0f - (f0 + (1.0f - f0) * k * k * k * k * k);
    if (curved && fabsf(ior - 1.0f) > 0.02f) T *= 0.15f + 0.85f * c * c;
    return T;
}

// how: RT_SH_LIGHT: towards a light (not the sky or an ambient occlusion ray);
// RT_SH_ONESIDED: only faces that look at the light cast shadows (2-Sided
// Shadows off); from bit 8 up: 1 + the light's Exclude list.
enum { RT_SH_LIGHT = 1, RT_SH_ONESIDED = 2 };
RT_FUNC int rtShadowHow(const RtLight& L)
{
#if RT_LEVEL < 1
    return RT_SH_LIGHT | ((L.flags & RT_LF_ONESIDED) ? RT_SH_ONESIDED : 0) | ((L.excl + 1) << 8);
#else
    return RT_SH_LIGHT | ((L.flags & RT_LF_ONESIDED) ? RT_SH_ONESIDED : 0);
#endif
}

// (o, d) are in the leaf's space: world, or instance 'inst''s object space.
RT_FUNC bool rtShadowLeaf(const RtScene& s, int first, int count, RtVec3 o, RtVec3 d, float maxDist,
                          float& trans, RtShadowFog& fog, int inst, float time, int how)
{
    const RtTri* close = RT_L2(inst >= 0 && s.instances[inst].deformed && s.deformTris)
                         ? s.deformTris + s.instances[inst].deformOff : 0;
    for (int i = first; i < first + count; i++)
    {
        float t, u, v;
        RtTri tr = close ? rtLerpTri(s.tris[i], close[i], time) : s.tris[i];
        if (!rtIntersectTri(tr, o, d, maxDist, t, u, v)) continue;
        const RtMaterial& m = s.materials[tr.material];
        if (m.noShadow) continue;
        if ((how & RT_SH_ONESIDED) && rtCulled(s, s.tris[i], -d)) continue;
#if RT_LEVEL < 1
        if (how >= 256)
        {
            if (s.lightMask)
            {
                int tag = RT_TAG(inst >= 0 ? s.instances[inst].tag : s.shade[i].tag);
                if (tag * 2 + 1 < s.numLightMask && ((s.lightMask[tag * 2 + 1] >> ((how >> 8) - 1)) & 1u)) continue;
            }
        }
        const bool vary = rtSlotOn(m.opacityMap) || (m.flags & RT_MF_VARY) != 0;
#else
        const bool vary = rtSlotOn(m.opacityMap);
#endif
        // With caustics, the light that glass lets through arrives as
        // photons (focused): the glass itself blocks the shadow ray.
        float through = RT_L2((how & RT_SH_LIGHT) && s.numPhotons > 0) ? 0.0f : rtTransmits(m);
        if (through > 0.0f) through *= rtGlassShade(s, i, u, v, tr, d, m.ior);
        if (rtIsOpaque(m) || (through <= 0.0f && m.opacity >= 1.0f && !vary)) { trans = 0.0f; return false; }
        float op = m.opacity;
        if (vary)
        {
            RtHit h; h.t = t; h.u = u; h.v = v; h.tri = i; h.inst = inst; h.time = time;
            RtSurface sf;
            rtMakeSurface(s, h, d, rtV(0.0f, 0.0f, 1.0f), 0.0f, sf);
            RtVec3 ng = rtNormalize(rtCross(sf.e1, sf.e2));
            RtVec3 dw = d, pw = o + d * t;
            if (inst >= 0)
            {
                const float *xo, *xw;
                float bo[12], bw[12];
                rtInstanceXform(s, inst, time, xo, xw, bo, bw);
                dw = rtXformDir(xo, d);
                pw = rtXform(xo, pw);
            }
            sf.P = pw;
            sf.N = rtDot(ng, dw) > 0.0f ? -ng : ng;
            sf.V = -rtNormalize(dw);
#if RT_LEVEL < 1
            op = (m.flags & RT_MF_VARY) ? rtOpacityAll(s, m, sf, rtDot(ng, dw) < 0.0f) : rtOpacity(s, m, sf);
#else
            op = rtOpacity(s, m, sf);
#endif
        }
        float block = rtClamp01(op) * (1.0f - through);
        trans *= 1.0f - block;
        if (trans <= 0.004f) { trans = 0.0f; return false; }
        float sig = rtAbsorbAvg(m);
        if (sig > 0.0f)
        {
            bool exiting = rtDot(rtCross(tr.e1, tr.e2), d) > 0.0f;
            if (exiting) { fog.tau += sig * t; fog.exited += sig; }
            else         { fog.tau -= sig * t; fog.entered += sig; }
        }
    }
    return true;
}

// Light transmitted from P along dir for maxDist: 0 = fully shadowed,
// 1 = unshadowed. Transparent and refractive surfaces let light through
// (straight, without caustics), like Max's ray-traced shadows. The
// product of transmissions doesn't depend on order, so this visits hits
// in any order and stops at the first opaque one, which is much cheaper
// than finding them nearest-first.
// One BVH for a shadow ray (world, or an instance's mesh in object space).
// Returns false once the ray is blocked.
RT_FUNC_CALL bool rtShadowBVH(const RtScene& s, int root, RtVec3 P, RtVec3 dir, float maxDist,
                              float& trans, RtShadowFog& fog, int inst, float time, int how)
{
    RtVec3 invD = rtV(rtSafeInv(dir.x), rtSafeInv(dir.y), rtSafeInv(dir.z));
    int stack[RT_TRAVERSAL_STACK];
    int sp = 0;
    int cur = root;
    for (;;)
    {
        const RtCNode& n = s.nodes[cur];
        RtVec3 lmin, lmax, rmin, rmax;
        rtNodeBoxes(n, lmin, lmax, rmin, rmax);
        float tl = 0.0f, tr = 0.0f;
        bool hl = n.left >= 0 && rtIntersectBox(lmin, lmax, P, invD, maxDist, tl);
        bool hr = n.right >= 0 && rtIntersectBox(rmin, rmax, P, invD, maxDist, tr);
        if (hl && n.lcount > 0)
        {
            if (!rtShadowLeaf(s, n.left, n.lcount, P, dir, maxDist, trans, fog, inst, time, how)) return false;
            hl = false;
        }
        if (hr && n.rcount > 0)
        {
            if (!rtShadowLeaf(s, n.right, n.rcount, P, dir, maxDist, trans, fog, inst, time, how)) return false;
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
    return true;
}

#if RT_LEVEL < 1
RT_FUNC_CALL float rtVolumeT(const RtScene& s, RtVec3 P, RtVec3 dir, float maxDist);
#endif
RT_FUNC_TRACE float rtShadow(const RtScene& s, RtVec3 P, RtVec3 dir, float maxDist, float time, int how)
{
    float trans = 1.0f;
    RtShadowFog fog; fog.tau = 0.0f; fog.entered = 0.0f; fog.exited = 0.0f;
#ifdef RT_OPTIX
    if (rtOptixOpaque())        // everything blocks light fully: one yes/no ray
    {
        if (rtOptixBlocked(P.x, P.y, P.z, dir.x, dir.y, dir.z, maxDist)) return 0.0f;
#if RT_LEVEL < 1
        if (s.numVolumes > 0) trans *= rtVolumeT(s, P, dir, maxDist);
#endif
        return trans;
    }
#endif
    if (s.worldRoot >= 0 && !rtShadowBVH(s, s.worldRoot, P, dir, maxDist, trans, fog, -1, time, how)) return 0.0f;
    if (s.numInstances > 0 && s.numTlas > 0)
    {
        RtVec3 invD = rtV(rtSafeInv(dir.x), rtSafeInv(dir.y), rtSafeInv(dir.z));
        int stack[RT_TRAVERSAL_STACK];
        int sp = 0, cur = 0;
        for (;;)
        {
            const RtCNode& n = s.tlas[cur];
            RtVec3 lmin, lmax, rmin, rmax;
            rtNodeBoxes(n, lmin, lmax, rmin, rmax);
            float tl = 0.0f, tr = 0.0f;
            bool hl = n.left >= 0 && rtIntersectBox(lmin, lmax, P, invD, maxDist, tl);
            bool hr = n.right >= 0 && rtIntersectBox(rmin, rmax, P, invD, maxDist, tr);
            for (int side = 0; side < 2; side++)
            {
                bool h = side == 0 ? hl : hr;
                int cnt = side == 0 ? n.lcount : n.rcount;
                if (!h || cnt <= 0) continue;
                int first = side == 0 ? n.left : n.right;
                for (int k = first; k < first + cnt; k++)
                {
                    const RtInstance& I = s.instances[k];
                    RtVec3 P2, d2;
                    if (!RT_L2(I.motion >= 0)) { P2 = rtXform(I.w2o, P); d2 = rtXformDir(I.w2o, dir); }
                    else rtMotionRay(s.motions[I.motion], time, P, dir, P2, d2);
                    if (!rtShadowBVH(s, I.root, P2, d2, maxDist, trans, fog, k, time, how))
                        return 0.0f;
                }
                if (side == 0) hl = false; else hr = false;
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
    }
    if (fog.entered > 0.0f || fog.exited > 0.0f)
    {
        // An absorbing object entered but not left again ends at the light.
        float open = fog.entered - fog.exited;
        if (open > 0.0f && maxDist < RT_INF) fog.tau += open * maxDist;
        if (fog.tau > 0.0f) trans *= expf(-fog.tau);
    }
#if RT_LEVEL < 1
    if (s.numVolumes > 0) trans *= rtVolumeT(s, P, dir, maxDist);
#endif
    return trans;
}

#if RT_LEVEL < 1
RT_FUNC_CALL float rtCloudShadow(const RtScene& s, RtVec3 P);
#endif

#if RT_LEVEL < 1
// A light's Projector Map at P: spots and directional lights like a slide,
// omnis all around (as a spherical environment).
RT_FUNC_CALL RtVec3 rtProjector(const RtScene& s, const RtLight& L, RtVec3 P)
{
    RtVec3 r = P - L.pos;
    float x = rtDot(r, L.projX), y = rtDot(r, L.projY), z = rtDot(r, L.dir), u, v;
    if (L.type == RT_LIGHT_OMNI)
    {
        RtVec3 d = rtNormalize(rtV(x, y, z));
        u = 0.5f + atan2f(d.x, -d.z) * 0.159154943f;
        v = 1.0f - acosf(rtMaxf(-1.0f, rtMinf(1.0f, d.y))) * 0.318309886f;
    }
    else
    {
        if (L.type == RT_LIGHT_SPOT)
        {
            if (z <= 0.0f) return rtV(0.0f, 0.0f, 0.0f);
            x /= z; y /= z;
        }
        if (fabsf(x) > 1.0f || fabsf(y) > 1.0f) return rtV(0.0f, 0.0f, 0.0f);
        u = 0.5f + 0.5f * x; v = 0.5f + 0.5f * y;
    }
    RtVec3 c; float a;
    return rtSampleTexture(s, L.projTex, u, v, 0.0f, c, a) ? c : rtV(1.0f, 1.0f, 1.0f);
}

// Does the light's Exclude / Include list keep it off object 'tag'?
RT_FUNC bool rtExcluded(const RtScene& s, const RtLight& L, int tag)
{
    return L.excl >= 0 && s.lightMask && tag * 2 < s.numLightMask && ((s.lightMask[tag * 2] >> L.excl) & 1u) != 0;
}
#endif

// One light's direct light at P (its area samples included), times scale.
// lg: the light mixer's images, each getting its lights' share times lgW.
RT_FUNC_TRACE void rtOneLight(const RtScene& s, const RtLight& L, RtVec3 P, RtVec3 N, RtVec3 Ng,
                             RtVec3 V, const RtBsdf& b, RtVec3 Pofs, RtVec3 Pback, bool translucent,
                             float ndv, float scale, unsigned int& rng, float time,
                             RtVec3& col, RtVec3& spec, RtVec3* lg, RtVec3 lgW)
{
    const float kPi = 3.14159265358979f;
#if RT_LEVEL < 1
    if (rtExcluded(s, L, b.tag)) return;
    const RtVec3 col0 = col, spec0 = spec;
    RtVec3 slide = rtV(1.0f, 1.0f, 1.0f);
    if (L.projTex >= 0) slide = rtProjector(s, L, P);
#endif
    int n = (L.shape == RT_SHAPE_POINT || RT_L1(L.minDist > 0.0f)) ? 1 : (s.lightSamples > 0 ? s.lightSamples : 1);   // (fire: many lights already)
    float inv = scale / n;
    for (int k = 0; k < n; k++)
    {
        bool soft = n > 1 || RT_L1(L.minDist > 0.0f);
        float r1 = soft ? rtRand(rng) : 0.5f, r2 = soft ? rtRand(rng) : 0.5f;
        if (RT_L1(b.ldsSeed && n > 1)) rtLds2(b.ldsSeed + (unsigned int)(&L - s.lights) * 7919u, b.ldsK * n + k, b.ldsPair, r1, r2);
        RtVec3 Ldir; float dist;
        float att = rtLightSample(s, L, P, r1, r2, Ldir, dist, time) * inv;
        if (att <= 0.0f) continue;
        float ndl = rtDot(N, Ldir);
        float dark = 0.0f;          // Shadow Colour: how much of it shows
        bool back = false;
        if (ndl <= 0.0f || rtDot(Ng, Ldir) <= 0.0f)
        {
            // Behind the surface: only translucency lets it through.
            if (!translucent || ndl >= 0.0f || rtDot(Ng, Ldir) >= 0.0f) continue;
            back = true;
        }

        if (L.shadows)
        {
            float tmax = (dist >= RT_INF) ? RT_INF : dist - 2.0f * s.eps;
            if (tmax > 0.0f)
            {
                float vis = rtShadow(s, back ? Pback : Pofs, Ldir, tmax, time, rtShadowHow(L));
#if RT_LEVEL < 1
                if (L.shDens != 1.0f || rtMax3(L.shColor) > 0.0f)
                {
                    float d = L.shDens * (1.0f - vis);
                    dark = att * d; vis = rtMaxf(0.0f, 1.0f - d);
                }
#endif
                att *= vis;
            }
            if (att <= 0.0f && dark <= 0.0f) continue;
        }
#if RT_LEVEL < 2
        if (L.atmos > 0.0f && s.numFogs > 0) att *= rtAtmosShadow(s, L, P, Ldir, dist);
#endif
#if RT_LEVEL < 1
        if (s.cloudCover > 0.0f && L.type == RT_LIGHT_DIRECT && rtDot(Ldir, s.cloudSunDir) > 0.99f)
            att *= rtCloudShadow(s, P);
#endif

        RtVec3 lc = L.color * att;
#if RT_LEVEL < 1
        if (dark > 0.0f) lc = lc + L.shColor * dark;
        if (L.projTex >= 0) lc = lc * slide;
        if (L.flags & RT_LF_NODIFFUSE) { if (back) continue; }
        else
#endif
        if (back)
        {
            col = col + b.kt * lc * (-ndl);
            continue;
        }
        else col = col + b.kd * lc * ndl;
#if RT_LEVEL < 1
        if (L.flags & RT_LF_NOSPECULAR) continue;
#endif

        RtVec3 H = rtNormalize(Ldir + V);
        float ndh = rtDot(N, H);
        if (!b.pbr)
        {
            if (ndh > 0.0f && b.specExp > 0.0f && b.specLevel > 0.0f)
                spec = spec + b.specular * lc * (b.specLevel * powf(ndh, b.specExp));
        }
        else if (ndh > 0.0f)
        {
            // GGX specular. Lights in Max give diffuse = colour x N.L, i.e.
            // the BRDF times pi, so the specular term is scaled the same way.
            float vdh = rtMaxf(rtDot(V, H), 0.0f);
            RtVec3 F = rtSpecF(b, vdh);
            float specD = rtSpecD(b, N, H, ndh) * rtSpecG(b, N, V, Ldir, ndv, ndl) / (4.0f * ndv * ndl);
            spec = spec + F * lc * (specD * ndl * kPi);
            if (RT_L1(b.coat > 0.0f))
            {
                float f = 1.0f - vdh, Fc = 0.04f + 0.96f * f * f * f * f * f;
                float Dc = rtGgxD(ndh, b.coatAlpha * b.coatAlpha);
                float Gc = rtSmithG1(ndv, b.coatAlpha) * rtSmithG1(ndl, b.coatAlpha);
                spec = spec + lc * (b.coat * Fc * Dc * Gc / (4.0f * ndv * ndl) * ndl * kPi);
            }
        }
    }
#if RT_LEVEL < 1
    if (lg && L.group >= 0) lg[L.group] = lg[L.group] + lgW * (col + spec - col0 - spec0);
#endif
}

// Many lights: a light's rough unshadowed diffuse brightness at P (from the
// light's centre), for choosing which lights to shadow-test. cand = false:
// the light cannot light P (a point light outside its cone or range, or
// behind an opaque surface); area lights always stay candidates.
RT_FUNC float rtLightEstimate(const RtScene& s, const RtLight& L, RtVec3 P, RtVec3 N,
                              bool translucent, bool& cand)
{
    RtVec3 d; float dist;
    float att = rtLightSample(s, L, P, 0.5f, 0.5f, d, dist);
    float ndl = rtDot(N, d);
    if (translucent) ndl = fabsf(ndl);
    float e = att > 0.0f && ndl > 0.0f ? fabsf(rtLuminance(L.color)) * att * ndl : 0.0f;
    cand = L.shape != RT_SHAPE_POINT || e > 0.0f;
    return e;
}

#if RT_LEVEL < 1
// How much light a tree node may bring to P.
RT_FUNC float rtLightNodeWeight(const RtLightNode& n, RtVec3 P)
{
    RtVec3 c = rtVMax(n.bmin, rtVMin(n.bmax, P)) - P;          // nearest point of the box
    RtVec3 h = (n.bmax - n.bmin) * 0.5f;
    RtVec3 m = (n.bmin + n.bmax) * 0.5f - P;
    float d2 = rtMaxf(rtMaxf(rtDot(c, c), 0.25f * rtDot(m, m)), rtMaxf(0.25f * rtDot(h, h), 1e-6f));
    return n.even + n.decay / d2;
}

// Picks a light for the point P by walking down the light tree; p: the
// chance of this light being picked. u: a random number 0..1.
RT_FUNC_CALL int rtPickLight(const RtScene& s, RtVec3 P, float u, unsigned int& rng, float& p)
{
    int k = 0;
    p = 1.0f;
    for (int guard = 0; guard < 64; guard++)
    {
        const RtLightNode& n = s.lightTree[k];
        if (n.left < 0) return ~n.left;
        float a = rtLightNodeWeight(s.lightTree[n.left], P), b = rtLightNodeWeight(s.lightTree[n.right], P);
        float q = a + b > 0.0f ? a / (a + b) : 0.5f;
        q = rtMinf(0.98f, rtMaxf(0.02f, q));
        if (u < q) { k = n.left; p *= q; u = u / q; }
        else { k = n.right; p *= 1.0f - q; u = (u - q) / (1.0f - q); }
        if (u >= 0.999999f || u <= 0.0f) u = rtRand(rng);
    }
    return 0;
}

// Light scattered towards the ray (direction of travel dir) at a point X in
// haze or smoke: every light, weighted by the phase function (asymmetry g).
RT_FUNC_TRACE RtVec3 rtScatterLight(const RtScene& s, RtVec3 X, RtVec3 dir, float g, unsigned int& rng, float time,
                                    RtVec3* lg, RtVec3 lgW)
{
    RtVec3 Ls = rtV(0.0f, 0.0f, 0.0f);
    bool tree = s.numLightTree > 0;
    int extra = tree ? (s.lightPicks > 0 ? s.lightPicks : 8) : 0;
    int n = tree ? s.numLightDistant + extra : s.numLights;
    const float u0 = tree ? rtRand(rng) : 0.0f;
    // Fire's own lights are many and close: one of them, picked by its brightness here.
    float fireSum = 0.0f, fireW = 0.0f; int fire = -1;
    if (!tree && s.fireLit)
    {
        for (int k = 0; k < s.numLights; k++)
        {
            const RtLight& L = s.lights[k];
            if (L.minDist <= 0.0f) continue;
            RtVec3 d = L.pos - X;
            float w = rtLuminance(L.color) / rtMaxf(rtDot(d, d), L.minDist * L.minDist);
            fireSum += w;
            if (rtRand(rng) * fireSum < w) { fire = k; fireW = w; }
        }
    }
    for (int k = 0; k < n; k++)
    {
        float scale = 1.0f;
        int li = k;
        if (tree && k < s.numLightDistant) li = s.lightDistant[k];
        else if (tree)
        {
            float p;
            li = rtPickLight(s, X, (k - s.numLightDistant + u0) / extra, rng, p);
            scale = 1.0f / (p * extra);
        }
        const RtLight& L = s.lights[li];
        if (L.minDist > 0.0f && fireSum > 0.0f)
        {
            if (li != fire) continue;
            scale = fireSum / fireW;
        }
        RtVec3 Ld; float ld;
        float att = rtLightSample(s, L, X, rtRand(rng), rtRand(rng), Ld, ld, time);
        if (att <= 0.0f) continue;
        if (L.shadows)
        {
            float tm = (ld >= RT_INF) ? RT_INF : ld - 2.0f * s.eps;
            if (tm > 0.0f) att *= rtShadow(s, X, Ld, tm, time, rtShadowHow(L));
            if (att <= 0.0f) continue;
        }
        if (s.cloudCover > 0.0f && L.type == RT_LIGHT_DIRECT && rtDot(Ld, s.cloudSunDir) > 0.99f)
            att *= rtCloudShadow(s, X);
        RtVec3 c = L.color * (scale * att * rtHgPhase(rtDot(dir, Ld), g));
        if (L.projTex >= 0) c = c * rtProjector(s, L, X);
        Ls = Ls + c;
        if (lg && L.group >= 0) lg[L.group] = lg[L.group] + lgW * c;
    }
    return Ls;
}
#endif

// Direct lighting from the scene's lights (area lights are sampled
// several times for soft shadows).
RT_FUNC_TRACE RtVec3 rtDirectLight(const RtScene& s, RtVec3 P, RtVec3 N, RtVec3 Ng,
                             RtVec3 V, const RtBsdf& b, RtVec3 emission, unsigned int& rng,
                             RtVec3* specOut = 0, float time = 0.5f, RtVec3* glossOut = 0,
                             RtVec3* lg = 0, RtVec3 lgW = rtV(0.0f, 0.0f, 0.0f))
{
    RtVec3 spec = rtV(0.0f, 0.0f, 0.0f);    // specular highlights, for render elements
    RtVec3 gloss = spec;                    // glowing objects in glossy reflections
    const float kPi = 3.14159265358979f;
    RtVec3 Pofs = P + Ng * s.eps;
    RtVec3 Pback = P - Ng * s.eps;      // shadow rays towards lights behind
    bool translucent = rtMax3(b.kt) > 0.0f;
    RtVec3 col = b.kd * s.ambient + emission;
    float ndv = rtMaxf(rtDot(N, V), 1e-4f);
    int picks = s.lightPicks;
#if RT_LEVEL < 1
    if (b.ownLight) {}
    else if (s.numLightTree > 0)
    {
        // Thousands of lights: the distant ones each, the others through the tree.
        for (int k = 0; k < s.numLightDistant; k++)
            rtOneLight(s, s.lights[s.lightDistant[k]], P, N, Ng, V, b, Pofs, Pback, translucent, ndv, 1.0f, rng, time, col, spec, lg, lgW);
        if (picks <= 0) picks = 8;
        const float u0 = rtRand(rng), step = 1.0f / (4 * picks);     // spread evenly over the tree
        for (int k = 0; k < picks; k++)
        {
            // Four suggestions from the tree, one kept in proportion to how
            // bright it is here (resampled importance sampling: same average).
            int chosen = -1; float sum = 0.0f, best = 0.0f;
            for (int c = 0; c < 4; c++)
            {
                float p;
                int li = rtPickLight(s, P, (4 * k + c + u0) * step, rng, p);
                bool cand; float e = rtLightEstimate(s, s.lights[li], P, N, translucent, cand);
                if (!cand) continue;
                e = rtMaxf(e, 1e-4f * fabsf(rtLuminance(s.lights[li].color)) + 1e-12f);
                float w = e / p;
                sum += w;
                if (rtRand(rng) * sum < w) { chosen = li; best = e; }
            }
            if (chosen >= 0)
                rtOneLight(s, s.lights[chosen], P, N, Ng, V, b, Pofs, Pback, translucent, ndv, sum / (4.0f * best * picks), rng, time, col, spec, lg, lgW);
        }
    }
    else
#endif
    if (picks <= 0 || s.numLights <= 2 * picks)
    {
        // Fire is up to eight lights a volume, each with a shadow ray through its own
        // smoke: with GI (many samples) two of them, picked by their brightness here.
        const bool pickFire = RT_L1(s.fireLit && s.giEnabled);
        for (int li = 0; li < s.numLights; li++)
            if (!pickFire || s.lights[li].minDist <= 0.0f)
                rtOneLight(s, s.lights[li], P, N, Ng, V, b, Pofs, Pback, translucent, ndv, 1.0f, rng, time, col, spec, lg, lgW);
#if RT_LEVEL < 1
        for (int k = 0; pickFire && k < 2; k++)
        {
            int chosen = -1; float sum = 0.0f, best = 0.0f;
            for (int li = 0; li < s.numLights; li++)
            {
                const RtLight& L = s.lights[li];
                if (L.minDist <= 0.0f) continue;
                RtVec3 d = L.pos - P;
                float d2 = rtMaxf(rtDot(d, d), L.minDist * L.minDist);
                // (A part evenly: lights with an extent can reach over the edge.)
                float w = rtLuminance(L.color) / d2 * (0.2f + rtMaxf(translucent ? fabsf(rtDot(N, d)) : rtDot(N, d), 0.0f) / sqrtf(d2));
                sum += w;
                if (rtRand(rng) * sum < w) { chosen = li; best = w; }
            }
            if (chosen >= 0)
                rtOneLight(s, s.lights[chosen], P, N, Ng, V, b, Pofs, Pback, translucent, ndv, 0.5f * sum / best, rng, time, col, spec, lg, lgW);
        }
#endif
    }
    else
    {
        // Many lights: shadow-test `picks` of them, chosen in proportion to
        // their brightness here (10% of the choice spread evenly, so no
        // light is left out), with stratified picks. A chosen light is
        // divided by its chance of being chosen, so the average is unchanged.
        float E = 0.0f; int C = 0;
        for (int li = 0; li < s.numLights; li++)
        {
            bool c; float e = rtLightEstimate(s, s.lights[li], P, N, translucent, c);
            if (c) { E += e; C++; }
        }
        float u0 = rtRand(rng), cum = 0.0f;
        int j = 0, ci = 0;
        for (int li = 0; li < s.numLights && j < picks; li++)
        {
            bool c; float e = rtLightEstimate(s, s.lights[li], P, N, translucent, c);
            if (!c) continue;
            ci++;
            if (C <= picks)
            {
                rtOneLight(s, s.lights[li], P, N, Ng, V, b, Pofs, Pback, translucent, ndv, 1.0f, rng, time, col, spec, lg, lgW);
                continue;
            }
            float p = E > 0.0f ? 0.9f * e / E + 0.1f / C : 1.0f / C;
            float hi = ci == C ? 2.0f : cum + p;
            int k = 0;
            while (j < picks && (j + u0) / picks < hi) { j++; k++; }
            cum = hi;
            if (k > 0)
                rtOneLight(s, s.lights[li], P, N, Ng, V, b, Pofs, Pback, translucent, ndv, k / (picks * p), rng, time, col, spec, lg, lgW);
        }
    }

    // Glowing triangles as lights (GI on): one sample, weighted against
    // finding them with a diffuse or glossy bounce (MIS).
    if (s.giEnabled && s.numEmit > 0 && s.emitTotal > 0.0f && (rtMax3(b.kd) > 0.0f || translucent || b.glossLights))
    {
        float r = rtRand(rng), ldsU;
        if (RT_L1(b.ldsSeed)) rtLds2(b.ldsSeed, b.ldsK, b.ldsPair + 1, r, ldsU);
        int k = rtCdfSearch(s.emitCdf, s.numEmit, r);
        int ti = s.emitTris[k];
        const RtTri& et = s.tris[ti];
        const RtMaterial& em = s.materials[et.material];
        float a1 = rtRand(rng), a2 = rtRand(rng);
        if (RT_L1(b.ldsSeed)) rtLds2(b.ldsSeed, b.ldsK, b.ldsPair + 2, a1, a2);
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
            float ngl = rtDot(Ng, dir);
            bool front = ndl > 0.0f && ngl > 0.0f;
            bool back = translucent && ndl < 0.0f && ngl < 0.0f;
            RtVec3 kSide = front ? b.kd : b.kt;
            ndl = fabsf(ndl);
            if (cosl > 1e-4f && (front || back))
            {
                float level = rtEmitLevel(em);
                float pdfW = level / s.emitTotal * d2 / cosl;          // solid angle
                float vis = rtShadow(s, front ? Pofs : Pback, dir, dist - 2.0f * s.eps - dist * 1e-4f, time);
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
                    col = col + kSide * Le * (vis * ndl * w / (kPi * pdfW));
                    if (b.glossLights && front)
                    {
                        // GGX reflection of the glowing point.
                        RtVec3 H = rtNormalize(dir + V);
                        float ndh = rtDot(N, H), vdh = rtDot(V, H);
                        if (ndh > 0.0f && vdh > 0.0f)
                        {
                            float D = rtSpecD(b, N, H, ndh);
                            float f = D * rtSpecG(b, N, V, dir, ndv, ndl) / (4.0f * ndv * ndl);
                            float pdfS = D * ndh / (4.0f * vdh);      // the glossy bounce's pdf
                            float wl = b.glossLights == 1 ? pdfW * pdfW / (pdfW * pdfW + pdfS * pdfS) : 1.0f;
                            gloss = gloss + rtSpecF(b, vdh) * Le * (vis * f * ndl * wl / pdfW);
                        }
                    }
                }
            }
        }
    }
    if (specOut) *specOut = spec;
    if (glossOut) *glossOut = gloss;
    return col + spec + gloss;
}

// Render elements (AOVs). Each camera path is sorted by what it did at
// the first surface it hit (passing through cut-out opacity doesn't
// count); the first six add up to the image. Lighting is the diffuse
// light divided by the surface colour.
// RT_AOV_AO: ambient occlusion of the first surface (1 = open, sky = 1),
// only when RtScene::aoDist > 0.
enum { RT_AOV_DIFFUSE = 0, RT_AOV_SPECULAR, RT_AOV_REFLECT, RT_AOV_REFRACT, RT_AOV_EMIT,
       RT_AOV_BACKGROUND, RT_AOV_LIGHTING, RT_AOV_AO, RT_AOV_COUNT,
       // Only when wanted (RtScene::numAov): x = shadow (1 = no light arrives),
       // y, z = velocity in pixels per frame; then the light mixer's images.
       RT_AOV_EXTRA = RT_AOV_COUNT, RT_AOV_GROUPS, RT_AOV_MAX = RT_AOV_GROUPS + RT_MAX_GROUPS };

RT_FUNC void rtAovAdd(RtVec3* aov, int cat, RtVec3 c, RtVec3 litInv)
{
    if (RT_LEVEL >= 2 || !aov) return;
    aov[cat] = aov[cat] + c;
    if (cat == RT_AOV_DIFFUSE) aov[RT_AOV_LIGHTING] = aov[RT_AOV_LIGHTING] + c * litInv;
}

#if RT_LEVEL < 1
// How much of the light that could fall on P does (1 = no shadow): for the
// Shadow element and Matte/Shadow. colour: what Shadow Colours add.
RT_FUNC_TRACE float rtShadowRatio(const RtScene& s, RtVec3 P, RtVec3 N, RtVec3 Ng, int tag, unsigned int& rng, float time,
                                  RtVec3& colour)
{
    float all = 0.0f, lit = 0.0f;
    colour = rtV(0.0f, 0.0f, 0.0f);
    RtVec3 Pofs = P + Ng * s.eps;
    bool tree = s.numLightTree > 0;
    int extra = tree ? 8 : 0, n = tree ? s.numLightDistant + extra : s.numLights;
    float u0 = tree ? rtRand(rng) : 0.0f;
    for (int k = 0; k < n; k++)
    {
        float scale = 1.0f;
        int li = k;
        if (tree && k < s.numLightDistant) li = s.lightDistant[k];
        else if (tree)
        {
            float p;
            li = rtPickLight(s, P, (k - s.numLightDistant + u0) / extra, rng, p);
            scale = 1.0f / (p * extra);
        }
        const RtLight& L = s.lights[li];
        if (rtExcluded(s, L, tag)) continue;
        RtVec3 d; float dist;
        float e = rtLightSample(s, L, P, rtRand(rng), rtRand(rng), d, dist, time);
        float ndl = rtDot(N, d);
        if (e <= 0.0f || ndl <= 0.0f || rtDot(Ng, d) <= 0.0f) continue;
        e *= scale * ndl * fabsf(rtLuminance(L.color));
        all += e;
        float vis = 1.0f, tmax = dist >= RT_INF ? RT_INF : dist - 2.0f * s.eps;
        if (L.shadows && tmax > 0.0f) vis = rtShadow(s, Pofs, d, tmax, time, rtShadowHow(L));
        float dk = L.shDens * (1.0f - vis);
        lit += e * rtMaxf(0.0f, 1.0f - dk);
        colour = colour + L.shColor * (e * dk);
    }
    if (s.giEnabled && s.skyMult > 0.0f)
    {
        RtVec3 d; float pdf = 0.0f, e;
        if (s.envCdfW > 0) { d = rtSkySample(s, rtRand(rng), rtRand(rng), pdf); e = pdf > 0.0f ? rtMaxf(rtDot(N, d), 0.0f) * 0.318309886f / pdf : 0.0f; }
        else { d = rtCosineSample(N, rtRand(rng), rtRand(rng)); e = 1.0f; }
        e *= rtLuminance(rtSkyRadiance(s, d));
        if (e > 0.0f && rtDot(Ng, d) > 0.0f)
        {
            all += e;
            lit += e * rtShadow(s, Pofs, d, RT_INF, time);
        }
    }
    if (all <= 0.0f) return 1.0f;
    colour = colour * (1.0f / all);
    return rtMinf(1.0f, lit / all);
}

// Where a world point is on the screen at a shutter time (false: behind the camera).
RT_FUNC bool rtProject(const RtCamera& c, RtVec3 P, float time, float& sx, float& sy)
{
    RtVec3 r0 = c.row0, r1 = c.row1, r2 = c.row2, tr = c.trans;
    if (c.moving)
    {
        r0 = rtNormalize(r0 + (c.row0b - r0) * time);
        r1 = rtNormalize(r1 + (c.row1b - r1) * time);
        r2 = rtNormalize(r2 + (c.row2b - r2) * time);
        tr = tr + (c.transb - tr) * time;
    }
#if RT_LEVEL < 1
    if (c.pano) return false;
#endif
    RtVec3 p = P - tr;
    float x = rtDot(p, r0), y = rtDot(p, r1), z = rtDot(p, r2);
    if (!c.ortho)
    {
        if (z > -1e-6f) return false;
        x /= z; y /= z;
    }
    sx = c.cx + c.xscale * x; sy = c.cy + c.yscale * y;
    return true;
}

// Velocity element: how far the point seen (hit h at P, or the background in
// direction d) moves on the screen, in pixels per frame.
RT_FUNC_CALL void rtVelocity(const RtScene& s, bool found, const RtHit& h, RtVec3 P, RtVec3 d, float& vx, float& vy)
{
    vx = vy = 0.0f;
    RtVec3 Pw[2]; Pw[0] = Pw[1] = P;
    if (!found) Pw[0] = Pw[1] = s.cam.trans + d * (1e8f * s.eps);
    else if (h.inst >= 0 && (s.instances[h.inst].motion >= 0 || (s.instances[h.inst].deformed && s.deformTris)))
    {
        const RtInstance& I = s.instances[h.inst];
        for (int k = 0; k < 2; k++)
        {
            RtTri tr = s.tris[h.tri];
            if (I.deformed && s.deformTris) tr = rtLerpTri(tr, s.deformTris[h.tri + I.deformOff], (float)k);
            const float *xo, *xw;
            float bo[12], bw[12];
            rtInstanceXform(s, h.inst, (float)k, xo, xw, bo, bw);
            Pw[k] = rtXform(xo, tr.v0 + tr.e1 * h.u + tr.e2 * h.v);
        }
    }
    float x0, y0, x1, y1;
    if (!rtProject(s.cam, Pw[0], 0.0f, x0, y0) || !rtProject(s.cam, Pw[1], 1.0f, x1, y1)) return;
    vx = (x1 - x0) * s.velScale; vy = (y1 - y0) * s.velScale;
}

// Outlines: is an edge within half the line's width of screen point (sx, sy),
// where the camera ray found h (or nothing)? Compares it with eight points
// around: another object, a jump in depth, a crease.
// Returns 0 no line, 1 an outer line, 2 a crease.
RT_FUNC_TRACE int rtInk(const RtScene& s, bool found, const RtHit& h, float sx, float sy, float time, float radius, float crease)
{
    RtVec3 P = rtV(0.0f, 0.0f, 0.0f), N = P, Ns = P;
    int tag = -1, crossed = 0;
    float dist = 0.0f;
    for (int k = 0; k < 9; k++)
    {
        RtHit g = h;
        bool f = found;
        RtVec3 o, d;
        if (k == 0) { rtCameraRay(s.cam, sx, sy, o, d, 0.5f, 0.5f, time); f = rtTrace(s, o, d, RT_INF, false, g, time); }
        else
        {
            float a = 0.785398163f * k, r = radius;
            rtCameraRay(s.cam, sx + r * cosf(a), sy + r * sinf(a), o, d, 0.5f, 0.5f, time);
            f = rtTrace(s, o, d, RT_INF, false, g, time);
        }
        if (k > 0 && f != found) return 1;
        if (!f) { found = false; continue; }
        RtVec3 e1, e2, n0, n1, n2; int ob;
        rtHitGeometry(s, g, e1, e2, n0, n1, n2, ob);
        RtVec3 ng = rtNormalize(rtCross(e1, e2));
        RtVec3 ns = rtNormalize(n0 * (1.0f - g.u - g.v) + n1 * g.u + n2 * g.v);
        int t = RT_TAG(g.inst >= 0 ? s.instances[g.inst].tag : s.shade[g.tri].tag);
        RtVec3 Q = o + d * g.t;
        if (k == 0) { found = true; P = Q; N = ng; Ns = ns; tag = t; dist = g.t; continue; }
        if (t != tag) return 1;
        if (rtDot(Ns, ns) < crease) crossed = 2;
        // A jump: neither point lies near the other's plane.
        float px = (s.cam.ortho ? s.cam.pixelSpread : dist * s.cam.pixelSpread) * 2.0f * radius;
        float jump = rtMinf(fabsf(rtDot(Q - P, N)), fabsf(rtDot(Q - P, ng)));
        if (jump > 4.0f * px) return 1;
    }
    return crossed;
}
#endif

#if RT_LEVEL < 1
// Round corners: near an edge the normal turns towards that of the face beyond
// it. Eight short rays along the surface find those faces, four just below it
// (outer edges), four just above it (inner corners); what counts is the distance
// to the face's plane, so the result has no noise.
RT_FUNC_CALL RtVec3 rtRoundCorner(const RtScene& s, float radius, bool anyMtl, int mat, RtVec3 P, RtVec3 N, RtVec3 Ng, float turn, float time)
{
    RtVec3 T, B, sum = N, last = Ng;
    rtBasis(Ng, T, B);
    float in = rtMaxf(4.0f * s.eps, 0.01f * radius);
    for (int side = 0; side < 2; side++)
        for (int k = 0; k < 4; k++)
        {
            float a = 1.570796327f * (k + turn);
            RtVec3 d = T * cosf(a) + B * sinf(a);
            RtHit g;
            if (!rtTrace(s, P + Ng * (side ? in : -in), d, 1.42f * radius, false, g, time)) continue;
            if (!anyMtl && s.tris[g.tri].material != mat) continue;
            RtVec3 e1, e2, n0, n1, n2; int ob;
            rtHitGeometry(s, g, e1, e2, n0, n1, n2, ob);
            RtVec3 n = rtNormalize(rtCross(e1, e2));
            float c = rtDot(d, n);
            if (side && c > 0.0f) { n = -n; c = -c; }         // (seen from outside: its near side)
            if (!side && c < 0.0f) { n = -n; c = -c; }
            if (rtDot(n, Ng) > 0.97f || rtDot(n, last) > 0.99f) continue;     // the same face, or met already
            float away = g.t * fabsf(c) / radius;
            if (away >= 1.0f) continue;
            sum = sum + n * (1.0f - away);
            last = n;
        }
    return rtNormalize(sum);
}

// Metal flakes: cells of a grid on the object, some of which hold a flake that is
// tilted. true: N becomes the flake's normal.
RT_FUNC_CALL bool rtFlake(const RtScene& s, const RtMatExtra& x, const RtSurface& sf, RtVec3& N)
{
    RtVec3 p = sf.object >= 0 ? rtXform(s.objects[sf.object].w2o, sf.P) : sf.P;
    p = p * (1.0f / rtMaxf(x.flakeSize, 1e-6f));
    int ix = (int)floorf(p.x), iy = (int)floorf(p.y), iz = (int)floorf(p.z);
    unsigned int r = rtMixBits(rtLatticeHash(ix, iy, iz) + 0x51ed270bu);
    if (rtRand(r) >= x.flakes) return false;
    RtVec3 T, B;
    rtBasis(N, T, B);
    float a = 6.28318530718f * rtRand(r), k = x.flakeTilt * sqrtf(rtRand(r));
    N = rtNormalize(N + T * (k * cosf(a)) + B * (k * sinf(a)));
    return true;
}

// Thin film: how much light it reflects, per colour (two surfaces a few hundred
// nanometres apart; each colour averaged over its part of the spectrum).
RT_FUNC_CALL RtVec3 rtThinFilm(const RtScene& s, const RtMatExtra& x, const RtSurface& sf, float ndv)
{
    float nm = x.filmNm;
    if (x.filmVary > 0.0f)
    {
        // Swirls, and thicker at the bottom, as on a real bubble.
        RtVec3 q = sf.N * 2.2f;
        float w = rtPerlin(q + rtV(3.1f, 7.7f, 1.3f) + sf.N * rtPerlin(q * 1.7f)) + 0.5f * rtPerlin(q * 3.1f);
        nm *= rtMaxf(0.05f, 1.0f + x.filmVary * (0.7f * w - 0.6f * sf.N.z));
    }
    float n = x.filmIor, sinT2 = (1.0f - ndv * ndv) / (n * n), cosT = sqrtf(rtMaxf(0.0f, 1.0f - sinT2));
    float rs = (ndv - n * cosT) / (ndv + n * cosT), rp = (n * ndv - cosT) / (n * ndv + cosT);
    float R0 = 0.5f * (rs * rs + rp * rp);
    float path = 4.0f * 3.14159265f * n * nm * cosT, out[3];
    for (int c = 0; c < 3; c++)
    {
        float lam = c == 0 ? 610.0f : (c == 1 ? 545.0f : 455.0f), sum = 0.0f;
        for (int k = -2; k <= 2; k++)
        {
            float si = sinf(0.5f * path / (lam + 14.0f * k)), v = 4.0f * R0 * si * si;
            sum += v / ((1.0f - R0) * (1.0f - R0) + v);
        }
        out[c] = 0.2f * sum;
    }
    return rtV(out[0], out[1], out[2]);
}

// Hair: what a strand along T of colour c does with light from L, seen from V.
// Realistic: three ways of the light (reflected on the outside, straight through,
// reflected inside), as in the published real-time form of Marschner's model
// (Karis 2016). Soft: Kajiya and Kay's shading. Returned per unit of diffuse light.
RT_FUNC float rtHairG(float b, float t) { return expf(-0.5f * t * t / (b * b)) / (2.5066283f * b); }
RT_FUNC RtVec3 rtHairPow(RtVec3 c, float e)
{
    return rtV(powf(rtMaxf(c.x, 1e-4f), e), powf(rtMaxf(c.y, 1e-4f), e), powf(rtMaxf(c.z, 1e-4f), e));
}
RT_FUNC_CALL RtVec3 rtHairShade(int type, RtVec3 T, RtVec3 L, RtVec3 V, RtVec3 c, float rough, RtVec3& shine)
{
    float sl = rtMaxf(-1.0f, rtMinf(1.0f, rtDot(T, L))), sv = rtMaxf(-1.0f, rtMinf(1.0f, rtDot(T, V)));
    float cl = sqrtf(rtMaxf(0.0f, 1.0f - sl * sl)), cv = sqrtf(rtMaxf(0.0f, 1.0f - sv * sv));
    RtVec3 dif = c * (0.65f * cl);
    if (type == 1)
    {
        float e = 2.0f / rtMaxf(rough * rough * rough * rough, 1e-4f);
        float d1 = rtMaxf(0.0f, cl * cv - sl * sv - 0.02f), d2 = rtMaxf(0.0f, cl * cv - sl * sv + 0.02f);
        shine = rtV(1.0f, 1.0f, 1.0f) * (0.25f * powf(rtMinf(d1, 1.0f), rtMinf(e, 400.0f))) + c * (0.35f * powf(rtMinf(d2, 1.0f), rtMinf(0.25f * e, 100.0f)));
        return dif;
    }
    RtVec3 lp = L - T * sl, vp = V - T * sv;
    float cosPhi = rtDot(lp, vp) / sqrtf(rtDot(lp, lp) * rtDot(vp, vp) + 1e-6f);
    float half = sqrtf(rtClamp01(0.5f + 0.5f * cosPhi));
    float cosD = rtMaxf(cosf(0.5f * fabsf(asinf(sv) - asinf(sl))), 0.05f);
    float nn = 1.19f / cosD + 0.36f * cosD, b = rtMaxf(rough * rough, 0.02f), t = sl + sv;
    float vl = rtDot(V, L);
    // R
    float k = 1.0f - sqrtf(rtClamp01(0.5f + 0.5f * vl)), F = 0.0465f + 0.9535f * k * k * k * k * k;
    float R = rtHairG(b * 1.41421356f * rtMaxf(half, 0.05f), t + 0.07f) * 0.25f * half * F;
    // TT
    float a = 1.0f / nn, h = half * (1.0f + a * (0.6f - 0.8f * cosPhi));
    k = 1.0f - cosD * sqrtf(rtClamp01(1.0f - h * h)); F = 0.0465f + 0.9535f * k * k * k * k * k;
    RtVec3 tt = rtHairPow(c, 0.5f * sqrtf(rtMaxf(0.0f, 1.0f - h * a * h * a)) / cosD)
              * (rtHairG(0.5f * b, t - 0.035f) * (1.0f - F) * (1.0f - F) * expf(-3.65f * cosPhi - 3.98f));
    // TRT
    k = 1.0f - 0.5f * cosD; F = 0.0465f + 0.9535f * k * k * k * k * k;
    RtVec3 trt = rtHairPow(c, 0.8f / cosD) * (rtHairG(2.0f * b, t - 0.14f) * (1.0f - F) * (1.0f - F) * F * expf(17.0f * cosPhi - 16.78f));
    shine = (rtV(R, R, R) + tt + trt) * 3.14159265358979f;
    return dif * 0.6f;
}

// Is this triangle a piece of a strand? T: along it, thin: its width. The middle
// one of its edges runs along the strand (the longest is the diagonal of a piece,
// the shortest goes across). The skin under the hair, with the same material, is not one.
RT_FUNC bool rtStrand(const RtSurface& sf, RtVec3& T, float& thin)
{
    RtVec3 e3 = sf.e2 - sf.e1;
    float a = rtLength(sf.e1), b = rtLength(sf.e2), c = rtLength(e3), mid = a;
    T = sf.e1;
    if ((a - b) * (a - c) > 0.0f)
    {
        if ((b - a) * (b - c) <= 0.0f) { T = sf.e2; mid = b; }
        else { T = e3; mid = c; }
    }
    T = rtNormalize(T);
    thin = rtMinf(a, rtMinf(b, c));
    return thin < 0.35f * mid;
}

// Direct light on the materials that treat it in their own way: Ink 'n Paint, car
// paint, rough diffuse, flakes, hair. kd: diffuse colour, N: the surface's
// normal, Nf: the flake's (flake: there is one). Returns the light, highlights in spec.
RT_FUNC_CALL RtVec3 rtExtraLight(const RtScene& s, const RtMatExtra& x, const RtSurface& sf, RtVec3 N, RtVec3 Nf, bool flake, RtVec3 Ng,
                                 RtVec3 V, RtVec3 kd, float rough, bool hair, int tag, unsigned int& rng, float time,
                                 RtVec3& spec, RtVec3* lg, RtVec3 lgW)
{
    RtVec3 col = rtV(0.0f, 0.0f, 0.0f), P = sf.P;
    spec = col;
    float ndv = rtMaxf(rtDot(N, V), 1e-4f), lit = 0.0f, inkSpec = 0.0f;
    RtVec3 T = N;
    float thin = 0.0f;
    if (hair)
    {
        rtStrand(sf, T, thin);
        thin *= 2.5f;
    }
    // Paint shows the edge of the shade sharply, and with it the flat pieces of a
    // round mesh: shadow rays start above those (nothing on flat surfaces).
    const bool ink = (x.flags & RT_X_INK) != 0;
    float lift = 0.0f;
    if (ink)
    {
        float c = rtMinf(rtDot(sf.N, Ng), 1.0f);
        lift = 0.6f * rtMaxf(rtLength(sf.e1), rtLength(sf.e2)) * sqrtf(rtMaxf(0.0f, 1.0f - c * c));
    }
    // Many lights: some of them, each counting for more.
    int n = s.numLights, step = 1, first = 0;
    if (n > 32) { step = (n + 31) / 32; first = (int)(rtRand(rng) * step); }
    for (int li = first; li < n; li += step)
    {
        const RtLight& L = s.lights[li];
        if (rtExcluded(s, L, tag)) continue;
        RtVec3 Ldir; float dist;
        bool soft = L.shape != RT_SHAPE_POINT || L.minDist > 0.0f;
        float att = rtLightSample(s, L, P, soft ? rtRand(rng) : 0.5f, soft ? rtRand(rng) : 0.5f, Ldir, dist, time) * step;
        if (att <= 0.0f) continue;
        float ndl = rtDot(N, Ldir);
        if (!hair && (ndl <= 0.0f || (!ink && rtDot(Ng, Ldir) <= 0.0f))) continue;
        float dark = 0.0f;
        if (L.shadows)
        {
            // (Hair: from outside the strand, which would hide the light behind it.)
            RtVec3 o = hair ? P + Ldir * rtMaxf(thin, 2.0f * s.eps) : P + Ng * (s.eps + lift);
            float tmax = dist >= RT_INF ? RT_INF : dist - 2.0f * s.eps - thin;
            if (tmax > 0.0f)
            {
                float vis = rtShadow(s, o, Ldir, tmax, time, rtShadowHow(L)), d = L.shDens * (1.0f - vis);
                dark = att * d; att *= rtMaxf(0.0f, 1.0f - d);
            }
        }
        if (L.atmos > 0.0f && s.numFogs > 0) att *= rtAtmosShadow(s, L, P, Ldir, dist);
        if (s.cloudCover > 0.0f && L.type == RT_LIGHT_DIRECT && rtDot(Ldir, s.cloudSunDir) > 0.99f) att *= rtCloudShadow(s, P);
        RtVec3 lc = L.color * att + L.shColor * dark;
        if (L.projTex >= 0) lc = lc * rtProjector(s, L, P);
        RtVec3 H = rtNormalize(Ldir + V), c = rtV(0.0f, 0.0f, 0.0f), sp = c;
        float ndh = rtMaxf(rtDot(N, H), 0.0f);
        if (hair)
            c = rtHairShade(x.hair, T, Ldir, V, kd, rough, sp);
        else if (x.flags & RT_X_INK)
        {
            lit += rtMax3(lc) * ndl;
            if (!(L.flags & RT_LF_NOSPECULAR)) inkSpec = rtMaxf(inkSpec, powf(ndh, x.inkSpecExp));
            continue;
        }
        else if (x.flags & RT_X_CAR)
        {
            // (Fitted to mental ray's: probes/mtl_refs.ms, "car".)
            float w = powf(ndl, x.litBias);
            c = (kd * (1.0f - w * w) + x.litCol * (w * powf(ndv, x.edgeBias))) * powf(ndl, x.diffBias);
            sp = x.spec1Col * powf(ndh, x.spec1Exp) + x.spec2Col * powf(ndh, x.spec2Exp);
        }
        else
        {
            c = kd * ndl;
            if (x.diffRough > 0.0f)
            {
                float s2 = x.diffRough * x.diffRough, A = 1.0f - 0.5f * s2 / (s2 + 0.33f), B = 0.45f * s2 / (s2 + 0.09f);
                float q = rtDot(Ldir, V) - ndl * ndv;
                c = c * (A + (q > 0.0f ? B * q / rtMaxf(ndl, ndv) : 0.0f));
            }
        }
        if (flake)
        {
            float fl = rtDot(Nf, Ldir), fv = rtMaxf(rtDot(Nf, V), 1e-3f), fh = rtDot(Nf, H);
            if (fl > 0.0f && fh > 0.0f)
                sp = sp + x.flakeCol * (rtGgxD(fh, x.flakeAlpha * x.flakeAlpha) * rtGgxG(fv, fl, x.flakeAlpha) / (4.0f * fv) * 3.14159265358979f);
        }
        if (L.flags & RT_LF_NODIFFUSE) c = rtV(0.0f, 0.0f, 0.0f);
        if (L.flags & RT_LF_NOSPECULAR) sp = rtV(0.0f, 0.0f, 0.0f);
        c = lc * c; sp = lc * sp;
        col = col + c; spec = spec + sp;
        if (lg && L.group >= 0) lg[L.group] = lg[L.group] + lgW * (c + sp);
    }
    if (x.flags & RT_X_INK)
    {
        // Bands (measured: probes/mtl_refs.ms, "ink"): shade where no light
        // arrives, the last one only facing the light.
        float k = 0.0f;
        const int bands = x.paintLevels;
        if (bands < 2) k = 1.0f;
        else if (lit > 0.004f) k = rtMinf(ceilf(lit * (bands - 1)), (float)(bands - 1)) / (float)(bands - 1);
        RtVec3 shade = (x.flags & RT_X_SHADECOL) ? x.shadeCol : kd * x.shadeAmt;
        col = shade * (1.0f - k) + kd * k;
        if ((x.flags & RT_X_INKSPEC) && inkSpec > 0.5f) { spec = x.inkSpecCol - col; }
    }
    return col;
}
#endif

// Pending ray in the shading loop (a stack replaces recursion, which
// GPUs handle poorly).
// The nesting-priority materials a ray is inside of (material + 1, 0 = free slot).
struct RtInside { short m[3]; };

struct RtRayTask
{
    RtVec3 o, d;
    RtVec3 weight;      // contribution of this ray to the pixel
    float  travelled;   // distance from the camera, for texture filtering
    float  pdfDiffuse;  // > 0: diffuse bounce, with this direction pdf (for MIS);
                        // < 0: glossy bounce, -pdf (MIS with glowing objects only)
    // Small counters as bytes (the stack lives in local memory). Not bit
    // fields: CUDA 8's compiler fails on them here.
    signed char depth;   // reflection/refraction bounces so far (max 17)
    signed char giDepth; // diffuse bounces so far (max 9)
    signed char layers;  // transparency layers so far (max 65)
    signed char primary; // still the camera ray (counts towards alpha)
    signed char cat;     // render element (RT_AOV_*) of this path; -1 = not decided yet
    RtVec3 sigma;       // absorption of the medium the ray travels in (0 = air)
#if RT_LEVEL < 2
    RtVec3 litInv;      // 1 / surface colour at the first hit, for the Lighting element
#endif
#if RT_LEVEL < 1
    int    mtl;         // Blend and others: shade this material at the next hit (-1 = the surface's own)
    signed char chan;    // dispersion: the one colour (0 r, 1 g, 2 b) this path follows; -1 = all
    short  sample;       // sample number in the pixel (low-discrepancy sampling)
    float  sss;         // inside a subsurface object: 1 / mean free path (0 = not)
    RtVec3 sssAlbedo;   // ... and the scattering albedo there
    RtInside inside;    // nested glass and liquids
#endif
};

#define RT_RAY_STACK 12

RT_FUNC void rtInsideClear(RtInside& in) { in.m[0] = in.m[1] = in.m[2] = 0; }
// The material that fills this place: highest priority, leaving out 'skip'; -1 = air.
RT_FUNC_CALL int rtInsideTop(const RtScene& s, const RtInside& in, int skip)
{
    int best = -1, bp = 0;
    for (int i = 0; i < 3; i++)
    {
        int k = in.m[i] - 1;
        if (k >= 0 && k != skip && s.materials[k].priority > bp) { best = k; bp = s.materials[k].priority; }
    }
    return best;
}
RT_FUNC_CALL void rtInsideCross(RtInside& in, int mat, bool entering)
{
    if (mat > 32000) return;
    for (int i = 0; i < 3; i++)
        if (in.m[i] == mat + 1) { if (!entering) in.m[i] = 0; return; }
    if (!entering) return;
    for (int i = 0; i < 3; i++)
        if (in.m[i] == 0) { in.m[i] = (short)(mat + 1); return; }
}


// The camera ray of sample number 'sample'.
RT_FUNC void rtFirstTask(RtRayTask& t, RtVec3 o, RtVec3 d, int sample)
{
    t.o = o; t.d = d; t.weight = rtV(1.0f, 1.0f, 1.0f);
    t.travelled = 0.0f; t.pdfDiffuse = 0.0f;
    t.depth = 0; t.giDepth = 0; t.layers = 0; t.primary = 1; t.cat = -1;
    t.sigma = rtV(0.0f, 0.0f, 0.0f);
#if RT_LEVEL < 2
    t.litInv = t.sigma;
#endif
#if RT_LEVEL < 1
    t.mtl = -1; t.chan = -1; t.sss = 0.0f; t.sssAlbedo = t.sigma;
    t.sample = (short)sample; rtInsideClear(t.inside);
#endif
}

// A ray the path goes on as: from o along d with weight w, reached after
// 'travelled', chosen with density pdf (as pdfDiffuse); the rest as before.
RT_FUNC void rtNextTask(RtRayTask& t, const RtRayTask& task, RtVec3 o, RtVec3 d, RtVec3 w, float travelled,
                        float pdf, int cat, RtVec3 litInv)
{
    t.o = o; t.d = d; t.weight = w;
    t.travelled = travelled; t.pdfDiffuse = pdf;
    t.depth = task.depth; t.giDepth = task.giDepth; t.layers = task.layers;
    t.primary = 0; t.cat = (signed char)cat;
    t.sigma = task.sigma;
#if RT_LEVEL < 2
    t.litInv = litInv;
#endif
#if RT_LEVEL < 1
    t.mtl = -1; t.chan = task.chan; t.sss = 0.0f; t.sssAlbedo = rtV(0.0f, 0.0f, 0.0f);
    t.sample = task.sample; t.inside = task.inside;
#endif
}

// Standard fog: transmittance at camera depth z. Max blends the near and
// far amounts linearly over the Environment Ranges; Exponential gives
// ((1 - far) / (1 - near))^u, at least 0.001 at the far range.
RT_FUNC float rtFogStdT(const RtFog& f, float z)
{
    float u = f.farR > f.nearR ? rtClamp01((z - f.nearR) / (f.farR - f.nearR)) : (z > f.nearR ? 1.0f : 0.0f);
    if (!f.expo) return 1.0f - (f.nearAmt + (f.farAmt - f.nearAmt) * u);
    float r = f.nearAmt < 1.0f ? (1.0f - f.farAmt) / (1.0f - f.nearAmt) : 0.0f;
    return powf(rtMaxf(r, 0.001f), u);
}

// Layered fog density through the layer (u 0 = bottom, 1 = top), averaging
// 1: None flat; Top (1-u)(1+3u), thinning to 0 at the top; Bottom the
// mirror image. rtFogLayerCum is its integral from the bottom.
RT_FUNC float rtFogLayerDens(int falloff, float u)
{
    if (falloff == 0) return (1.0f - u) * (1.0f + 3.0f * u);
    if (falloff == 1) return u * (4.0f - 3.0f * u);
    return 1.0f;
}
RT_FUNC float rtFogLayerCum(int falloff, float u)
{
    if (falloff == 0) return u + u * u - u * u * u;
    if (falloff == 1) { float v = 1.0f - u; return 1.0f - (v + v * v - v * v * v); }
    return u;
}

// Layered fog: transmittance along the world segment a -> b. Max counts the
// level (XY) distance inside the layer: exp(-density x level distance /
// thickness), weighted by the falloff profile.
RT_FUNC float rtFogLayerT(const RtFog& f, RtVec3 a, RtVec3 b)
{
    float th = f.top - f.bottom;
    float dx = b.x - a.x, dy = b.y - a.y;
    float H = sqrtf(dx * dx + dy * dy);
    if (th <= 0.0f || H <= 0.0f) return 1.0f;
    float ua = (a.z - f.bottom) / th, ub = (b.z - f.bottom) / th;
    float amount;
    if (fabsf(ub - ua) * th < 1e-6f * H)
        amount = (ua >= 0.0f && ua <= 1.0f) ? rtFogLayerDens(f.falloff, ua) * H / th : 0.0f;
    else
    {
        float u0 = rtClamp01(rtMinf(ua, ub)), u1 = rtClamp01(rtMaxf(ua, ub));
        amount = (rtFogLayerCum(f.falloff, u1) - rtFogLayerCum(f.falloff, u0)) * H / (fabsf(ub - ua) * th);
    }
    float T = expf(-f.density * amount);
    if (f.hnoise && f.hnAngle > 0.0f)
    {
        // Horizon noise (measured in Scanline all round the horizon, at
        // angles 5 and 15 and sizes 5 and 20; noise pattern not Max's own):
        // the fog's amount (not its depth) fades towards the horizon as k^2,
        // k = elevation / angle, the edge wavering by about 0.03 in k.
        // Phase does not change it.
        float el = atan2f(fabsf(b.z - a.z), H);
        if (el < 1.2f * f.hnAngle)
        {
            float az = atan2f(dy, dx) * 57.2957795f;
            float n = rtNoise4(rtV(az / rtMaxf(f.hnSize, 1e-3f), 0.37f, 0.71f), 0.0f);
            float k = rtClamp01(el / f.hnAngle + 0.1f * n + 0.02f);   // +0.02: our noise averages slightly below 0 here
            T = 1.0f - (1.0f - T) * (k * k);
        }
    }
    return T;
}

// Volume Fog density at world point p: inside the gizmos (softened edges), then
// the noise n (0..1): 2 (n - k) / (1 - k) with k = (1 - uniformity) / 2, not
// limited at the top (up to 2). Formula, noise size and noise strength per type
// fitted to Scanline (probes/vfog_full.ms); the pattern itself is not Max's.
RT_FUNC float rtVolFogDensity(const RtFog& f, RtVec3 p)
{
    float edge = 1.0f;
    if (f.numGizmos > 0)
    {
        float best = 0.0f;
        for (int g = 0; g < f.numGizmos && g < RT_MAX_FOG_GIZMOS; g++)
        {
            const RtFogGizmo& z = f.gizmos[g];
            RtVec3 q = z.r0 * p.x + z.r1 * p.y + z.r2 * p.z + z.t;
            float e;
            if (z.shape == 0) e = 1.0f - rtLength(q) / rtMaxf(z.a, 1e-6f);
            else if (z.shape == 1)
                e = rtMinf(rtMinf(1.0f - fabsf(q.x) / rtMaxf(z.a, 1e-6f), 1.0f - fabsf(q.y) / rtMaxf(z.b, 1e-6f)),
                           rtMinf(q.z, z.c - q.z) / rtMaxf(0.5f * z.c, 1e-6f));
            else
                e = rtMinf(1.0f - sqrtf(q.x * q.x + q.y * q.y) / rtMaxf(z.a, 1e-6f),
                           rtMinf(q.z, z.c - q.z) / rtMaxf(0.5f * z.c, 1e-6f));
            best = rtMaxf(best, e);
        }
        if (best <= 0.0f) return 0.0f;
        edge = f.soften > 0.0f ? rtClamp01(best / f.soften) : 1.0f;
    }
    // Phase does not churn the noise in Scanline (measured); it only moves
    // the fog with the wind, in world units (f.wind = direction x strength
    // x phase).
    RtVec3 q = (p + f.wind) * (1.0f / rtMaxf(f.size, 1e-6f));
    float n = rtNoiseValue(q, f.noiseType, f.levels, 0.0f, f.low, f.high, f.noiseType == 2 ? 1.36f : 0.67f);
    if (f.invert) n = 1.0f - n;
    float k = 0.5f * (1.0f - f.uniformity);
    if (k >= 0.999f) return 0.0f;
    return edge * rtMaxf(0.0f, 2.0f * (n - k) / (1.0f - k));
}

// Volume Fog transmittance along a -> b: Max steps through the segment and
// adds Density/1000 x step at each step (linear: 1 - sum; exponential:
// exp(-sum)), at most maxSteps steps.
RT_FUNC float rtVolFogT(const RtFog& f, RtVec3 a, RtVec3 b)
{
    if (f.numGizmos > 0)
    {
        // With gizmos Max steps only through them: clip a -> b to the span
        // of the gizmos' boxes (in gizmo space the segment stays a line
        // with the same parameter).
        float u0 = 1.0f, u1 = 0.0f;
        for (int g = 0; g < f.numGizmos && g < RT_MAX_FOG_GIZMOS; g++)
        {
            const RtFogGizmo& z = f.gizmos[g];
            RtVec3 qa = z.r0 * a.x + z.r1 * a.y + z.r2 * a.z + z.t;
            RtVec3 qb = z.r0 * b.x + z.r1 * b.y + z.r2 * b.z + z.t;
            RtVec3 lo = z.shape == 0 ? rtV(-z.a, -z.a, -z.a) : rtV(-z.a, z.shape == 1 ? -z.b : -z.a, 0.0f);
            RtVec3 hi = z.shape == 0 ? rtV(z.a, z.a, z.a) : rtV(z.a, z.shape == 1 ? z.b : z.a, z.c);
            float t0 = 0.0f, t1 = 1.0f;
            float pa[3] = { qa.x, qa.y, qa.z }, pd[3] = { qb.x - qa.x, qb.y - qa.y, qb.z - qa.z };
            float l[3] = { lo.x, lo.y, lo.z }, h[3] = { hi.x, hi.y, hi.z };
            for (int k = 0; k < 3 && t0 <= t1; k++)
            {
                if (fabsf(pd[k]) < 1e-12f) { if (pa[k] < l[k] || pa[k] > h[k]) t1 = -1.0f; continue; }
                float ta = (l[k] - pa[k]) / pd[k], tb = (h[k] - pa[k]) / pd[k];
                t0 = rtMaxf(t0, rtMinf(ta, tb)); t1 = rtMinf(t1, rtMaxf(ta, tb));
            }
            if (t0 <= t1) { u0 = rtMinf(u0, t0); u1 = rtMaxf(u1, t1); }
        }
        if (u0 >= u1) return 1.0f;
        RtVec3 d0 = b - a;
        b = a + d0 * u1;
        a = a + d0 * u0;
    }
    RtVec3 d = b - a;
    float len = rtLength(d);
    // The whole way counts, whatever the step (measured), up to Max Steps of them.
    float step = rtMaxf(f.step, 1e-3f), way = rtMinf(len, step * (float)f.maxSteps);
    if (way <= 0.0f) return 1.0f;
    int n = (int)ceilf(way / step - 1e-3f);
    if (n < 8) n = 8;                // (enough to meet the soft edges of a thin gizmo)
    step = way / (float)n;
    RtVec3 dir = d * (1.0f / len);
    float amount = 0.0f;
    for (int k = 0; k < n; k++)
    {
        amount += f.density * step * rtVolFogDensity(f, a + dir * (step * ((float)k + 0.5f)));
        if (!f.expo && amount >= 1.0f) return 0.0f;
    }
    return f.expo ? expf(-amount) : rtMaxf(0.0f, 1.0f - amount);
}

// Atmosphere Shadows (Scanline): the light reaching P is dimmed by the
// Volume Fogs and fires between P and the light, by the light's atmospheric opacity.
// Directional lights: as far as the fog steps (measured: Scanline blocks
// the sun even in thin fog). Max ignores Color Amount for Volume Fog.
RT_FUNC RtVec3 rtFireGlow(const RtFog& f, RtVec3 o, RtVec3 d, float len, float jitter);
RT_FUNC_CALL float rtAtmosShadow(const RtScene& s, const RtLight& L, RtVec3 P, RtVec3 Ldir, float dist)
{
    float d = dist < RT_INF ? dist : 1e6f;
    float T = 1.0f;
    for (int i = 0; i < s.numFogs; i++)
        if (s.fogs[i].type == RT_FOG_VOLUME) T *= rtVolFogT(s.fogs[i], P, P + Ldir * d);
        else if (s.fogs[i].type == RT_FOG_FIRE) T *= 1.0f - rtMax3(rtFireGlow(s.fogs[i], P, Ldir, d, 0.5f));   // fire shades too (Scanline)
    return 1.0f - L.atmos * (1.0f - T);
}

// Max's Fog on one ray segment, task.o -> b (miss: the ray goes on to the
// background): adds the fog colour to result and scales weight. Camera,
// reflection and refraction rays only, not after a diffuse bounce, as in
// Scanline. Standard fog goes by camera depth on camera rays (behind a
// transparent surface: the part beyond it) and by length on reflected
// and refracted rays.
// Fog colour and opacity from the fog's maps (Max evaluates them per pixel:
// screen-mapped maps by the pixel, others by the ray's direction).
RT_FUNC void rtFogMaps(const RtScene& s, const RtFog& f, RtVec3 d, float sx, float sy, RtVec3& col, float& opac)
{
    col = f.color;
    opac = 1.0f;
    if (f.colorTex < 0 && f.opacTex < 0) return;
    float u, v;
    if (f.mapScreen)
    {
        u = (s.cam.winX0 + sx * s.cam.winInv) / rtMaxf(f.mapW, 1.0f);
        v = 1.0f - (s.cam.winY0 + sy * s.cam.winInv) / rtMaxf(f.mapH, 1.0f);
    }
    else
        rtDirToLatLong(d, u, v);
    RtVec3 c; float a;
    if (f.colorTex >= 0 && rtSampleTexture(s, f.colorTex, u, v, 0.0f, c, a)) col = c;
    if (f.opacTex >= 0 && rtSampleTexture(s, f.opacTex, u, v, 0.0f, c, a)) opac = (c.x + c.y + c.z) * (1.0f / 3.0f);
}

// Volume Light (measured in Scanline): along the ray the glow adds up
// 0.002 x Density x the light reaching each point (colour, cone, decay,
// far attenuation scaled by Atten Start / End, Shadow Map shadows) per
// unit, times the noise if on ((1 - amount) + amount x noise, the noise as
// Volume Fog's); Min Light adds that share of the light everywhere along
// the ray. Exponential: 1 - exp(-glow). Then times the fog colour and
// capped at Max Light per channel.
//
// rtVlClip: the stretch of o + t d (0..len) inside the light's beam and its
// far attenuation range. Convex, so: breakpoints, then test midpoints.
RT_FUNC bool rtVlClip(const RtLight& L, RtVec3 o, RtVec3 d, float len, float& t0, float& t1)
{
    float ts[8]; int n = 0;
    ts[n++] = 0.0f; ts[n++] = len;
    RtVec3 v = o - L.pos;
    bool cone = L.type == RT_LIGHT_SPOT && !L.overshoot;
    bool beam = L.type == RT_LIGHT_DIRECT && !L.overshoot;
    bool farOn = L.useFarAtten && L.type != RT_LIGHT_DIRECT;
    if (cone)
    {
        float c2 = L.fall * L.fall, dd = rtDot(d, L.dir), vd = rtDot(v, L.dir);
        float A = dd * dd - c2, B = 2.0f * (dd * vd - c2 * rtDot(d, v)), C = vd * vd - c2 * rtDot(v, v);
        if (fabsf(A) > 1e-12f)
        {
            float disc = B * B - 4.0f * A * C;
            if (disc >= 0.0f) { float q = sqrtf(disc); ts[n++] = (-B - q) / (2.0f * A); ts[n++] = (-B + q) / (2.0f * A); }
        }
        else if (fabsf(B) > 1e-12f) ts[n++] = -C / B;
    }
    else if (beam)
    {
        RtVec3 vp = v - L.dir * rtDot(v, L.dir), dp = d - L.dir * rtDot(d, L.dir);
        float A = rtDot(dp, dp), B = 2.0f * rtDot(vp, dp), C = rtDot(vp, vp) - L.fall * L.fall;
        if (A > 1e-12f)
        {
            float disc = B * B - 4.0f * A * C;
            if (disc >= 0.0f) { float q = sqrtf(disc); ts[n++] = (-B - q) / (2.0f * A); ts[n++] = (-B + q) / (2.0f * A); }
        }
        float dd = rtDot(d, L.dir);
        if (fabsf(dd) > 1e-12f) ts[n++] = -rtDot(v, L.dir) / dd;   // the plane of the light
    }
    if (farOn)
    {
        float R = L.farEnd;
        float B = 2.0f * rtDot(v, d), C = rtDot(v, v) - R * R;
        float disc = B * B - 4.0f * C;
        if (disc < 0.0f) return false;
        float q = sqrtf(disc);
        ts[n++] = 0.5f * (-B - q); ts[n++] = 0.5f * (-B + q);
    }
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && ts[b] < ts[b - 1]; b--) { float x = ts[b]; ts[b] = ts[b - 1]; ts[b - 1] = x; }
    t0 = len; t1 = 0.0f;
    for (int a = 0; a + 1 < n; a++)
    {
        float lo = rtMaxf(ts[a], 0.0f), hi = rtMinf(ts[a + 1], len);
        if (hi <= lo) continue;
        RtVec3 p = o + d * (0.5f * (lo + hi)) - L.pos;
        bool in = true;
        if (cone)
        {
            float pl = rtLength(p);
            in = pl > 0.0f && rtDot(p, L.dir) >= L.fall * pl;
        }
        else if (beam)
        {
            float ax = rtDot(p, L.dir);
            in = ax >= 0.0f && rtLength(p - L.dir * ax) <= L.fall;
        }
        if (in && farOn) in = rtLength(p) <= L.farEnd;
        if (in) { t0 = rtMinf(t0, lo); t1 = rtMaxf(t1, hi); }
    }
    return t1 > t0;
}

RT_FUNC RtVec3 rtVolLightGlow(const RtScene& s, const RtFog& f, RtVec3 o, RtVec3 d, float len, float jitter)
{
    RtVec3 g = rtV(0.0f, 0.0f, 0.0f);
    RtFog nf = f;
    nf.numGizmos = 0;
    for (int k = 0; k < f.vlNum && k < RT_MAX_VLIGHTS; k++)
    {
        int li = f.vlLight[k];
        if (li < 0 || li >= s.numLights) continue;
        RtLight L = s.lights[li];
        if (L.useFarAtten) { L.farStart *= f.attenStart; L.farEnd *= f.attenEnd; }
        if (f.minLight > 0.0f) g = g + L.color * (f.minLight * len);
        float t0, t1;
        if (!rtVlClip(L, o, d, len, t0, t1)) continue;
        bool shadow = L.shadows && L.volShadow;
        const int n = shadow ? 32 : 48;
        float dt = (t1 - t0) / (float)n;
        float sum = 0.0f;
        for (int i = 0; i < n; i++)
        {
            RtVec3 p = o + d * (t0 + dt * ((float)i + jitter));
            RtVec3 Ldir; float dist;
            float a = rtLightSample(s, L, p, 0.5f, 0.5f, Ldir, dist);
            if (a <= 0.0f) continue;
            if (f.noiseOn) a *= (1.0f - f.noiseAmount) + f.noiseAmount * rtVolFogDensity(nf, p);
            if (shadow) a *= rtShadow(s, p, Ldir, dist < RT_INF ? dist - 2.0f * s.eps : RT_INF, 0.5f);
            sum += a;
        }
        g = g + L.color * (sum * dt);
    }
    g = g * (0.002f * f.density);
    if (f.expo) g = rtV(1.0f - expf(-g.x), 1.0f - expf(-g.y), 1.0f - expf(-g.z));
    g = g * f.color;
    return rtV(rtMinf(g.x, f.maxLight), rtMinf(g.y, f.maxLight), rtMinf(g.z, f.maxLight));
}

// Fire Effect (look measured in Scanline, flame pattern our own): inside the
// gizmos a fire value v = clamp((edge - r) A + (n - 0.5) B), r the distance
// from the gizmo's centre (1 at its surface), edge = e0 + 0.4 Regularity, n
// turbulence of Flame Size (stretched along the gizmo's height by Stretch,
// Flame Detail octaves, drifting up with Phase). Each unit adds
// Density (cin v^2 Inner + cout v Outer); the colour is 1 - exp(-sum).
// Fitted: tendril A 4.5, B 1.5, e0 0.60, cin 0.0007, cout 0.00253;
// fireball A 3, B 1.25, e0 0.65, cin 0.00268, cout 0.00467.
RT_FUNC RtVec3 rtFireGlow(const RtFog& f, RtVec3 o, RtVec3 d, float len, float jitter)
{
    // The stretch of the ray inside the gizmos' boxes.
    float u0 = len, u1 = 0.0f;
    for (int g = 0; g < f.numGizmos && g < RT_MAX_FOG_GIZMOS; g++)
    {
        const RtFogGizmo& z = f.gizmos[g];
        RtVec3 qa = z.r0 * o.x + z.r1 * o.y + z.r2 * o.z + z.t;
        RtVec3 qd = z.r0 * d.x + z.r1 * d.y + z.r2 * d.z;
        RtVec3 lo = z.shape == 0 ? rtV(-z.a, -z.a, -z.a) : rtV(-z.a, z.shape == 1 ? -z.b : -z.a, 0.0f);
        RtVec3 hi = z.shape == 0 ? rtV(z.a, z.a, z.a) : rtV(z.a, z.shape == 1 ? z.b : z.a, z.c);
        float t0 = 0.0f, t1 = len;
        float pa[3] = { qa.x, qa.y, qa.z }, pd[3] = { qd.x, qd.y, qd.z };
        float l[3] = { lo.x, lo.y, lo.z }, h[3] = { hi.x, hi.y, hi.z };
        for (int k = 0; k < 3 && t0 <= t1; k++)
        {
            if (fabsf(pd[k]) < 1e-12f) { if (pa[k] < l[k] || pa[k] > h[k]) t1 = -1.0f; continue; }
            float ta = (l[k] - pa[k]) / pd[k], tb = (h[k] - pa[k]) / pd[k];
            t0 = rtMaxf(t0, rtMinf(ta, tb)); t1 = rtMinf(t1, rtMaxf(ta, tb));
        }
        if (t0 <= t1) { u0 = rtMinf(u0, t0); u1 = rtMaxf(u1, t1); }
    }
    if (u1 <= u0) return rtV(0.0f, 0.0f, 0.0f);
    bool ball = f.flameType == 1;
    float A = ball ? 3.0f : 4.5f;
    float B = ball ? 1.25f : 1.5f;
    float edge = (ball ? 0.65f : 0.60f) + 0.4f * f.uniformity;
    float cin = ball ? 0.00268f : 0.0007f, cout = ball ? 0.00467f : 0.00253f;
    float dens = f.density;
    RtVec3 inner = f.color, outer = f.outerCol;
    // Explosion: grows over phase 0..100, burns to 200, then fades by 300;
    // with Smoke on it turns to smoke filling the gizmo, a soft grey of the
    // smoke colour (Scanline at phase 250: 0.14 grey at the centre, fading out).
    if (f.explosion)
    {
        float ph = f.phase;
        if (ph < 100.0f) edge *= rtMaxf(ph, 0.0f) / 100.0f;
        else if (ph > 200.0f)
        {
            float k = rtClamp01((ph - 200.0f) / 100.0f);
            if (f.smokeOn)
            {
                float m = rtClamp01((ph - 200.0f) / 20.0f);
                inner = inner + (f.smokeCol * 0.31f - inner) * m;
                outer = outer + (f.smokeCol * 0.31f - outer) * m;
                edge = edge + (1.15f - edge) * m;
                B = 0.5f;
            }
            dens *= 1.0f - k;
        }
    }
    const int n = 48;
    float dt = (u1 - u0) / (float)n;
    RtVec3 sum = rtV(0.0f, 0.0f, 0.0f);
    float inv = (ball ? 1.0f : 2.0f) / f.size;   // tendrils: finer flames (Scanline's detail; same fit)
    for (int i = 0; i < n; i++)
    {
        RtVec3 p = o + d * (u0 + dt * ((float)i + jitter));
        float best = 1e9f; RtVec3 bq = rtV(0.0f, 0.0f, 0.0f);
        for (int g = 0; g < f.numGizmos && g < RT_MAX_FOG_GIZMOS; g++)
        {
            const RtFogGizmo& z = f.gizmos[g];
            RtVec3 q = z.r0 * p.x + z.r1 * p.y + z.r2 * p.z + z.t;
            float r;
            if (z.shape == 0) r = rtLength(q) / rtMaxf(z.a, 1e-6f);
            else
            {
                // Box and cylinder: distance from the centre with each axis
                // scaled to the gizmo's half-size; Scanline's box fire is
                // smaller than a sphere's of the same size (x 1.3), its
                // cylinder fire the same (measured).
                float hz = 0.5f * z.c;
                float rz = (q.z - hz) / rtMaxf(hz, 1e-6f);
                float rx = q.x / rtMaxf(z.a, 1e-6f), ry = q.y / rtMaxf(z.shape == 1 ? z.b : z.a, 1e-6f);
                r = sqrtf(rx * rx + ry * ry + rz * rz) * (z.shape == 1 ? 1.3f : 1.0f);
                q.z -= hz;
            }
            if (r < best) { best = r; bq = q; }
        }
        if (best >= 1.0f) continue;
        RtVec3 nq = rtV(bq.x * inv, bq.y * inv, (bq.z / f.stretch - f.drift * f.phase * 0.01f) * inv);
        float nz = rtOctaves(nq + rtV(11.0f, 7.0f, 3.0f), rtMaxf(f.levels, 1.0f), f.phase * 0.01f, true);
        float v = rtClamp01((edge - best) * A + (nz - 0.5f) * B);
        if (v <= 0.0f) continue;
        sum = sum + (inner * (cin * v * v) + outer * (cout * v)) * (dens * dt);
    }
    return rtV(1.0f - expf(-sum.x), 1.0f - expf(-sum.y), 1.0f - expf(-sum.z));
}

RT_FUNC void rtFogSegment(const RtScene& s, const RtRayTask& task, RtVec3 b, bool miss,
                          RtVec3& result, RtVec3& weight, float sx, float sy)
{
    if (RT_LEVEL >= 2 || s.numFogs == 0 || task.giDepth > 0) return;
    RtVec3 fwd = rtNormalize(-s.cam.row2);
    float zA = rtDot(task.o - s.cam.trans, fwd);
    float zB = miss ? 1e30f : rtDot(b - s.cam.trans, fwd);
    float len = miss ? 1e30f : rtLength(b - task.o);
    RtVec3 add = rtV(0.0f, 0.0f, 0.0f);
    RtVec3 trans = rtV(1.0f, 1.0f, 1.0f);
    for (int i = s.numFogs - 1; i >= 0; i--)      // the last effect lies on top
    {
        const RtFog& f = s.fogs[i];
        if (f.type == RT_FOG_VLIGHT || f.type == RT_FOG_FIRE)
        {
            // Blends over what lies behind (measured): Volume Light per
            // channel, c (1 - glow) + glow; Fire Effect covers it by its
            // brightest channel, c (1 - max) + fire.
            unsigned int h = ((unsigned int)(sx * 7919.0f) * 2654435761u) ^ ((unsigned int)(sy * 104729.0f) * 2246822519u);
            float jitter = (float)(h >> 8) * (1.0f / 16777216.0f);
            RtVec3 g = f.type == RT_FOG_FIRE ? rtFireGlow(f, task.o, task.d, miss ? 1e6f : len, jitter)
                                             : rtVolLightGlow(s, f, task.o, task.d, miss ? 1e5f : len, jitter);
            add = add + g * trans;
            if (f.type == RT_FOG_FIRE) trans = trans * (1.0f - rtMax3(g));
            else trans = trans * rtV(1.0f - g.x, 1.0f - g.y, 1.0f - g.z);
            continue;
        }
        if (miss && !f.fogBG && task.primary) continue;   // Fog Background: camera rays only (Scanline fogs reflected sky)
        float T;
        if (f.type == RT_FOG_VOLUME)
        {
            // Max fogs the background fully (exponential: 1 - 1/e) when the
            // fog fills the scene (no gizmos).
            if (miss && f.numGizmos == 0) T = f.expo ? 0.36787944f : 0.0f;
            else T = rtVolFogT(f, task.o, miss ? task.o + task.d * 1e6f : b);   // clipped to the gizmos
        }
        else if (f.type == RT_FOG_STANDARD)
        {
            if (task.primary)
            {
                T = rtFogStdT(f, zB);
                if (task.layers > 0)
                {
                    float t0 = rtFogStdT(f, zA);
                    T = t0 > 1e-6f ? T / t0 : 1.0f;
                }
            }
            else
                T = rtFogStdT(f, len);
        }
        else
            T = rtFogLayerT(f, task.o, miss ? task.o + task.d * 1e7f : b);
        RtVec3 fc; float op;
        rtFogMaps(s, f, task.d, sx, sy, fc, op);
        // The opacity map scales the fog: standard fog's amount, layered
        // fog's density (as measured in Scanline).
        if (op < 1.0f) T = f.type == RT_FOG_LAYERED ? powf(rtMaxf(T, 0.0f), op) : 1.0f - (1.0f - T) * op;
        add = add + fc * trans * (1.0f - T);
        trans = trans * T;
    }
    result = result + weight * add;
    weight = weight * trans;
}

// Power heuristic for combining sky sampling and diffuse bounces.
RT_FUNC float rtMis(float a, float b) { float a2 = a * a; return a2 / rtMaxf(a2 + b * b, 1e-20f); }

// Shade one camera ray. (sx, sy) is the screen position, used for
// screen-mapped backgrounds; seed makes this sample's random numbers.
// Returns rgb in out, coverage in alpha.
// Caustics: the grid cell of a point, and its slot in the hash table.
RT_FUNC unsigned int rtPhotonHash(int x, int y, int z, int table)
{
    unsigned int h = (unsigned int)x * 73856093u ^ (unsigned int)y * 19349663u ^ (unsigned int)z * 83492791u;
    return h & (unsigned int)(table - 1);
}

// The light the caustic photons bring to P (on a surface with geometric
// normal Ng): photons within photonRadius, close to the surface's plane,
// weighted by a smooth (Epanechnikov) kernel. Same units as the direct
// light's colour x attenuation x N.L, so a diffuse surface adds kd x this.
RT_FUNC RtVec3 rtCausticLight(const RtScene& s, RtVec3 P, RtVec3 Ng)
{
    RtVec3 E = rtV(0.0f, 0.0f, 0.0f);
    if (RT_LEVEL >= 2 || s.numPhotons <= 0) return E;
    float r = s.photonRadius, r2 = r * r, inv = 1.0f / r;
    int cx = (int)floorf(P.x * inv), cy = (int)floorf(P.y * inv), cz = (int)floorf(P.z * inv);
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
            {
                int x = cx + dx, y = cy + dy, z = cz + dz;
                unsigned int h = rtPhotonHash(x, y, z, s.photonTable);
                for (int i = s.photonCells[h]; i < s.photonCells[h + 1]; i++)
                {
                    const RtPhoton& ph = s.photons[i];
                    // Another cell that shares this slot: skip (it has its own turn).
                    if ((int)floorf(ph.P.x * inv) != x || (int)floorf(ph.P.y * inv) != y || (int)floorf(ph.P.z * inv) != z)
                        continue;
                    RtVec3 d = ph.P - P;
                    float d2 = rtDot(d, d);
                    if (d2 >= r2 || fabsf(rtDot(d, Ng)) > 0.25f * r) continue;
                    E = E + ph.power * (1.0f - d2 / r2);
                }
            }
    return E * (2.0f / (3.14159265f * r2));
}

// Follows one caustic photon from o along d through mirrors and glass
// (Raytrace reflection / refraction, smooth GPU PBR metal and glass,
// absorption inside), until it is taken in by a diffuse surface after at
// least one of them: then returns true with that point P, the throughput
// thr (what the path lets through, already divided by the choices' odds)
// and the length of the whole path. Opacity is passed through as in
// shading.
RT_FUNC bool rtTracePhoton(const RtScene& s, RtVec3 o, RtVec3 d, unsigned int& rng, RtVec3& P, RtVec3& thr,
                           float& pathLen)
{
    thr = rtV(1.0f, 1.0f, 1.0f);
    pathLen = 0.0f;
    RtVec3 sigma = rtV(0.0f, 0.0f, 0.0f);
    int spec = 0;
    for (int depth = 0; depth < 24; depth++)
    {
        RtHit h;
        if (!rtTrace(s, o, d, RT_INF, false, h, 0.5f)) return false;
        pathLen += h.t;
        if (sigma.x > 0.0f || sigma.y > 0.0f || sigma.z > 0.0f)
            thr = thr * rtV(expf(-sigma.x * h.t), expf(-sigma.y * h.t), expf(-sigma.z * h.t));
        RtVec3 e1, e2, n0, n1, n2;
        int obj;
        rtHitGeometry(s, h, e1, e2, n0, n1, n2, obj);
        P = o + d * h.t;
        RtVec3 Ngeo = rtNormalize(rtCross(e1, e2));
        bool entering = rtDot(d, Ngeo) < 0.0f;
        RtVec3 Ng = entering ? Ngeo : -Ngeo;
        float w = 1.0f - h.u - h.v;
        RtVec3 N = rtNormalize(n0 * w + n1 * h.u + n2 * h.v);
        if (rtDot(N, Ngeo) < 0.0f) N = -N;
        if (!entering) N = -N;
        RtSurface sf;
        rtMakeSurface(s, h, d, Ng, 0.0f, sf);
        sf.P = P; sf.N = N; sf.V = -d;
        const RtMaterial& m = s.materials[s.tris[h.tri].material];
        float a = rtOpacity(s, m, sf);
        if (a < 1.0f && rtRand(rng) >= a) { o = P - Ng * s.eps; continue; }
        RtVec3 V = -d;
        float ndv = rtMaxf(rtDot(N, V), 1e-4f);
        RtBsdf b;
        rtMakeBsdf(s, m, sf, rtDiffuseColor(s, m, sf), rtSpecLevel(s, m, sf), ndv, b);
        float refl = rtClamp01(m.reflectAmt), refr = rtClamp01(m.refractAmt);
        RtVec3 wRefl = rtV(refl, refl, refl), wRefr = rtV(refr, refr, refr);
        if (m.model == RT_MODEL_STANDARD) wRefl = wRefl * m.specular;
        if (b.pbr && b.alpha < 0.05f)
        {
            wRefl = wRefl + rtSpecF(b, ndv);
            if (b.trans > 0.0f && b.alphaT < 0.05f) wRefr = wRefr + b.transTint * b.trans;
        }
        // Taken in here (only after glass or a mirror: direct light is the
        // shadow rays' job), reflected or refracted - picked by weight.
        float qD = spec > 0 ? rtMax3(b.kd) * (1.0f - refr) : 0.0f;
        float qR = rtMax3(wRefl), qT = rtMax3(wRefr);
        float Q = qD + qR + qT;
        if (Q <= 0.0f) return false;
        float S = Q > 1.0f ? Q : 1.0f;
        float u = rtRand(rng) * S;
        if (u < qD)
        {
            thr = thr * (S / qD);
            return true;
        }
        u -= qD;
        bool reflect = u < qR;
        if (!reflect && u >= qR + qT) return false;      // absorbed
        if (reflect) thr = thr * wRefl * (S / qR);
        else thr = thr * wRefr * (S / qT);
        RtVec3 R = d - N * (2.0f * rtDot(d, N));
        if (rtDot(R, Ng) < 0.0f) R = rtNormalize(R - Ng * (2.0f * rtDot(R, Ng)));
        if (!reflect)
        {
            float eta = entering ? 1.0f / rtMaxf(m.ior, 1e-3f) : rtMaxf(m.ior, 1e-3f);
            float cosi = -rtDot(N, d);
            float k = 1.0f - eta * eta * (1.0f - cosi * cosi);
            if (k >= 0.0f)
            {
                d = rtNormalize(d * eta + N * (eta * cosi - sqrtf(k)));
                o = P - Ng * s.eps;
                if (rtHasAbsorb(m)) sigma = entering ? rtAbsorbSigma(m) : rtV(0.0f, 0.0f, 0.0f);
                spec++;
                continue;
            }
            // total internal reflection
        }
        d = R;
        o = P + Ng * s.eps;
        spec++;
    }
    return false;
}

// The ray stack of rtShadeRay: where a shaded ray puts the rays it goes on
// as (the GPU's wavefront mode has its own, a queue in GPU memory).
struct RtStackSink
{
    RtRayTask* st;
    int        sp;
    RT_FUNC bool Room() const { return sp < RT_RAY_STACK; }
    RT_FUNC RtRayTask& Push() { return st[sp++]; }
};

// Procedural clouds (cumulus): density per metre at p (metres), a noise field
// between cloudBase and cloudTop - flat below, billowing above. detail: also
// the small billows (left out for the light through the cloud).
RT_FUNC float rtCloudDensity(const RtScene& s, RtVec3 p, bool detail)
{
    float h = (p.z - s.cloudBase) / (s.cloudTop - s.cloudBase);
    if (h <= 0.0f || h >= 1.0f) return 0.0f;
    RtVec3 q = (p + s.cloudOffset) * (1.0f / s.cloudSize);
    float n = rtPerlin(q) + 0.5f * rtPerlin(q * 2.03f + rtV(17.1f, 3.7f, 9.2f));
    // Wide puffs at the bottom, fewer of them reach the top.
    float need = 1.0f - 2.0f * s.cloudCover;                    // -1 all cloud .. 1 clear
    float v = 1.3f * n + 0.15f - need * 0.75f - 0.9f * h * h;
    v *= rtSmoothstep(0.0f, 0.12f, h);
    if (v <= 0.0f) return 0.0f;
    if (detail)
    {
        // (Not |noise|: its zero lines left smooth bright arcs on the rims.)
        v -= 0.10f * (1.0f + rtPerlin(q * 5.3f)) + 0.08f * (1.0f + rtPerlin(q * 11.7f + rtV(3.1f, 8.7f, 5.3f)))
           + 0.05f * (1.0f + rtPerlin(q * 24.1f));
        if (v <= 0.0f) return 0.0f;
    }
    return s.cloudDensity * rtMinf(v * 3.0f, 1.0f);
}

// Light from the clouds along a ray that reaches the sky; through: how much
// of the sky behind them is seen. Sunlight is scattered with a cheap stand-in
// for multiple scattering (Wrenninge's octaves: each one dimmer, less
// absorbed and more even), and the sky lights the clouds from all around.
RT_FUNC_CALL RtVec3 rtClouds(const RtScene& s, RtVec3 o, RtVec3 d, unsigned int& rng, float& through)
{
    const int kSteps = 32, kSunSteps = 5;
    through = 1.0f;
    RtVec3 L = rtV(0.0f, 0.0f, 0.0f);
    RtVec3 p0 = o * s.cloudMetres;
    float dz = fabsf(d.z) < 1e-5f ? (d.z < 0.0f ? -1e-5f : 1e-5f) : d.z;
    float ta = (s.cloudBase - p0.z) / dz, tb = (s.cloudTop - p0.z) / dz;
    float t0 = rtMaxf(rtMinf(ta, tb), 0.0f), t1 = rtMaxf(ta, tb);
    if (t1 <= t0) return L;
    float fade = expf(-t0 / 25000.0f);                 // far clouds melt into the horizon
    if (fade < 0.02f) return L;
    t1 = rtMinf(t1, t0 + 6.0f * (s.cloudTop - s.cloudBase));
    float dt = (t1 - t0) / kSteps, T = 1.0f;
    float cosS = rtDot(d, s.cloudSunDir);
    bool sun = rtMax3(s.cloudSunCol) > 0.0f && s.cloudSunDir.z > -0.05f;
    RtVec3 sky = rtSkyRadiance(s, rtV(0.0f, 0.0f, 1.0f));
    if (s.envMode != RT_ENV_LATLONG && s.envMode != RT_ENV_SKYLIGHT) sky = s.background;
    float phase[3], g = 0.75f;
    for (int k = 0; k < 3; k++)
    {
        phase[k] = 0.75f * rtHgPhase(cosS, g) + 0.25f * rtHgPhase(cosS, -0.25f * g);
        g *= 0.5f;
    }
    float t = t0 + dt * rtRand(rng);
    for (int i = 0; i < kSteps && T > 0.01f; i++, t += dt)
    {
        RtVec3 p = p0 + d * t;
        float sig = rtCloudDensity(s, p, true);
        if (sig <= 0.0f) continue;
        RtVec3 S = sky * (0.35f + 0.65f * rtClamp01((p.z - s.cloudBase) / (s.cloudTop - s.cloudBase)));
        if (sun)
        {
            float tau = 0.0f, st = 0.05f * (s.cloudTop - s.cloudBase), at = 0.5f * st;
            for (int k = 0; k < kSunSteps; k++)
            {
                tau += rtCloudDensity(s, p + s.cloudSunDir * at, false) * st;
                at += 0.5f * st; st *= 1.7f; at += 0.5f * st;
            }
            float a = 1.0f, e = 1.0f, sum = 0.0f;
            for (int k = 0; k < 3; k++) { sum += a * phase[k] * expf(-e * tau); a *= 0.75f; e *= 0.3f; }
            S = S + s.cloudSunCol * (sum * 3.14159265f);        // Max lights: irradiance = pi x colour
        }
        float st = expf(-sig * dt);
        L = L + S * (T * (1.0f - st));
        T *= st;
    }
    through = 1.0f - (1.0f - T) * fade;
    return L * fade;
}

#if RT_LEVEL < 1
// How much sunlight the clouds let through to P (for surfaces and smoke
// below them): even under a thick cloud some light arrives, scattered.
RT_FUNC_CALL float rtCloudShadow(const RtScene& s, RtVec3 P)
{
    RtVec3 p = P * s.cloudMetres, d = s.cloudSunDir;
    if (d.z < 0.03f || p.z >= s.cloudTop) return 1.0f;
    const int kSteps = 8;
    float t0 = rtMaxf((s.cloudBase - p.z) / d.z, 0.0f), t1 = (s.cloudTop - p.z) / d.z;
    float dt = (t1 - t0) / kSteps, tau = 0.0f;
    for (int i = 0; i < kSteps; i++) tau += rtCloudDensity(s, p + d * (t0 + (i + 0.5f) * dt), false) * dt;
    return 0.12f + 0.88f * expf(-0.5f * tau);
}

//---------------------------------------------------------------------
// Voxel volumes (smoke, fire)
//---------------------------------------------------------------------
// The ray in a volume's voxel coordinates (g + q t) and the part of it
// inside the box, up to tmax.
RT_FUNC bool rtVolumeClip(const RtVolume& v, RtVec3 o, RtVec3 d, float tmax, RtVec3& g, RtVec3& q, float& t0, float& t1)
{
    g = rtXform(v.w2g, o); q = rtXformDir(v.w2g, d);
    float tn;
    RtVec3 inv = rtV(rtSafeInv(q.x), rtSafeInv(q.y), rtSafeInv(q.z));
    float ax = -g.x * inv.x, bx = ((float)v.nx - g.x) * inv.x;
    float ay = -g.y * inv.y, by = ((float)v.ny - g.y) * inv.y;
    float az = -g.z * inv.z, bz = ((float)v.nz - g.z) * inv.z;
    tn = rtMaxf(rtMaxf(rtMinf(ax, bx), rtMinf(ay, by)), rtMinf(az, bz));
    t1 = rtMinf(rtMinf(rtMaxf(ax, bx), rtMaxf(ay, by)), rtMinf(rtMaxf(az, bz), tmax));
    t0 = rtMaxf(tn, 0.0f);
    return t1 > t0;
}

// At p (voxel coordinates): the largest density and heat (0..255) of its
// block, and in te how far (in t) the ray along q stays in the block.
RT_FUNC void rtVolumeBlock(const RtScene& s, const RtVolume& v, RtVec3 p, RtVec3 q, float& D, float& H, float& te)
{
    float cx = p.x * 0.125f, cy = p.y * 0.125f, cz = p.z * 0.125f;
    int i = (int)floorf(cx), j = (int)floorf(cy), k = (int)floorf(cz);
    i = i < 0 ? 0 : (i >= v.bx ? v.bx - 1 : i);
    j = j < 0 ? 0 : (j >= v.by ? v.by - 1 : j);
    k = k < 0 ? 0 : (k >= v.bz ? v.bz - 1 : k);
    const unsigned char* b = s.volData + v.blockOffset + ((size_t)(k * v.by + j) * v.bx + i) * 2;
    D = (float)b[0]; H = (float)b[1];
    te = RT_INF;
    if (fabsf(q.x) > 1e-12f) te = rtMinf(te, ((float)(q.x > 0.0f ? i + 1 : i) * 8.0f - p.x) / q.x);
    if (fabsf(q.y) > 1e-12f) te = rtMinf(te, ((float)(q.y > 0.0f ? j + 1 : j) * 8.0f - p.y) / q.y);
    if (fabsf(q.z) > 1e-12f) te = rtMinf(te, ((float)(q.z > 0.0f ? k + 1 : k) * 8.0f - p.z) / q.z);
    te = rtMaxf(te, 0.0f);
}

// Density and heat (0..255) at p: one of the eight voxels around it, picked
// at random by its trilinear weight (same average as blending all eight).
RT_FUNC void rtVolumeTap(const RtScene& s, const RtVolume& v, RtVec3 p, unsigned int& rng, float& D, float& H)
{
    int i = (int)floorf(p.x - 0.5f + rtRand(rng));
    int j = (int)floorf(p.y - 0.5f + rtRand(rng));
    int k = (int)floorf(p.z - 0.5f + rtRand(rng));
    D = H = 0.0f;
    if (i < 0 || j < 0 || k < 0 || i >= v.nx || j >= v.ny || k >= v.nz) return;
    const unsigned char* c = s.volData + v.dataOffset + (((size_t)k * v.ny + j) * v.nx + i) * 2;
    D = (float)c[0]; H = (float)c[1];
}

// Colour of fire at a temperature (Kelvin), linear RGB, red = 1 (fit).
RT_FUNC RtVec3 rtFireColor(float K)
{
    float t = rtMaxf(K, 800.0f) * 0.01f;
    float g = rtClamp01(0.390081579f * logf(t) - 0.631841444f);
    float b = t > 19.0f ? rtClamp01(0.543206789f * logf(t - 10.0f) - 1.19625409f) : 0.0f;
    return rtV(1.0f, powf(g, 2.2f), powf(b, 2.2f));
}

// Goes along a ray through the smoke (up to tmax): true where it is
// scattered (t, in volume vol), else it gets through. glow: the light of
// fire on the way. Delta tracking: steps sized by each block's largest
// density, unbiased. (Where volumes overlap, fire behind another one's smoke
// can count slightly too much.)
RT_FUNC_CALL bool rtVolumeWalk(const RtScene& s, RtVec3 o, RtVec3 d, float tmax, unsigned int& rng,
                               RtVec3& glow, float& tHit, int& vol)
{
    vol = -1;
    glow = rtV(0.0f, 0.0f, 0.0f);
    for (int k = 0; k < s.numVolumes; k++)
    {
        const RtVolume& v = s.volumes[k];
        RtVec3 g, q; float t, t1;
        if (!rtVolumeClip(v, o, d, tmax, g, q, t, t1)) continue;
        const float nudge = 0.002f / rtMaxf(rtMaxf(fabsf(q.x), fabsf(q.y)), rtMaxf(fabsf(q.z), 1e-12f));
        const float sig = v.sigma * (1.0f / 255.0f);
        for (int guard = 0; guard < 8192 && t < t1; guard++)
        {
            float D, H, te;
            rtVolumeBlock(s, v, g + q * t, q, D, H, te);
            float mu = sig * D;
            bool fire = v.fire > 0.0f && H > 0.0f;
            if (fire) mu = rtMaxf(mu, v.fireRate);
            if (mu <= 0.0f) { t += te + nudge; continue; }
            float step = -logf(1.0f - rtRand(rng) * 0.999999f) / mu;
            if (step >= te) { t += te + nudge; continue; }
            t += step;
            if (t >= t1) break;
            rtVolumeTap(s, v, g + q * t, rng, D, H);
            if (fire && H > 0.0f)
            {
                float h = H * (1.0f / 255.0f);
                glow = glow + rtFireColor(v.fireLow + (v.fireHigh - v.fireLow) * h) * (v.fire * h / mu);
            }
            if (rtRand(rng) * mu < sig * D) { tHit = tmax = t; vol = k; break; }
        }
    }
    return vol >= 0;
}

// Light a shadow ray keeps through the smoke (ratio tracking, unbiased).
RT_FUNC_CALL float rtVolumeT(const RtScene& s, RtVec3 P, RtVec3 dir, float maxDist)
{
    float T = 1.0f;
    unsigned int rng = rtHash(rtFloatBits(P.x) ^ rtHash(rtFloatBits(P.y) ^ rtHash(rtFloatBits(P.z) ^ rtHash(rtFloatBits(dir.x) + 77u))));
    for (int k = 0; k < s.numVolumes; k++)
    {
        const RtVolume& v = s.volumes[k];
        RtVec3 g, q; float t, t1;
        if (v.sigma <= 0.0f || !rtVolumeClip(v, P, dir, maxDist, g, q, t, t1)) continue;
        const float nudge = 0.002f / rtMaxf(rtMaxf(fabsf(q.x), fabsf(q.y)), rtMaxf(fabsf(q.z), 1e-12f));
        const float sig = v.sigma * (1.0f / 255.0f);
        for (int guard = 0; guard < 8192 && t < t1; guard++)
        {
            float D, H, te;
            rtVolumeBlock(s, v, g + q * t, q, D, H, te);
            float mu = sig * D;
            if (mu <= 0.0f) { t += te + nudge; continue; }
            float step = -logf(1.0f - rtRand(rng) * 0.999999f) / mu;
            if (step >= te) { t += te + nudge; continue; }
            t += step;
            if (t >= t1) break;
            float m = D;
            rtVolumeTap(s, v, g + q * t, rng, D, H);
            T *= 1.0f - rtMinf(1.0f, D / m);
            if (T < 0.01f)
            {
                // Russian roulette: stop, or go on ten times stronger.
                if (rtRand(rng) >= 0.1f) return 0.0f;
                T *= 10.0f;
            }
        }
    }
    return T;
}
#endif

// A ray that leaves the scene: background, sky, sun disc, clouds. alphaK: how much
// of it counts as background in the alpha channel.
RT_FUNC void rtShadeMiss(const RtScene& s, RtRayTask& task, float sx, float sy, unsigned int& rng, RtVec3& result,
                         float& escaped, RtVec3* aov, RtVec3 taskLit, bool inFog, bool skySampling, float alphaK)
{
    // Inside an absorbing medium with nothing behind: endlessly deep.
    if (inFog) return;
    float covered = (task.weight.x + task.weight.y + task.weight.z) * (1.0f / 3.0f);
    rtFogSegment(s, task, task.o, true, result, task.weight, sx, sy);
    RtVec3 bg;
    if (task.pdfDiffuse > 0.0f)
    {
        // Diffuse bounce reached the sky.
        float w = skySampling ? rtMis(task.pdfDiffuse, rtSkyPdf(s, task.d)) : 1.0f;
        bg = task.weight * rtSkyRadiance(s, task.d) * w;
    }
    else
    {
        bg = task.weight * rtBackground(s, task.d, sx, sy);
        // Camera rays and perfect mirrors/refraction (no light sampling to
        // count the sun twice); glossy surfaces get it from the light.
        if ((task.primary || task.pdfDiffuse == 0.0f) && s.sunDiscCos > 0.0f && rtDot(task.d, s.sunDiscDir) > s.sunDiscCos)
            bg = bg + task.weight * s.sunDisc;
#if RT_LEVEL < 1
        if (s.cloudCover > 0.0f)
        {
            float ct;
            RtVec3 cl = rtClouds(s, task.o, task.d, rng, ct);
            bg = bg * ct + task.weight * cl;
        }
#endif
    }
    result = result + bg;
    rtAovAdd(aov, task.cat >= 0 ? task.cat : RT_AOV_BACKGROUND, bg, taskLit);
    if (RT_L2(aov && task.cat < 0 && s.aoDist > 0.0f)) aov[RT_AOV_AO] = aov[RT_AOV_AO] + task.weight;
    if (task.primary) escaped += covered * alphaK;
}

// Shades one ray: its hit h (found = false: it hit nothing), adding the
// light it brings to result (and aov), the background seen through the
// camera ray to escaped, and the rays it goes on as to sink (Room / Push).
// rng: the random sequence of the sample.
template <class Sink>
RT_FUNC void rtShadeTask(const RtScene& s, RtRayTask task, bool found, const RtHit& hit, float sx, float sy,
                         float time, unsigned int& rng, RtVec3& result, float& escaped, RtVec3* aov,
                         Sink& sink)
{
    const float kInvPi = 0.318309886f;
    bool skySampling = s.giEnabled && s.envCdfW > 0;

    bool inFog = task.sigma.x > 0.0f || task.sigma.y > 0.0f || task.sigma.z > 0.0f;
    int giLimit = RT_L1(s.giMaxBounces > s.giBounces) ? s.giMaxBounces : s.giBounces;
#if RT_LEVEL < 2
    const RtVec3 taskLit = task.litInv;
#else
    const RtVec3 taskLit = rtV(0.0f, 0.0f, 0.0f);
#endif

#if RT_LEVEL < 1
    const bool inSss = task.sss > 0.0f;
    // The light mixer's images (or none).
    RtVec3* lg = aov && s.numAov > RT_AOV_GROUPS ? aov + RT_AOV_GROUPS : 0;
    // Beyond the camera's far Clipping Plane there is nothing.
    if (found && task.primary && s.cam.clipFar > 0.0f && !s.cam.pano
        && -rtDot(task.o + task.d * hit.t - s.cam.trans, s.cam.row2) > s.cam.clipFar) found = false;
#else
    const bool inSss = false;
    RtVec3* const lg = 0;
    const RtHit& h = hit;
#endif

#if RT_LEVEL < 1
    // Subsurface random walk: scatter inside the object until the walk
    // reaches its surface again. In a loop of its own: each step is a ray no
    // longer than the step, instead of one through the scene and back to here.
    RtHit h = hit;
    if (inSss)
    {
        if (!found) return;
        float dist = -logf(1.0f - rtRand(rng) * 0.999999f) / task.sss;
        if (dist < h.t)
        {
            int k = task.layers;
            for (; k < 64; k++)
            {
                task.o = task.o + task.d * dist;
                float c = 1.0f - 2.0f * rtRand(rng), sn = sqrtf(rtMaxf(0.0f, 1.0f - c * c)), ph = 6.28318530718f * rtRand(rng);
                task.d = rtV(sn * cosf(ph), sn * sinf(ph), c);
                task.weight = task.weight * task.sssAlbedo;
                task.travelled += dist;
                dist = -logf(1.0f - rtRand(rng) * 0.999999f) / task.sss;
                if (rtTrace(s, task.o, task.d, dist, false, h, time)) break;
            }
            if (k >= 64) return;
            task.layers = (signed char)(k + 1);
        }
    }

    // Smoke and haze: how far the ray gets before it is scattered (free-flight
    // sampling). At that point light from the lights arrives, weighted by the phase
    // function and shadowed, and the path goes on in a direction from it.
    if (!inSss && (s.numVolumes > 0 || (s.mediumDensity > 0.0f && s.giEnabled && !inFog && task.giDepth < giLimit)))
    {
        bool lds = s.sampler && task.sample >= 0;
        unsigned int ldsSeed = 0u;
        int ldsPair = (task.depth + task.giDepth) * 16 + 8;
        float dist = RT_INF;
        int vol = -1;
        if (s.mediumDensity > 0.0f && s.giEnabled && !inFog && task.giDepth < giLimit)
        {
            float u0 = rtRand(rng), u1;
            if (lds)
            {
                ldsSeed = rtPixelSeed(s, sx, sy);
                rtLds2(ldsSeed, task.sample, ldsPair, u0, u1);
            }
            dist = -logf(1.0f - u0 * 0.999999f) / s.mediumDensity;
            if (dist >= (found ? h.t : s.mediumMaxDist)) dist = RT_INF;
        }
        if (s.numVolumes > 0)
        {
            RtVec3 glow; float tv;
            if (rtVolumeWalk(s, task.o, task.d, rtMinf(dist, found ? h.t : RT_INF), rng, glow, tv, vol)) dist = tv;
            // (Fire that is also a light: diffuse bounces got it from the light.)
            if (rtMax3(glow) > 0.0f && !(s.fireLit && task.pdfDiffuse > 0.0f))
            {
                RtVec3 c = task.weight * glow;
                result = result + c;
                rtAovAdd(aov, task.cat >= 0 ? task.cat : RT_AOV_EMIT, c, taskLit);
            }
        }
        if (dist < RT_INF)
        {
            const float kPi = 3.14159265358979f;
            RtVec3 X = task.o + task.d * dist;
            RtVec3 w = task.weight * (vol >= 0 ? s.volumes[vol].albedo : s.mediumAlbedo);
            float g = vol >= 0 ? s.volumes[vol].g : s.mediumG;
            RtVec3 c = w * rtScatterLight(s, X, task.d, g, rng, time, lg, w * kPi) * kPi;    // Max lights: white diffuse under colour C gives C
            result = result + c;
            int cat = task.cat >= 0 ? task.cat : RT_AOV_DIFFUSE;
            rtAovAdd(aov, cat, c, taskLit);
            if (!s.giEnabled || rtMax3(w) <= 0.004f || !sink.Room()) return;
            if (vol >= 0)
            {
                // Smoke scatters many times: go on with a chance equal to its
                // brightness instead of counting GI bounces.
                float pc = rtMinf(0.98f, rtMax3(s.volumes[vol].albedo));
                if (task.layers >= 100 || rtRand(rng) >= pc) return;
                w = w * (1.0f / pc);
            }
            RtRayTask& t = sink.Push();
            t = task;
            t.o = X;
            if (lds && vol < 0)
            {
                float u2, u3;
                rtLds2(ldsSeed, task.sample, ldsPair + 1, u2, u3);
                t.d = rtHgSample(task.d, g, u2, u3);
            }
            else t.d = rtHgSample(task.d, g, rtRand(rng), rtRand(rng));
            t.weight = w;
            t.travelled = task.travelled + dist;
            t.pdfDiffuse = 1e6f;      // counts lights and sky fully (not sampled here)
            if (vol >= 0)
            {
                t.layers = task.layers + 1;
                if (t.giDepth == 0) t.giDepth = 1;
                t.sample = -1;        // plain random numbers from here on
            }
            else t.giDepth = task.giDepth + 1;
            t.primary = 0;
            t.cat = (signed char)cat;
            return;
        }
    }

    // Aerial perspective: camera rays fade towards the sky with distance.
    if (s.aerialDist > 0.0f && task.primary && found && !inFog)
    {
        float f = 1.0f - expf(-h.t / s.aerialDist);
        RtVec3 hz = task.d; hz.z = rtMaxf(hz.z, 0.05f); hz = rtNormalize(hz);
        RtVec3 sky = s.envCdfW > 0 ? rtSkyRadiance(s, hz) : rtBackground(s, task.d, sx, sy);
        RtVec3 c = task.weight * sky * f;
        result = result + c;
        rtAovAdd(aov, RT_AOV_BACKGROUND, c, taskLit);
        task.weight = task.weight * (1.0f - f);
    }
#endif

#if RT_LEVEL < 1
    // Outlines and the Velocity element, at what the camera ray sees first.
    if (task.primary && task.layers == 0 && task.mtl < 0)
    {
        const RtMatExtra* xk = 0;
        if ((s.extra & RT_EXTRA_INK) && found && s.materials[s.tris[h.tri].material].extra)
        {
            xk = &s.matExtra[s.materials[s.tris[h.tri].material].extra - 1];
            if (!(xk->flags & RT_X_INKLINES)) xk = 0;
        }
        // (Measured: outer lines half the set width, inside the object; inner ones
        // half the width too, but both sides together.)
        int own = xk ? rtInk(s, found, h, sx, sy, time, 0.5f * xk->inkWidth, 0.94f) : 0;
        if (own == 2) own = rtInk(s, found, h, sx, sy, time, 0.25f * xk->inkWidth, 0.94f);
        if (own || (s.inkWidth > 0.0f && rtInk(s, found, h, sx, sy, time, 0.5f * s.inkWidth, s.inkCos)))
        {
            RtVec3 c = task.weight * (own ? xk->inkCol : s.inkColor);
            result = result + c;
            rtAovAdd(aov, RT_AOV_EMIT, c, taskLit);
            return;
        }
        if (aov && (s.extra & RT_EXTRA_VELOCITY))
        {
            float vx, vy;
            rtVelocity(s, found, h, task.o + task.d * (found ? h.t : 0.0f), task.d, vx, vy);
            aov[RT_AOV_EXTRA].y += vx; aov[RT_AOV_EXTRA].z += vy;
        }
    }
    const bool matte = found && (s.materials[task.mtl >= 0 ? task.mtl : s.tris[h.tri].material].flags & RT_MF_MATTE) != 0;
    if (matte && !task.primary) found = false;      // reflections and bounce light see the background there
#else
    const bool matte = false;
#endif
    if (!found)
    {
        rtShadeMiss(s, task, sx, sy, rng, result, escaped, aov, taskLit, inFog, skySampling, 1.0f);
        return;
    }

    // Light absorbed on the way to this hit (Beer-Lambert).
    if (inFog)
    {
        task.weight = task.weight * rtV(expf(-task.sigma.x * h.t), expf(-task.sigma.y * h.t),
                                        expf(-task.sigma.z * h.t));
        if (rtMax3(task.weight) < 1e-4f) return;
    }
    if (!matte) rtFogSegment(s, task, task.o + task.d * h.t, false, result, task.weight, sx, sy);

    const RtTri& tr = s.tris[h.tri];
    RtVec3 ge1, ge2, gn0, gn1, gn2;
    int gobj;
    rtHitGeometry(s, h, ge1, ge2, gn0, gn1, gn2, gobj);

    RtVec3 P = task.o + task.d * h.t;
    float travelled = task.travelled + h.t;
    RtVec3 Ngeo = rtNormalize(rtCross(ge1, ge2));       // as modelled
    bool entering = rtDot(task.d, Ngeo) < 0.0f;
    RtVec3 Ng = entering ? Ngeo : -Ngeo;                 // faces the ray
    float w = 1.0f - h.u - h.v;
    RtVec3 N = rtNormalize(gn0 * w + gn1 * h.u + gn2 * h.v);
    if (rtDot(N, Ngeo) < 0.0f) N = -N;
    if (!entering) N = -N;

    float footprint = (s.cam.ortho ? s.cam.pixelSpread : travelled * s.cam.pixelSpread) * s.aaScale;
    RtSurface sf;
    rtMakeSurface(s, h, task.d, Ng, footprint, sf);
    sf.P = P;
    sf.N = N;
    sf.V = -task.d;
    int mi = tr.material;
#if RT_LEVEL < 1
    const int tag = RT_TAG(h.inst >= 0 ? s.instances[h.inst].tag : s.shade[h.tri].tag);
    if (matte)
    {
        // Matte/Shadow: the background, darkened by the shadows that fall here.
        const RtMaterial& mm = s.materials[task.mtl >= 0 ? task.mtl : mi];
        float k = 1.0f; RtVec3 sc = rtV(0.0f, 0.0f, 0.0f);
        if (mm.flags & RT_MF_MATTESHADOW)
        {
            k = rtShadowRatio(s, P, N, Ng, tag, rng, time, sc);
            k = mm.matteBright + (1.0f - mm.matteBright) * k;
        }
        if (aov && (s.extra & RT_EXTRA_SHADOW)) aov[RT_AOV_EXTRA].x += 1.0f - k;
        if (rtMax3(mm.diffuse) > 0.0f) sc = mm.diffuse * (1.0f - k);
        RtVec3 c = task.weight * sc;
        result = result + c;
        rtAovAdd(aov, RT_AOV_BACKGROUND, c, taskLit);
        const RtVec3 w0 = task.weight;
        float esc = 0.0f;
        task.weight = w0 * k;
        rtShadeMiss(s, task, sx, sy, rng, result, esc, aov, taskLit, inFog, skySampling, 1.0f);
        if (!(mm.flags & RT_MF_OPAQUEALPHA))
            escaped += (w0.x + w0.y + w0.z) * (1.0f / 3.0f) * ((mm.flags & RT_MF_MATTEALPHA) ? k : 1.0f);
        return;
    }
    // Blend, Top/Bottom and others: which of the two materials this ray sees.
    // With GI one is picked at random; without, both are followed (the second
    // by coming back to this point), so the picture has no noise.
    if (task.mtl >= 0) mi = task.mtl;
    int behindMtl = -1; float behindAmt = 0.0f;
    for (int g = 0; g < 4 && s.materials[mi].mixKind; g++)
    {
        const RtMaterial& mx = s.materials[mi];
        const bool add = mx.mixKind == RT_MIX_ADD;
        float k = rtMixAmount(s, mx, sf, entering);
        if (mx.mixKind == RT_MIX_DOUBLE && mx.mixAmt > 0.0f) { behindMtl = entering ? mx.mixB : mx.mixA; behindAmt = rtClamp01(mx.mixAmt); }
        if (k < 0.002f) { mi = mx.mixA; continue; }
        if (k > 0.998f && !add) { mi = mx.mixB; continue; }
        if (s.giEnabled || !sink.Room() || task.layers >= 60)
        {
            float pb = add ? k / (1.0f + k) : k;
            if (add) task.weight = task.weight * (1.0f + k);
            mi = rtRand(rng) < pb ? mx.mixB : mx.mixA;
        }
        else
        {
            float back = rtMinf(4.0f * s.eps, 0.5f * h.t);
            RtRayTask& t = sink.Push();
            t = task;
            t.o = P - task.d * back;
            t.travelled = travelled - back;
            t.weight = task.weight * k;
            t.mtl = mx.mixB;
            if (!add) task.weight = task.weight * (1.0f - k);
            mi = mx.mixA;
        }
    }
#endif
    const RtMaterial& m = s.materials[mi];
    // Nested glass and liquids: 'outer' is what surrounds this object here.
    // Inside something of higher priority this surface isn't really there.
    float outerIor = 1.0f;
#if RT_LEVEL < 1
    int outer = -1;
    if (m.priority > 0)
    {
        outer = rtInsideTop(s, task.inside, mi);
        if (outer >= 0 && s.materials[outer].priority > m.priority && task.sss <= 0.0f)
        {
            if (task.layers < 64 && sink.Room())
            {
                RtRayTask& t = sink.Push();
                t = task;
                t.o = P - Ng * s.eps;
                t.travelled = travelled;
                t.layers = task.layers + 1;
                rtInsideCross(t.inside, mi, entering);
            }
            return;
        }
    }
    if (outer >= 0) outerIor = rtMaxf(s.materials[outer].ior, 1e-3f);
#endif
#if RT_LEVEL < 1
    const RtMatExtra* x = m.extra ? &s.matExtra[m.extra - 1] : 0;
    if (x && x->roundR > 0.0f && task.giDepth == 0 && !inSss)
    {
        N = rtRoundCorner(s, x->roundR, (x->flags & RT_X_ROUNDANY) != 0, tr.material, P, N, Ng, rtRand(rng), time);
        sf.N = N;
    }
#endif
    N = rtBumpNormal(s, m, sf, N);
    if (rtSlotOn(m.normalMap)) N = rtNormalMapN(s, m, sf, N);
    if (rtDot(N, Ng) < 0.0f) N = rtNormalize(N - Ng * (1.01f * rtDot(N, Ng)));

    RtVec3 diffuse = rtDiffuseColor(s, m, sf);
    float  specLevel = rtSpecLevel(s, m, sf);
#if RT_LEVEL < 1
    float  a = (m.flags & RT_MF_VARY) || m.opacFall > 0.0f ? rtOpacityOne(s, m, sf) : rtOpacity(s, m, sf);
#else
    float  a = rtOpacity(s, m, sf);
#endif
    const float a0 = a;
    if (a < 1.0f && s.giEnabled)
    {
        // Stochastic opacity: pass straight through with probability
        // 1 - a, otherwise treat the surface as solid. Same average,
        // but dense leaf and grass cards don't run out of layers.
        if (rtRand(rng) >= a)
        {
            if (task.layers < 64 && sink.Room())
            {
                RtRayTask& t = sink.Push();
                t = task;
                t.o = P - Ng * s.eps;
                t.travelled = travelled;
                t.layers = task.layers + 1;
            }
            return;
        }
        a = 1.0f;
    }
    float  refl = rtClamp01(m.reflectAmt);
    float  refr = rtClamp01(m.refractAmt);

    RtVec3 V = -task.d;
    float ndv = rtMaxf(rtDot(N, V), 1e-4f);
    RtVec3 baseCol = diffuse;
    RtBsdf b;
    float f0 = 0.04f;
    if (RT_L1(m.priority > 0))
    {
        f0 = (m.ior - outerIor) / rtMaxf(m.ior + outerIor, 1e-3f);     // e.g. 0.004 for glass in water
        f0 = f0 * f0;
    }
    rtMakeBsdf(s, m, sf, diffuse, specLevel, ndv, b, f0);
#if RT_LEVEL < 1
    if ((m.flags & RT_MF_SKIPINSIDE) && !entering && b.alpha > 0.01f) { b.F0 = rtV(0.0f, 0.0f, 0.0f); b.F90 = b.F0; }
    // The material's own ways (RtMatExtra): what they change in b, and direct
    // light that they work out themselves (xLight).
    RtVec3 Ns = N;                  // the normal its reflections use
    bool xLight = false, flake = false, strand = false;
    if (x && !inSss)
    {
        if (x->filmNm > 0.0f)
        {
            RtVec3 R = rtThinFilm(s, *x, sf, ndv), rest = rtV(1.0f, 1.0f, 1.0f) - R;
            b.F0 = R + b.F0 * rest; b.F90 = rtV(1.0f, 1.0f, 1.0f);
            b.kd = b.kd * rest;
            if (m.transmission > 0.0f)
            {
                // A bubble: what is not reflected goes straight through.
                if (m.ior < 1.02f) { b.F0 = R; b.F90 = R; b.trans = rtClamp01(m.transmission); }
                b.transTint = b.transTint * rest;
            }
        }
        if (x->flakes > 0.0f && task.giDepth == 0)     // (bounced light: sparks all over the floor)
        {
            flake = rtFlake(s, *x, sf, Ns);
            if (rtDot(Ns, V) < 0.05f) { Ns = N; flake = false; }
        }
        if (x->hair) { RtVec3 T; float thin; strand = rtStrand(sf, T, thin); }
        xLight = strand || flake || x->diffRough > 0.0f || (x->flags & (RT_X_INK | RT_X_CAR));
        if (x->flags & RT_X_CAR)
        {
            float e = powf(ndv, x->edgeBias);
            b.kd = b.kd * e + x->edgeCol * (1.0f - e);
        }
    }
#endif
    // Max keeps the highlights of see-through surfaces at full strength (not
    // where a cut-out leaves nothing).
    if (a0 < 1.0f && !b.pbr) b.specLevel *= 1.0f / rtMaxf(a0, 0.05f);
#if RT_LEVEL < 1
    if (s.sampler && task.sample >= 0)
    {
        b.ldsSeed = rtPixelSeed(s, sx, sy);
        b.ldsK = task.sample;
        b.ldsPair = (task.depth + task.giDepth) * 16;
    }
#endif
    rtAnisoFrame(s, m, sf, N, b);
    bool sssExit = inSss && !entering;
    if (sssExit)
    {
        // Leaving a subsurface object: light comes in through the outside
        // of this point (Lambertian exit; the walk already coloured it).
        N = -N; Ng = -Ng; V = N; ndv = 1.0f;
        b.pbr = false; b.kd = rtV(1.0f, 1.0f, 1.0f); b.kt = rtV(0.0f, 0.0f, 0.0f);
        b.specular = b.kt; b.specLevel = 0.0f; b.specExp = 0.0f; b.trans = 0.0f;
        b.coat = 0.0f; b.baseK = 1.0f; b.aniso = 0;
        refl = 0.0f; refr = 0.0f; a = 1.0f;
    }
    if (m.model == RT_MODEL_STANDARD && (m.selfIllumAmt > 0.0f || (m.flags & RT_MF_SIMAP)))
        b.kd = b.kd * (1.0f - rtSelfIllum(s, m, sf));   // self-illumination replaces lighting
#if RT_LEVEL < 1
    b.tag = tag;
    if (behindMtl >= 0)
    {
        // Double Sided, Translucency: the other side's colour, lit from there, shows through.
        const RtMaterial& mb = s.materials[behindMtl];
        b.kd = b.kd * (1.0f - behindAmt); b.specLevel *= 1.0f - behindAmt;
        b.kt = b.kt + rtDiffuseColor(s, mb, sf) * behindAmt;
    }
#endif
    diffuse = b.kd;
    bool canBounce = task.depth < s.maxDepth;
    if (b.pbr && b.alpha >= 0.01f && s.giEnabled && s.numEmit > 0)
        b.glossLights = canBounce ? 1 : 2;
    RtVec3 surfW = task.weight * (a * (1.0f - refr));    // weight of the surface itself
    RtVec3 emit = rtEmission(s, m, sf);
    // (Instanced glowing meshes are not sampled as lights: no weighting.)
    if (task.pdfDiffuse != 0.0f && h.inst < 0 && s.giEnabled && s.numEmit > 0 && s.emitTotal > 0.0f)
    {
        // Reached by a diffuse or glossy bounce: weight against sampling it as a light.
        float level = rtEmitLevel(s.materials[tr.material]);
        float cosl = fabsf(rtDot(Ngeo, task.d));
        if (level > 0.0f && cosl > 1e-4f)
        {
            float pdfW = level / s.emitTotal * h.t * h.t / cosl;
            float pb = task.pdfDiffuse;
            emit = emit * (pb * pb / (pb * pb + pdfW * pdfW));
        }
    }
    RtVec3 directSpec = rtV(0.0f, 0.0f, 0.0f), directGloss = directSpec;
#if RT_LEVEL < 1
    if (x)
    {
        RtVec3 c; float ca;
        if (rtSlotSample(s, x->addMap, sf, c, ca)) emit = emit + c * x->addMap.amount;
    }
    b.ownLight = xLight;
#endif
    RtVec3 col = rtDirectLight(s, P, N, Ng, V, b, emit, rng, aov ? &directSpec : 0, time,
                               aov ? &directGloss : 0, lg, surfW);
#if RT_LEVEL < 1
    if (xLight)
    {
        RtVec3 sp;
        col = col + rtExtraLight(s, *x, sf, N, Ns, flake, Ng, V, b.kd, m.roughness, strand, tag, rng, time, sp, lg, surfW) + sp;
        directSpec = directSpec + sp;
        if ((x->flags & RT_X_INK)) { b.kd = rtV(0.0f, 0.0f, 0.0f); }   // paint: the light of lamps only
        else if (x->flags & RT_X_CAR) b.kd = b.kd * 0.65f;
        else if (strand) b.kd = b.kd * 0.5f;
        diffuse = b.kd;
        // A flake mirrors its surroundings in place of the paint.
        if (flake && (x->flags & RT_X_FLAKEENV))
        {
            b.F0 = x->flakeCol; b.F90 = x->flakeCol; b.alpha = b.ax = b.ay = x->flakeAlpha; b.aniso = 0; b.msComp = 1.0f;
        }
        else Ns = N;
    }
    if (x && (x->flags & RT_X_AO) && !sssExit)
    {
        // Ambient occlusion: nearby surfaces take away bounced and ambient light.
        RtVec3 dir = rtCosineSample(N, rtRand(rng), rtRand(rng));
        RtHit g;
        float open = 1.0f;
        if (rtDot(dir, Ng) > 0.0f && rtTrace(s, P + Ng * s.eps, dir, x->aoDist, false, g, time)) open = rtClamp01(g.t / rtMaxf(x->aoDist, 1e-6f));
        RtVec3 k = x->aoDark * (1.0f - open) + rtV(open, open, open);
        col = col + b.kd * x->aoAmbient * k;
        diffuse = diffuse * k;
    }
#endif
    // Caustics: seen from the camera, directly or through glass and
    // mirrors (after a diffuse bounce they would be too faint to matter).
    if (RT_L2(s.numPhotons > 0) && task.giDepth == 0 && rtMax3(b.kd) > 0.0f)
        col = col + b.kd * rtCausticLight(s, P, Ng);
    result = result + surfW * col;

    // Render elements: where this surface's light goes.
    RtVec3 litHere = rtV(0.0f, 0.0f, 0.0f);
    if (RT_L2(aov))
    {
        RtVec3 dk = b.kd + b.kt;
        litHere = rtV(dk.x > 1e-3f ? 1.0f / dk.x : 0.0f, dk.y > 1e-3f ? 1.0f / dk.y : 0.0f,
                      dk.z > 1e-3f ? 1.0f / dk.z : 0.0f);
        if (task.cat >= 0)
            rtAovAdd(aov, task.cat, surfW * col, taskLit);
        else
        {
#if RT_LEVEL < 1
            if (s.extra & RT_EXTRA_SHADOW)
            {
                RtVec3 sc;
                aov[RT_AOV_EXTRA].x += (1.0f - rtShadowRatio(s, P, N, Ng, tag, rng, time, sc)) * a * rtMinf(1.0f, rtMax3(task.weight));
            }
#endif
            if (s.aoDist > 0.0f)
            {
                // Ambient occlusion: one cosine-weighted ray, open = 1.
                RtVec3 dir = rtCosineSample(N, rtRand(rng), rtRand(rng));
                float vis = rtDot(dir, Ng) > 0.0f ? rtShadow(s, P + Ng * s.eps, dir, s.aoDist, time) : 0.0f;
                aov[RT_AOV_AO] = aov[RT_AOV_AO] + task.weight * vis;
            }
            rtAovAdd(aov, RT_AOV_EMIT, surfW * emit, litHere);
            rtAovAdd(aov, RT_AOV_SPECULAR, surfW * directSpec, litHere);
            rtAovAdd(aov, RT_AOV_REFLECT, surfW * directGloss, litHere);
            rtAovAdd(aov, RT_AOV_DIFFUSE, surfW * (col - emit - directSpec - directGloss), litHere);
        }
    }
    // Render element and Lighting factor of each way the path goes on.
    bool firstHit = task.cat < 0;
    int catDiff = firstHit ? RT_AOV_DIFFUSE : task.cat;
    int catRefl = firstHit ? RT_AOV_REFLECT : task.cat;
    int catRefr = firstHit ? RT_AOV_REFRACT : task.cat;
    RtVec3 litNext = firstHit ? litHere : taskLit;

    // Global illumination: light bouncing off other surfaces and the sky.
    RtVec3 transl = b.kt;
    bool diffuseGI = s.giEnabled && task.giDepth < giLimit
                     && (rtMax3(diffuse) > 0.0f || rtMax3(transl) > 0.0f)
                     && rtMax3(surfW) > 0.004f;
    RtVec3 Pofs = P + Ng * s.eps;
    if (diffuseGI && skySampling)
    {
        // Sky sample, weighted against the diffuse bounce (MIS). From
        // behind, it lights translucent surfaces.
        float pdfSky;
        RtVec3 dir;
        if (RT_L1(b.ldsSeed))
        {
            float u1, u2;
            rtLds2(b.ldsSeed, b.ldsK, b.ldsPair + 3, u1, u2);
            dir = rtSkySample(s, u1, u2, pdfSky);
        }
        else dir = rtSkySample(s, rtRand(rng), rtRand(rng), pdfSky);
        float cosN = rtDot(N, dir), cosG = rtDot(Ng, dir);
        bool front = cosN > 0.0f && cosG > 0.0f;
        bool back = cosN < 0.0f && cosG < 0.0f && rtMax3(transl) > 0.0f;
        if (pdfSky > 0.0f && (front || back))
        {
            float vis = rtShadow(s, front ? Pofs : P - Ng * s.eps, dir, RT_INF, time);
            if (vis > 0.0f)
            {
                cosN = fabsf(cosN);
                float pdfDiff = cosN * kInvPi;
                float wMis = rtMis(pdfSky, pdfDiff);
                RtVec3 Le = rtSkyRadiance(s, dir);
                RtVec3 c = surfW * (front ? diffuse : transl) * Le * (vis * cosN * kInvPi * wMis / pdfSky);
                result = result + c;
                rtAovAdd(aov, catDiff, c, litNext);
            }
        }
    }

    RtVec3 R = task.d - N * (2.0f * rtDot(task.d, N));
    if (rtDot(R, Ng) < 0.0f) R = rtNormalize(R - Ng * (2.0f * rtDot(R, Ng)));

    // The ways this ray can continue, and how much each contributes.
    RtVec3 wDiff   = surfW * diffuse;
    RtVec3 wTransl = surfW * transl;
    RtVec3 wBehind = task.weight * (1.0f - a);
    RtVec3 wRefr   = task.weight * (a * refr);
    RtVec3 wRefl   = task.weight * (a * refl);
    if (m.model == RT_MODEL_STANDARD) wRefl = wRefl * m.specular;   // Max tints reflections by the specular colour
    const float kMinW = 0.004f;
    float qDiff   = diffuseGI ? rtMax3(wDiff) : 0.0f;
    float qTransl = diffuseGI ? rtMax3(wTransl) : 0.0f;
    float qBehind = (a < 1.0f && task.layers < 8) ? rtMax3(wBehind) : 0.0f;
    float qRefr   = (refr > 0.0f && canBounce) ? rtMax3(wRefr) : 0.0f;
    float qRefl   = (refl > 0.0f && canBounce) ? rtMax3(wRefl) : 0.0f;

    // PBR: one sampled GGX direction for the glossy reflection and one
    // for the (rough) transmission.
    RtVec3 wSpec = rtV(0.0f, 0.0f, 0.0f), wTrans = wSpec, dSpec = R, dTrans = task.d;
    RtVec3 wCoat = wSpec, dCoat = R;
    float qSpec = 0.0f, qTrans = 0.0f, pdfSpec = 0.0f, qCoat = 0.0f;
#if RT_LEVEL < 1
    int chanNext = task.chan;
#endif
    bool tir = false;
    if (RT_L1(b.pbr && canBounce && b.coat > 0.0f))
    {
        // Clear coat reflection (GGX, IOR 1.5).
        RtVec3 H = rtGgxSampleH(N, b.coatAlpha, rtRand(rng), rtRand(rng));
        float vdh = rtDot(V, H);
        if (vdh > 0.0f)
        {
            RtVec3 L = H * (2.0f * vdh) - V;
            float ndl = rtDot(N, L), ndh = rtMaxf(rtDot(N, H), 1e-4f);
            if (ndl > 0.0f && rtDot(L, Ng) > 0.0f)
            {
                float f = 1.0f - vdh, Fc = 0.04f + 0.96f * f * f * f * f * f;
                float G = rtSmithG1(ndv, b.coatAlpha) * rtSmithG1(ndl, b.coatAlpha);
                wCoat = surfW * (b.coat * Fc * G * vdh / (ndv * ndh));
                dCoat = L;
                qCoat = rtMax3(wCoat);
            }
        }
    }
    if (b.pbr && canBounce)
    {
#if RT_LEVEL < 1
        const RtVec3 Nn = Ns;
        const float ndn = rtMaxf(rtDot(Nn, V), 1e-4f);
#else
        const RtVec3 Nn = N;
        const float ndn = ndv;
#endif
        RtVec3 H;
        if (RT_L1(b.ldsSeed))
        {
            float u1, u2;
            rtLds2(b.ldsSeed, b.ldsK, b.ldsPair + 4, u1, u2);
            H = rtSpecSampleH(b, Nn, u1, u2);
        }
        else H = rtSpecSampleH(b, Nn, rtRand(rng), rtRand(rng));
        float vdh = rtDot(V, H);
        if (vdh > 0.0f)
        {
            RtVec3 L = H * (2.0f * vdh) - V;
            float ndl = rtDot(Nn, L), ndh = rtMaxf(rtDot(Nn, H), 1e-4f);
            if (ndl > 0.0f && rtDot(L, Ng) > 0.0f)
            {
                RtVec3 F = rtSpecF(b, vdh);
                // Estimator for D-sampled GGX: F * G * (V.H) / ((N.V)(N.H)).
                float w = rtSpecG(b, Nn, V, L, ndn, ndl) * vdh / (ndn * ndh);
                wSpec = surfW * F * (RT_L1(m.reflDim > 0.0f) ? w * (1.0f - m.reflDim) : w);
                dSpec = L;
                if (b.glossLights == 1)
                    pdfSpec = -rtMaxf(rtSpecD(b, Nn, H, ndh) * ndh / (4.0f * vdh), 1e-6f);
                qSpec = rtMax3(wSpec);
            }
        }
        if (b.trans > 0.0f)
        {
            // Refraction may be rougher or smoother than reflection.
            RtVec3 HT = H;
            float cosi = vdh;
            if (b.alphaT != b.alpha)
            {
                HT = rtGgxSampleH(N, b.alphaT, rtRand(rng), rtRand(rng));
                cosi = rtDot(V, HT);
            }
            // Dispersion: the path follows one colour from here on, with
            // its own IOR (red lower, blue higher).
            float ior = m.ior;
            RtVec3 chanW = rtV(1.0f, 1.0f, 1.0f);
#if RT_LEVEL < 1
            if (m.dispersion > 0.0f)
            {
                if (chanNext < 0)
                {
                    chanNext = (signed char)rtMinf(2.0f, rtRand(rng) * 3.0f);
                    chanW = rtV(chanNext == 0 ? 3.0f : 0.0f, chanNext == 1 ? 3.0f : 0.0f, chanNext == 2 ? 3.0f : 0.0f);
                }
                ior += m.dispersion * 0.5f * (float)(chanNext - 1);
            }
#endif
            float eta = entering ? outerIor / rtMaxf(ior, 1e-3f) : rtMaxf(ior, 1e-3f) / outerIor;
            float k = 1.0f - eta * eta * (1.0f - cosi * cosi);
            if (cosi > 0.0f && k >= 0.0f)
            {
                dTrans = rtNormalize(task.d * eta + HT * (eta * cosi - sqrtf(k)));
                if (rtDot(dTrans, Ng) < 0.0f)
                {
                    wTrans = surfW * b.transTint * chanW * b.trans;
                    qTrans = rtMax3(wTrans);
                }
            }
            else if (cosi > 0.0f)
            {
                // Total internal reflection: all of it stays inside.
                dTrans = rtNormalize(task.d + HT * (2.0f * cosi));
                if (rtDot(dTrans, Ng) > 0.0f)
                {
                    wTrans = surfW * chanW * b.trans;
                    qTrans = rtMax3(wTrans);
                    tir = true;
                }
            }
        }
    }
#if RT_LEVEL < 1
    if ((m.flags & RT_MF_SKIPINSIDE) && !entering) qSpec = 0.0f;
    if (x && (x->flags & RT_X_REFLDIST) && qSpec > 0.0f)
    {
        // Reflections fade out with distance, to a colour or the background.
        RtHit g;
        float k = rtTrace(s, Pofs, dSpec, x->reflDist, false, g, time) ? 1.0f - g.t / x->reflDist : 0.0f;
        RtVec3 away = (x->flags & RT_X_REFLDISTCOL) ? x->reflDistCol : (s.envCdfW > 0 ? rtSkyRadiance(s, dSpec) : rtBackground(s, dSpec, sx, sy));
        RtVec3 c = wSpec * away * (1.0f - k);
        result = result + c;
        rtAovAdd(aov, catRefl, c, litNext);
        wSpec = wSpec * k; qSpec *= k;
    }
#endif
    if (qSpec < kMinW) qSpec = 0.0f;
    if (qTrans < kMinW) qTrans = 0.0f;
    if (qCoat < kMinW) qCoat = 0.0f;
    if (qDiff < kMinW) qDiff = 0.0f;
    if (qTransl < kMinW) qTransl = 0.0f;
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
        float Q = qDiff + qBehind + qRefr + qRefl + qSpec + qTrans + qTransl + qCoat;
        if (Q <= 0.0f) return;
        float r = rtRand(rng);
        if (RT_L1(b.ldsSeed)) { float u2; rtLds2(b.ldsSeed, b.ldsK, b.ldsPair + 5, r, u2); }
        r *= Q;
        // Walk the cumulative weights (plain compares, no array: an
        // array indexed at run time would live in local memory).
        int pick = -1;
        float qp = 0.0f;
        #define RT_PICK(i, qi) if (pick < 0 || (r >= 0.0f && qi > 0.0f)) { if (qi > 0.0f) { pick = i; qp = qi; r -= qi; } }
        RT_PICK(0, qDiff) RT_PICK(1, qBehind) RT_PICK(2, qRefr) RT_PICK(3, qRefl)
        RT_PICK(4, qSpec) RT_PICK(5, qTrans) RT_PICK(6, qTransl) RT_PICK(7, qCoat)
        #undef RT_PICK
        if (pick < 0) return;
        float scale = Q / qp;
        wDiff = wDiff * scale; wBehind = wBehind * scale; wRefr = wRefr * scale;
        wRefl = wRefl * scale; wSpec = wSpec * scale; wTrans = wTrans * scale;
        wTransl = wTransl * scale; wCoat = wCoat * scale;
        // Russian roulette past the set GI bounces: continue with
        // probability p, brighter by 1/p (unbiased, ends dark paths).
        if (RT_L1(task.giDepth >= s.giBounces && s.giMaxBounces > s.giBounces))
        {
            float pc = rtMinf(0.95f, Q);
            if (rtRand(rng) >= pc) return;
            float inv = 1.0f / pc;
            wDiff = wDiff * inv; wBehind = wBehind * inv; wRefr = wRefr * inv; wRefl = wRefl * inv;
            wSpec = wSpec * inv; wTrans = wTrans * inv; wTransl = wTransl * inv; wCoat = wCoat * inv;
        }
        if (pick != 7) qCoat = 0.0f;
        if (pick != 0) qDiff = 0.0f;
        if (pick != 1) qBehind = 0.0f;
        if (pick != 2) qRefr = 0.0f;
        if (pick != 3) qRefl = 0.0f;
        if (pick != 4) qSpec = 0.0f;
        if (pick != 5) qTrans = 0.0f;
        if (pick != 6) qTransl = 0.0f;
    }

    // Diffuse bounce (cosine-weighted: the cosine and pdf cancel).
    const RtVec3 Pin = P - Ng * s.eps;      // on the other side
    if (qDiff > 0.0f && sink.Room())
    {
        RtVec3 dir;
        if (RT_L1(b.ldsSeed))
        {
            float u1, u2;
            rtLds2(b.ldsSeed, b.ldsK, b.ldsPair + 6, u1, u2);
            dir = rtCosineSample(N, u1, u2);
        }
        else dir = rtCosineSample(N, rtRand(rng), rtRand(rng));
        if (rtDot(dir, Ng) > 0.0f)
        {
            RtRayTask& t = sink.Push();
            rtNextTask(t, task, Pofs, dir, wDiff, travelled, rtMaxf(rtDot(N, dir) * kInvPi, 1e-6f), catDiff, litNext);
            t.giDepth = task.giDepth + 1;
        }
    }

    // Translucency: a diffuse bounce out of the back of the surface.
    if (qTransl > 0.0f && sink.Room())
    {
        RtVec3 dir = rtCosineSample(-N, rtRand(rng), rtRand(rng));
        if (rtDot(dir, Ng) < 0.0f)
        {
            RtRayTask& t = sink.Push();
            rtNextTask(t, task, Pin, dir, wTransl, travelled, rtMaxf(-rtDot(N, dir) * kInvPi, 1e-6f), catDiff, litNext);
            t.giDepth = task.giDepth + 1;
        }
    }

    // Behind a transparent (opacity) surface: continue straight on.
    if (qBehind > 0.0f && sink.Room())
    {
        RtRayTask& t = sink.Push();
        rtNextTask(t, task, Pin, task.d, wBehind, travelled, task.pdfDiffuse, task.cat, taskLit);
        t.layers = task.layers + 1; t.primary = task.primary;
    }

    // Refraction (Raytrace map in the Refraction slot).
    if (qRefr > 0.0f && sink.Room())
    {
        float eta = entering ? 1.0f / rtMaxf(m.ior, 1e-3f) : rtMaxf(m.ior, 1e-3f);
        float cosi = -rtDot(N, task.d);
        float k = 1.0f - eta * eta * (1.0f - cosi * cosi);
        RtRayTask& t = sink.Push();
        // k < 0: total internal reflection
        rtNextTask(t, task, k >= 0.0f ? Pin : Pofs,
                   k >= 0.0f ? rtNormalize(task.d * eta + N * (eta * cosi - sqrtf(k))) : R,
                   wRefr, travelled, 0.0f, catRefr, litNext);
        t.depth = task.depth + 1;
    }

    // PBR glossy reflection.
    if (qSpec > 0.0f && sink.Room())
    {
        RtRayTask& t = sink.Push();
        rtNextTask(t, task, Pofs, dSpec, wSpec, travelled, pdfSpec, catRefl, litNext);
        t.depth = task.depth + 1;
    }

    // PBR transmission (glass), rough if the material is rough.
    if (qTrans > 0.0f && sink.Room())
    {
        RtRayTask& t = sink.Push();
        rtNextTask(t, task, tir ? Pofs : Pin, dTrans, wTrans, travelled, 0.0f, catRefr, litNext);
        t.depth = task.depth + 1;
#if RT_LEVEL < 1
        t.chan = (signed char)chanNext;
        if (m.sssRadius > 0.0f && entering)
        {
            t.sss = 1.0f / m.sssRadius;
            t.sssAlbedo = rtV(rtSssAlbedo1(baseCol.x), rtSssAlbedo1(baseCol.y), rtSssAlbedo1(baseCol.z));
        }
        // Into an absorbing object, or back out into the air.
        if (m.priority > 0 && !tir)
        {
            rtInsideCross(t.inside, mi, entering);
            int fill = rtInsideTop(s, t.inside, -1);
            t.sigma = fill >= 0 && rtHasAbsorb(s.materials[fill]) ? rtAbsorbSigma(s.materials[fill]) : rtV(0.0f, 0.0f, 0.0f);
        }
        else
#endif
        if (rtHasAbsorb(m) && !tir)
            t.sigma = entering ? rtAbsorbSigma(m) : rtV(0.0f, 0.0f, 0.0f);
    }

    // Clear coat reflection (glowing objects and sky counted fully; lights
    // through the coat lobe in rtOneLight).
    if (RT_L1(qCoat > 0.0f) && sink.Room())
    {
        RtRayTask& t = sink.Push();
        rtNextTask(t, task, Pofs, dCoat, wCoat, travelled, -1e6f, catRefl, litNext);
        t.depth = task.depth + 1;
    }

    // Reflection (Raytrace / Reflect-Refract / Flat Mirror map), added
    // on top as in Max's Standard material.
    if (qRefl > 0.0f && sink.Room())
    {
        RtRayTask& t = sink.Push();
        rtNextTask(t, task, Pofs, R, wRefl, travelled, 0.0f, catRefl, litNext);
        t.depth = task.depth + 1;
    }
}

// Firefly clamp on bounce light only (one path segment's contribution).
RT_FUNC RtVec3 rtClampBounce(const RtScene& s, RtVec3 c)
{
    float mx = rtMax3(c * s.exposure);
    return mx > s.indirectClamp ? c * (s.indirectClamp / mx) : c;
}

RT_FUNC void rtShadeRay(const RtScene& s, RtVec3 o, RtVec3 d, float sx, float sy, unsigned int seed,
                        RtVec3& out, float& alpha, RtVec3* aov = 0, float time = 0.5f, int sample = -1)
{
    unsigned int rng = rtHash(seed);

    RtRayTask stack[RT_RAY_STACK];
    int sp = 0;
    rtFirstTask(stack[sp++], o, d, sample);

    RtVec3 result = rtV(0.0f, 0.0f, 0.0f);
    float escaped = 0.0f;      // camera-ray weight that reached the background

    RtStackSink sink;
    sink.st = stack; sink.sp = sp;
    while (sink.sp > 0)
    {
        RtRayTask task = stack[--sink.sp];
        RtHit h;
        bool found = rtTrace(s, task.o, task.d, RT_INF, false, h, time);
        RtVec3 before = result;
        rtShadeTask(s, task, found, h, sx, sy, time, rng, result, escaped, aov, sink);
        if (RT_L1(s.indirectClamp > 0.0f) && task.giDepth > 0) result = before + rtClampBounce(s, result - before);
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

// Sample k of pixel (x, y): the camera ray (o, d), its screen position,
// its random seed and its shutter time.
RT_FUNC void rtCameraSample(const RtScene& s, int x, int y, int aa, int k, RtVec3& o, RtVec3& d,
                            float& sx, float& sy, unsigned int& seed, float& time)
{
    int paths = s.pathsPerSample > 0 ? s.pathsPerSample : 1;
    bool jitter = paths > 1 || s.giEnabled;
    unsigned int pixelSeed = rtHash((unsigned int)(y * 65537 + x) ^ 0x9e3779b9u ^ s.frameSeed);
    int stratum = k / paths;
    int i = stratum % aa, j = stratum / aa;
    seed = rtHash(pixelSeed + (unsigned int)k * 0x85ebca6bu);
    unsigned int jr = seed;
    float jx = jitter ? rtRand(jr) : 0.5f, jy = jitter ? rtRand(jr) : 0.5f;
    sx = x + (i + jx) / aa;
    sy = y + (j + jy) / aa;
    float lu = 0.5f, lv = 0.5f;
    if (s.cam.lensRadius > 0.0f)
    {
        lu = rtRand(jr); lv = rtRand(jr);
        if (RT_L1(s.sampler)) rtLds2(pixelSeed, k, 1000, lu, lv);
    }
    time = s.motionBlur ? rtRand(jr) : 0.5f;
    rtCameraRay(s.cam, sx, sy, o, d, lu, lv, time);
}

// Adds one finished sample (colour c, alpha a, render elements av) to the
// pixel's sums, after exposure and the firefly clamp.
RT_FUNC void rtAddSample(const RtScene& s, RtVec3 c, float a, const RtVec3* av, float* sum, float* aovSum)
{
    // Exposure (Exposure stops in the panel).
    c = c * s.exposure;
    // Clamp extreme samples so a rare bright path doesn't leave a
    // white speck (a common path-tracing safeguard).
    float mx = rtMax3(c), clampK = 1.0f;
    if (mx > s.sampleClamp && s.sampleClamp > 0.0f) clampK = s.sampleClamp / mx;
    c = c * clampK;
    sum[0] += c.x; sum[1] += c.y; sum[2] += c.z; sum[3] += a;
    if (aovSum)
    {
#if RT_LEVEL < 1
        const int na = s.numAov;
#else
        const int na = RT_AOV_COUNT;
#endif
        for (int q = 0; q < na; q++)
        {
            // Ambient occlusion, shadow, velocity: plain numbers.
            RtVec3 v = q == RT_AOV_AO || q == RT_AOV_EXTRA ? av[q] : av[q] * s.exposure * clampK;
            aovSum[q * 3 + 0] += v.x; aovSum[q * 3 + 1] += v.y; aovSum[q * 3 + 2] += v.z;
        }
    }
}

// Adds samples [s0, s1) of pixel (x, y) to sum (rgb + alpha, not yet
// divided). Splitting a pixel's samples across calls gives the same
// result as one call, so the GPU can keep each launch short.
// aovSum (optional): s.numAov x rgb sums for the render elements.
RT_FUNC void rtRenderSamples(const RtScene& s, int x, int y, int aa, int s0, int s1, float* sum,
                             float* aovSum = 0)
{
    for (int k = s0; k < s1; k++)
    {
        RtVec3 o, d, c;
        float sx, sy, time, a;
        unsigned int seed;
        rtCameraSample(s, x, y, aa, k, o, d, sx, sy, seed, time);
        RtVec3 av[RT_LEVEL < 1 ? RT_AOV_MAX : (RT_LEVEL < 2 ? RT_AOV_COUNT : 1)];
        if (RT_L2(aovSum))
            for (int q = 0; q < (RT_LEVEL < 1 ? s.numAov : RT_AOV_COUNT); q++) av[q] = rtV(0.0f, 0.0f, 0.0f);
        rtShadeRay(s, o, d, sx, sy, seed, c, a, RT_L2(aovSum) ? av : 0, time, k);
        rtAddSample(s, c, a, av, sum, RT_L2(aovSum) ? aovSum : 0);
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

// The feature level (RT_LEVEL) a scene needs; host arrays. aov: render elements
// are wanted.
#if RT_LEVEL == 0
inline int rtSceneLevel(const RtScene& s, bool aov)
{
    if (s.mediumDensity > 0.0f || s.aerialDist > 0.0f || s.cloudCover > 0.0f || s.numVolumes > 0 || s.sampler
        || s.indirectClamp > 0.0f || s.giMaxBounces > s.giBounces || s.numLightTree > 0
        || s.numAov > RT_AOV_COUNT || s.inkWidth > 0.0f || s.numLightMask > 0 || s.cam.clipFar > 0.0f || s.cam.pano) return 0;
    for (int i = 0; i < s.numLights; i++)
    {
        const RtLight& L = s.lights[i];
        if ((L.flags & ~RT_LF_ONESIDED) || L.moving || L.projTex >= 0 || L.minDist > 0.0f || L.shDens != 1.0f || rtMax3(L.shColor) > 0.0f) return 0;
    }
    int level = aov || s.aoDist > 0.0f || s.numProcOps > 0 || s.numFogs > 0 || s.numMotions > 0 || s.motionBlur
                || s.numDeformTris > 0 || s.numPhotons > 0 ? 1 : 2;
    for (int i = 0; i < s.numMaterials; i++)
    {
        const RtMaterial& m = s.materials[i];
        if (m.extra || m.mixKind || m.opacFall > 0.0f || (m.flags & ~(RT_MF_ONESIDED | RT_MF_BUMP2D)) || m.refl90 > 0.0f) return 0;
        if (m.model == RT_MODEL_STANDARD) continue;
        if (m.sheen > 0.0f || m.coat > 0.0f || m.sssRadius > 0.0f || m.dispersion > 0.0f || m.priority > 0) return 0;
        if (m.anisotropy > 0.0f) level = 1;
    }
    return level;
}
#endif

#endif // RTCORE_H
