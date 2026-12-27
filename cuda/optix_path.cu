/**********************************************************************
    GPU Render - the path tracer as an OptiX program (gpurender_optix.dll).

    The same shading code as the CUDA kernel (rtcore.h, pass.h), with the rays
    traced by the RT cores: every hit search, and shadow rays too when all
    materials are opaque (else they need the materials' transparency and use
    the CUDA traversal). Two sizes: __raygen__path0 has every feature,
    __raygen__path2 only the common ones (RT_LEVEL in rtcore.h).
    Compiled to PTX by build_optix.bat and embedded in the DLL.
 **********************************************************************/
#include <optix.h>
#include <math.h>

struct GrPathHead
{
    OptixTraversableHandle handle;
    const int* triBase;         // per instance id: first entry in triMap
    const int* triMap;          // GAS primitive -> RtScene triangle
    const void* scene;          // RtScene in GPU memory
    const void* pass;           // PassParams in GPU memory
    int opaque;                 // all materials block light fully
};

extern "C" __constant__ GrPathHead params;

__device__ __forceinline__ bool rtOptixOpaque() { return params.opaque != 0; }

__device__ __forceinline__ bool rtOptixHit(float ox, float oy, float oz, float dx, float dy, float dz, float tmax,
                                           float& t, float& u, float& v, int& tri, int& inst)
{
    unsigned int pt = __float_as_uint(tmax), pu = 0, pv = 0, ptri = 0xffffffffu, pinst = 0;
    optixTrace(params.handle, make_float3(ox, oy, oz), make_float3(dx, dy, dz), 0.0f, tmax, 0.0f,
               OptixVisibilityMask(255), OPTIX_RAY_FLAG_DISABLE_ANYHIT, 0, 1, 0, pt, pu, pv, ptri, pinst);
    if (ptri == 0xffffffffu) return false;
    t = __uint_as_float(pt); u = __uint_as_float(pu); v = __uint_as_float(pv);
    tri = (int)ptri; inst = (int)pinst - 1;
    return true;
}

__device__ __forceinline__ bool rtOptixBlocked(float ox, float oy, float oz, float dx, float dy, float dz, float tmax)
{
    unsigned int blocked = 1;
    optixTrace(params.handle, make_float3(ox, oy, oz), make_float3(dx, dy, dz), 0.0f, tmax, 0.0f,
               OptixVisibilityMask(255),
               OPTIX_RAY_FLAG_DISABLE_ANYHIT | OPTIX_RAY_FLAG_TERMINATE_ON_FIRST_HIT | OPTIX_RAY_FLAG_DISABLE_CLOSESTHIT,
               0, 1, 1, blocked);
    return blocked != 0;
}

#define RT_OPTIX
#define RT_LEVEL 0
#include "../rtcore.h"
#define RT_NO_INCLUDES
namespace rt2 {
#undef RTCORE_H
#undef RT_LEVEL
#define RT_LEVEL 2
#include "../rtcore.h"
}
#include "pass.h"

template <class Scene> __device__ __forceinline__ void Run()
{
    const uint3 i = optixGetLaunchIndex();
    const PassParams p = *(const PassParams*)params.pass;
    grPassPixel(*(const Scene*)params.scene, p, (int)i.x, (int)i.y);
}

extern "C" __global__ void __raygen__path0() { Run<RtScene>(); }
extern "C" __global__ void __raygen__path2() { Run<rt2::RtScene>(); }

extern "C" __global__ void __closesthit__path()
{
    const float2 b = optixGetTriangleBarycentrics();
    const unsigned int id = optixGetInstanceId();
    optixSetPayload_0(__float_as_uint(optixGetRayTmax()));
    optixSetPayload_1(__float_as_uint(b.x));
    optixSetPayload_2(__float_as_uint(b.y));
    optixSetPayload_3((unsigned int)params.triMap[params.triBase[id] + (int)optixGetPrimitiveIndex()]);
    optixSetPayload_4(id);
}

extern "C" __global__ void __miss__path() {}
extern "C" __global__ void __miss__shadow() { optixSetPayload_0(0u); }
