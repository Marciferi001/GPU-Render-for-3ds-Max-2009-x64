/**********************************************************************
    GPU Render - OptiX programs (gpurender_optix.dll only).

    Wavefront mode's hit search (WfExtend in gpukernel.cu) on the RT cores:
    one launch per queue of rays, closest hit of each, written as the same
    RtHit records WfShade reads. Compiled to PTX (build_optix.bat) and
    embedded in the DLL.

    Kept free of rtcore.h: the ray queue is read through byte offsets the
    host passes in, and RtHit is mirrored (gpukernel.cu checks the size).
 **********************************************************************/
#include <optix.h>

struct GrOptixHit { float t, u, v; int tri, inst; float time; };   // = RtHit

struct GrOptixParams
{
    OptixTraversableHandle handle;
    const char* rays;           // WfRay queue
    int stride, offO, offD, offTime;
    GrOptixHit* hit;
    int n;
    const int* triBase;         // per instance id: first entry in triMap
    const int* triMap;          // GAS primitive -> RtScene triangle
};

extern "C" __constant__ GrOptixParams params;

extern "C" __global__ void __raygen__extend()
{
    const int i = (int)optixGetLaunchIndex().x;
    if (i >= params.n) return;
    const char* r = params.rays + (size_t)i * params.stride;
    const float* o = (const float*)(r + params.offO);
    const float* d = (const float*)(r + params.offD);
    const float time = *(const float*)(r + params.offTime);
    unsigned int t = __float_as_uint(1e30f), u = 0, v = 0, tri = 0xffffffffu, inst = 0;
    optixTrace(params.handle, make_float3(o[0], o[1], o[2]), make_float3(d[0], d[1], d[2]),
               0.0f, 1e30f, 0.0f, OptixVisibilityMask(255),
               OPTIX_RAY_FLAG_DISABLE_ANYHIT, 0, 1, 0, t, u, v, tri, inst);
    GrOptixHit h;
    h.t = __uint_as_float(t); h.u = __uint_as_float(u); h.v = __uint_as_float(v);
    h.tri = (int)tri;                       // -1: missed
    h.inst = (int)inst - 1;                 // instance id 0 = world triangles
    h.time = time;
    params.hit[i] = h;
}

extern "C" __global__ void __closesthit__extend()
{
    const float2 b = optixGetTriangleBarycentrics();      // = Moller-Trumbore u, v (v1 = v0+e1, v2 = v0+e2)
    const unsigned int id = optixGetInstanceId();
    optixSetPayload_0(__float_as_uint(optixGetRayTmax()));
    optixSetPayload_1(__float_as_uint(b.x));
    optixSetPayload_2(__float_as_uint(b.y));
    optixSetPayload_3((unsigned int)params.triMap[params.triBase[id] + (int)optixGetPrimitiveIndex()]);
    optixSetPayload_4(id);
}

extern "C" __global__ void __miss__extend()
{
}
