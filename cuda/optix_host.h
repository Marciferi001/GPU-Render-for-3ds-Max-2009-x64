/**********************************************************************
    GPU Render - OptiX host side (gpurender_optix.dll, built with
    -DGR_OPTIX; included by gpukernel.cu after the wavefront structs).

    Per device: an OptiX context, the pipeline of optix_programs.cu, one
    triangle GAS per BVH (the world's and each instanced mesh's) and an
    IAS over them. Used for wavefront mode's hit search; everything else
    (shading, shadow rays) still runs in the CUDA kernels.

    Not used (the CUDA traversal is) for motion blur, or when OptiX can't
    start (driver older than R570: OptiX 9.0).
 **********************************************************************/
#include <optix.h>
#include <optix_stubs.h>
#include <optix_function_table_definition.h>
#include <map>
#include <vector>
#include <string>
#include <stddef.h>
#include "build/optix_programs_ptx.h"      // grOptixPtx (bin2c of optix_programs.ptx)

struct GrOptixHit { float t, u, v; int tri, inst; float time; };
static_assert(sizeof(GrOptixHit) == sizeof(RtHit), "GrOptixHit must match RtHit");

struct GrOptixParams
{
    OptixTraversableHandle handle;
    const char* rays;
    int stride, offO, offD, offTime;
    GrOptixHit* hit;
    int n;
    const int* triBase;
    const int* triMap;
};

template <class T> struct alignas(OPTIX_SBT_RECORD_ALIGNMENT) GrSbtRecord
{
    char header[OPTIX_SBT_RECORD_HEADER_SIZE];
    T data;
};

struct GrOptix
{
    OptixDeviceContext ctx;
    OptixModule module;
    OptixProgramGroup pgRaygen, pgMiss, pgHit;
    OptixPipeline pipeline;
    OptixShaderBindingTable sbt;
    OptixTraversableHandle ias;
    std::vector<void*> allocs;
    GrOptixParams* dParams;
    GrOptixParams params;
    std::string error;

    GrOptix() : ctx(0), module(0), pgRaygen(0), pgMiss(0), pgHit(0), pipeline(0), ias(0), dParams(NULL)
    {
        memset(&sbt, 0, sizeof(sbt));
        memset(&params, 0, sizeof(params));
    }
    ~GrOptix()
    {
        if (pipeline) optixPipelineDestroy(pipeline);
        if (pgRaygen) optixProgramGroupDestroy(pgRaygen);
        if (pgMiss) optixProgramGroupDestroy(pgMiss);
        if (pgHit) optixProgramGroupDestroy(pgHit);
        if (module) optixModuleDestroy(module);
        if (ctx) optixDeviceContextDestroy(ctx);
        for (size_t i = 0; i < allocs.size(); i++) cudaFree(allocs[i]);
    }

    void* Alloc(size_t bytes)
    {
        void* p = NULL;
        if (cudaMalloc(&p, bytes ? bytes : 16) != cudaSuccess) return NULL;
        allocs.push_back(p);
        return p;
    }
    template <class T> T* Put(const T* host, size_t count)
    {
        T* p = (T*)Alloc(count * sizeof(T));
        if (p && count) cudaMemcpy(p, host, count * sizeof(T), cudaMemcpyHostToDevice);
        return p;
    }
    bool Ok(OptixResult r, const char* what)
    {
        if (r == OPTIX_SUCCESS) return true;
        error = std::string(what) + ": " + optixGetErrorName(r);
        return false;
    }

    // Triangles under BVH node 'root', in leaf order.
    static void Collect(const RtScene& s, int root, std::vector<int>& out)
    {
        std::vector<int> stack(1, root);
        while (!stack.empty())
        {
            const RtCNode& n = s.nodes[stack.back()];
            stack.pop_back();
            if (n.left >= 0)
            {
                if (n.lcount > 0) for (int i = n.left; i < n.left + n.lcount; i++) out.push_back(i);
                else stack.push_back(n.left);
            }
            if (n.right >= 0)
            {
                if (n.rcount > 0) for (int i = n.right; i < n.right + n.rcount; i++) out.push_back(i);
                else stack.push_back(n.right);
            }
        }
    }

