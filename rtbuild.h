/**********************************************************************
    rtbuild.h - CPU-side scene container: BVH builder, texture mip
    chains and size limits, sky and glowing-triangle sampling tables
 **********************************************************************/
#ifndef RTBUILD_H
#define RTBUILD_H

#include <string.h>
#include <vector>
#include <string>
#include "rtcore.h"

struct RtSceneData
{
    std::vector<RtTri>      tris;
    std::vector<RtTriShade> shade;
    std::vector<RtTriUV>    uvs;
    std::vector<RtTriColor> colors;     // empty unless a material needs it
    std::vector<RtTexture>  textures;
    std::vector<unsigned int> texels;
    std::vector<RtBVHNode>  nodes;
    std::vector<RtMaterial> materials;
    std::vector<RtLight>    lights;
    std::vector<RtProcOp>   procOps;    // procedural map programs
    std::vector<RtObject>   objects;    // world -> object transforms
    std::vector<int>        emitTris;   // glowing triangles
    std::vector<float>      emitCdf;
    float                   emitTotal;
    std::vector<float>      iesData;    // IES candela tables
    RtVec3                  exposure;   // camera exposure x white balance
    float                   vignette;
    RtVec3   ambient;
    RtVec3   background;
    RtCamera cam;
    float    eps;
    int      envMode;
    std::vector<float> envTexels;          // float RGB, envW x envH
    int      envW, envH;
    std::vector<float> envMarginal, envConditional;
    int      envCdfW, envCdfH;
    float    aaScale;
    int      maxDepth;
    int      giEnabled, giBounces, lightSamples, pathsPerSample;
    float    skyMult, sampleClamp;
    RtVec3   skyColor;
    bool     hasSkylight;

    RtSceneData() : eps(1e-3f), envMode(RT_ENV_NONE), envW(0), envH(0), envCdfW(0), envCdfH(0),
                    aaScale(1.0f), maxDepth(6), giEnabled(0), giBounces(2), lightSamples(4),
                    pathsPerSample(1), skyMult(1.0f), sampleClamp(0.0f), hasSkylight(false),
                    emitTotal(0.0f), vignette(0.0f)
    {
        exposure = rtV(1.0f, 1.0f, 1.0f);
        ambient = background = skyColor = rtV(0.0f, 0.0f, 0.0f);
        memset(&cam, 0, sizeof(cam));
    }

    // Adds an RGBA8 image (row 0 = top) and builds its mip chain.
    // Returns the texture index.
    int AddTexture(const unsigned int* rgba, int width, int height, int flags);

    // Shrinks textures (drops their top mip levels) so no side exceeds
    // maxSize (0 = no limit) and all texels fit in maxTexels (0 = no
    // limit). Returns how many textures were shrunk; 'log' receives one
    // line per shrunk texture.
    int LimitTextures(int maxSize, size_t maxTexels, std::vector<std::string>* log);

    // Lists glowing triangles for light sampling. Call after BuildBVH.
    void BuildEmitters();

    // Bytes the scene will take on the GPU (geometry, BVH, textures, environment).
    size_t GpuBytes() const;

    // Builds the sky importance-sampling tables from a lat-long envTexels.
    void BuildSkyCdf();

    // Builds the BVH and reorders tris/shade to match. Sets eps.
    void BuildBVH();

    // View of the data for the tracing functions.
    RtScene View() const;
};

#endif