    // Builds an acceleration structure; returns its handle (0 on failure).
    OptixTraversableHandle BuildAS(const OptixBuildInput& in)
    {
        OptixAccelBuildOptions o;
        memset(&o, 0, sizeof(o));
        o.buildFlags = OPTIX_BUILD_FLAG_PREFER_FAST_TRACE;
        o.operation = OPTIX_BUILD_OPERATION_BUILD;
        OptixAccelBufferSizes sz;
        if (!Ok(optixAccelComputeMemoryUsage(ctx, &o, &in, 1, &sz), "optixAccelComputeMemoryUsage")) return 0;
        void* temp = NULL;
        if (cudaMalloc(&temp, sz.tempSizeInBytes ? sz.tempSizeInBytes : 16) != cudaSuccess) { error = "out of GPU memory (OptiX build)"; return 0; }
        void* out = Alloc(sz.outputSizeInBytes);
        OptixTraversableHandle h = 0;
        bool ok = out && Ok(optixAccelBuild(ctx, 0, &o, &in, 1, (CUdeviceptr)temp, sz.tempSizeInBytes,
                                            (CUdeviceptr)out, sz.outputSizeInBytes, &h, NULL, 0), "optixAccelBuild");
        cudaDeviceSynchronize();
        cudaFree(temp);
        if (!out && error.empty()) error = "out of GPU memory (OptiX build)";
        return ok ? h : 0;
    }

    // Host scene (for the triangles and BVH structure). False: use the
    // CUDA traversal (error says why, empty if OptiX simply doesn't apply).
    bool Init(const RtScene& s)
    {
        if (s.numMotions > 0 || s.deformTris) return false;          // motion blur: CUDA traversal
        if (!Ok(optixInit(), "OptiX not available (needs driver R570 or newer)")) return false;
        cudaFree(0);                                                // make the CUDA context current
        OptixDeviceContextOptions co;
        memset(&co, 0, sizeof(co));
        if (!Ok(optixDeviceContextCreate(0, &co, &ctx), "optixDeviceContextCreate")) return false;

        // Pipeline.
        OptixModuleCompileOptions mo;
        memset(&mo, 0, sizeof(mo));
        mo.optLevel = OPTIX_COMPILE_OPTIMIZATION_DEFAULT;
        mo.debugLevel = OPTIX_COMPILE_DEBUG_LEVEL_NONE;
        OptixPipelineCompileOptions po;
        memset(&po, 0, sizeof(po));
        po.traversableGraphFlags = OPTIX_TRAVERSABLE_GRAPH_FLAG_ALLOW_SINGLE_LEVEL_INSTANCING;
        po.numPayloadValues = 5;
        po.numAttributeValues = 2;
        po.exceptionFlags = OPTIX_EXCEPTION_FLAG_NONE;
        po.pipelineLaunchParamsVariableName = "params";
        po.usesPrimitiveTypeFlags = (unsigned int)OPTIX_PRIMITIVE_TYPE_FLAGS_TRIANGLE;
        char log[2048];
        size_t logLen = sizeof(log);
        if (!Ok(optixModuleCreate(ctx, &mo, &po, (const char*)grOptixPtx, strlen((const char*)grOptixPtx), log, &logLen, &module), "optixModuleCreate"))
            return false;
        OptixProgramGroupOptions go;
        memset(&go, 0, sizeof(go));
        OptixProgramGroupDesc d[3];
        memset(d, 0, sizeof(d));
        d[0].kind = OPTIX_PROGRAM_GROUP_KIND_RAYGEN;
        d[0].raygen.module = module; d[0].raygen.entryFunctionName = "__raygen__extend";
        d[1].kind = OPTIX_PROGRAM_GROUP_KIND_MISS;
        d[1].miss.module = module; d[1].miss.entryFunctionName = "__miss__extend";
        d[2].kind = OPTIX_PROGRAM_GROUP_KIND_HITGROUP;
        d[2].hitgroup.moduleCH = module; d[2].hitgroup.entryFunctionNameCH = "__closesthit__extend";
        logLen = sizeof(log);
        if (!Ok(optixProgramGroupCreate(ctx, &d[0], 1, &go, log, &logLen, &pgRaygen), "optixProgramGroupCreate")) return false;
        logLen = sizeof(log);
        if (!Ok(optixProgramGroupCreate(ctx, &d[1], 1, &go, log, &logLen, &pgMiss), "optixProgramGroupCreate")) return false;
        logLen = sizeof(log);
        if (!Ok(optixProgramGroupCreate(ctx, &d[2], 1, &go, log, &logLen, &pgHit), "optixProgramGroupCreate")) return false;
        OptixProgramGroup groups[3] = { pgRaygen, pgMiss, pgHit };
        OptixPipelineLinkOptions lo;
        memset(&lo, 0, sizeof(lo));
        lo.maxTraceDepth = 1;
        logLen = sizeof(log);
        if (!Ok(optixPipelineCreate(ctx, &po, &lo, groups, 3, log, &logLen, &pipeline), "optixPipelineCreate")) return false;
        if (!Ok(optixPipelineSetStackSize(pipeline, 0, 0, 1024, 2), "optixPipelineSetStackSize")) return false;

        // Shader binding table: one record each, no data.
        GrSbtRecord<int> rec[3];
        memset(rec, 0, sizeof(rec));
        optixSbtRecordPackHeader(pgRaygen, &rec[0]);
        optixSbtRecordPackHeader(pgMiss, &rec[1]);
        optixSbtRecordPackHeader(pgHit, &rec[2]);
        GrSbtRecord<int>* dRec = Put(rec, 3);
        if (!dRec) { error = "out of GPU memory (OptiX)"; return false; }
        sbt.raygenRecord = (CUdeviceptr)&dRec[0];
        sbt.missRecordBase = (CUdeviceptr)&dRec[1];
        sbt.missRecordStrideInBytes = sizeof(GrSbtRecord<int>);
        sbt.missRecordCount = 1;
        sbt.hitgroupRecordBase = (CUdeviceptr)&dRec[2];
        sbt.hitgroupRecordStrideInBytes = sizeof(GrSbtRecord<int>);
        sbt.hitgroupRecordCount = 1;

        // One GAS per BVH root (world, and each mesh shared by instances).
        std::map<int, OptixTraversableHandle> gasOf;
        std::map<int, int> baseOf;
        std::vector<int> triMap;
        std::vector<int> roots;
        if (s.worldRoot >= 0) roots.push_back(s.worldRoot);
        for (int k = 0; k < s.numInstances; k++) roots.push_back(s.instances[k].root);
        for (size_t r = 0; r < roots.size(); r++)
        {
            int root = roots[r];
            if (root < 0 || gasOf.count(root)) continue;
            std::vector<int> tris;
            Collect(s, root, tris);
            gasOf[root] = 0;
            baseOf[root] = (int)triMap.size();
            if (tris.empty()) continue;
            std::vector<float> v(tris.size() * 9);
            for (size_t i = 0; i < tris.size(); i++)
            {
                const RtTri& t = s.tris[tris[i]];
                float* p = &v[i * 9];
                p[0] = t.v0.x; p[1] = t.v0.y; p[2] = t.v0.z;
                p[3] = t.v0.x + t.e1.x; p[4] = t.v0.y + t.e1.y; p[5] = t.v0.z + t.e1.z;
                p[6] = t.v0.x + t.e2.x; p[7] = t.v0.y + t.e2.y; p[8] = t.v0.z + t.e2.z;
            }
            float* dv = Put(&v[0], v.size());
            if (!dv) { error = "out of GPU memory (OptiX)"; return false; }
            CUdeviceptr vb = (CUdeviceptr)dv;
            unsigned int flags = OPTIX_GEOMETRY_FLAG_DISABLE_ANYHIT;
            OptixBuildInput in;
            memset(&in, 0, sizeof(in));
            in.type = OPTIX_BUILD_INPUT_TYPE_TRIANGLES;
            in.triangleArray.vertexFormat = OPTIX_VERTEX_FORMAT_FLOAT3;
            in.triangleArray.vertexStrideInBytes = 12;
            in.triangleArray.numVertices = (unsigned int)(tris.size() * 3);
            in.triangleArray.vertexBuffers = &vb;
            in.triangleArray.flags = &flags;
            in.triangleArray.numSbtRecords = 1;
            OptixTraversableHandle h = BuildAS(in);
            if (!h) return false;
            gasOf[root] = h;
            triMap.insert(triMap.end(), tris.begin(), tris.end());
        }

        // IAS: instance id 0 = world, k + 1 = RtInstance k.
        std::vector<OptixInstance> inst;
        std::vector<int> triBase(s.numInstances + 1, 0);
        static const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
        for (int k = -1; k < s.numInstances; k++)
        {
            int root = k < 0 ? s.worldRoot : s.instances[k].root;
            if (root < 0 || !gasOf[root]) continue;
            OptixInstance oi;
            memset(&oi, 0, sizeof(oi));
            memcpy(oi.transform, k < 0 ? identity : s.instances[k].o2w, sizeof(oi.transform));
            oi.instanceId = (unsigned int)(k + 1);
            oi.visibilityMask = 255;
            oi.flags = OPTIX_INSTANCE_FLAG_DISABLE_ANYHIT;
            oi.traversableHandle = gasOf[root];
            inst.push_back(oi);
            triBase[k + 1] = baseOf[root];
        }
        if (inst.empty()) return false;                 // nothing to trace
        OptixInstance* dInst = Put(&inst[0], inst.size());
        if (!dInst) { error = "out of GPU memory (OptiX)"; return false; }
        OptixBuildInput in;
        memset(&in, 0, sizeof(in));
        in.type = OPTIX_BUILD_INPUT_TYPE_INSTANCES;
        in.instanceArray.instances = (CUdeviceptr)dInst;
        in.instanceArray.numInstances = (unsigned int)inst.size();
        ias = BuildAS(in);
        if (!ias) return false;

        params.handle = ias;
        params.triBase = Put(&triBase[0], triBase.size());
        params.triMap = Put(&triMap[0], triMap.size());
        dParams = (GrOptixParams*)Alloc(sizeof(GrOptixParams));
        if (!params.triBase || !params.triMap || !dParams) { error = "out of GPU memory (OptiX)"; return false; }
        params.stride = (int)sizeof(WfRay);
        params.offO = (int)(offsetof(WfRay, t) + offsetof(RtRayTask, o));
        params.offD = (int)(offsetof(WfRay, t) + offsetof(RtRayTask, d));
        params.offTime = (int)offsetof(WfRay, time);
        return true;
    }

    // WfExtend on the RT cores: closest hits of queue 'cur' (n rays).
    cudaError_t Extend(WfBuffers& w, int cur, int n)
    {
        params.rays = (const char*)w.q[cur];
        params.hit = (GrOptixHit*)w.hit;
        params.n = n;
        cudaMemcpy(dParams, &params, sizeof(params), cudaMemcpyHostToDevice);
        OptixResult r = optixLaunch(pipeline, 0, (CUdeviceptr)dParams, sizeof(GrOptixParams), &sbt, (unsigned int)n, 1, 1);
        return r == OPTIX_SUCCESS ? cudaGetLastError() : cudaErrorLaunchFailure;
    }
};
