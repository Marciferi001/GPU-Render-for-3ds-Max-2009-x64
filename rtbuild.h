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
    std::vector<RtCNode>    cnodes;     // nodes as rendered (compact), made by BuildBVH
    std::vector<RtMaterial> materials;
    std::vector<RtLight>    lights;
    std::vector<RtProcOp>   procOps;    // procedural map programs
    std::vector<RtObject>   objects;    // world -> object transforms
    std::vector<int>        emitTris;   // glowing triangles
    std::vector<float>      emitCdf;
    float                   emitTotal;
    std::vector<float>      iesData;    // IES candela tables

    // Instancing. Meshes are object-space triangles shared by instances;
    // they are kept apart (meshTris...) until BuildBVH appends them after
    // the world triangles and builds one BVH per mesh plus a top-level BVH
    // over the instances.
    struct MeshRange { int first, count, root; RtVec3 bmin, bmax; int deform, deformOff; };
    std::vector<RtTri>      meshTris;
    std::vector<RtTri>      meshTrisClose; // shape-changing meshes: triangles at shutter close (else unused)
    std::vector<RtTri>      deformTris;    // built: those triangles, per deforming mesh, in leaf order
    std::vector<RtTriShade> meshShade;
    std::vector<RtTriUV>    meshUvs;
    std::vector<RtTriColor> meshColors;  // empty unless a mesh needs them
    std::vector<MeshRange>  meshes;
    std::vector<RtInstance> instances;
    std::vector<int>        instanceMesh;
    std::vector<RtBVHNode>  tlas;
    std::vector<RtCNode>    ctlas;      // tlas as rendered (compact)
    int                     numWorldTris; // set by BuildBVH
    int                     worldRoot;    // set by BuildBVH (-1 = no world triangles)
    bool                    spatialSplits; // BuildBVH may split large triangles (SBVH)
    int                     bvhDuplicates; // extra triangle references they made
    RtVec3                  exposure;   // exposure multiplier
    RtVec3   ambient;
    RtVec3   background;
    RtCamera cam;
    RtVec3   sceneMin, sceneMax;   // the scene's box (BuildBVH); min > max: empty
    float    eps;
    int      envMode;
    std::vector<float> envTexels;          // float RGB, envW x envH
    int      envW, envH;
    std::vector<float> envMarginal, envConditional;
    int      envCdfW, envCdfH;
    float    aaScale;
    int      maxDepth;
    int      giEnabled, giBounces, lightSamples, pathsPerSample;
    int      lightPicks;           // many lights: lights shadow-tested per shading point (0 = all)
    float    skyMult, sampleClamp;
    RtVec3   skyColor;
    bool     hasSkylight;

    RtSceneData() : eps(1e-3f), envMode(RT_ENV_NONE), envW(0), envH(0), envCdfW(0), envCdfH(0),
                    aaScale(1.0f), maxDepth(6), giEnabled(0), giBounces(2), lightSamples(4), lightPicks(0),
                    pathsPerSample(1), skyMult(1.0f), sampleClamp(0.0f), hasSkylight(false),
                    emitTotal(0.0f), numWorldTris(0), worldRoot(-1), spatialSplits(true), bvhDuplicates(0), motionBlur(0), aoDist(0.0f), frameSeed(0), photonTable(0), photonRadius(0.0f)
    {
        exposure = rtV(1.0f, 1.0f, 1.0f);
        sunDisc = sunDiscDir = rtV(0.0f, 0.0f, 0.0f);
        sunDiscCos = 0.0f;
        extra = lightGroups = fireLit = 0; velScale = 1.0f; inkWidth = 0.0f; inkCos = -1.0f;
        inkColor = rtV(0.0f, 0.0f, 0.0f);
        giMaxBounces = 0; aerialDist = 0.0f;
        indirectClamp = 0.0f; sampler = 0;
        cloudCover = 0.0f; cloudBase = 1200.0f; cloudTop = 3000.0f; cloudSize = 1500.0f; cloudDensity = 0.02f; cloudMetres = 1.0f;
        cloudOffset = cloudSunDir = cloudSunCol = rtV(0.0f, 0.0f, 0.0f);
        mediumDensity = 0.0f; mediumAlbedo = rtV(0.9f, 0.9f, 0.9f); mediumG = 0.6f; mediumMaxDist = 0.0f;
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

    // Block-compresses textures (BC1, or BC3 where there is transparency):
    // 8x / 4x less memory. keep[i] != 0: leave texture i as it is (normal
    // and bump maps). Returns how many were compressed.
    int CompressTextures(const std::vector<unsigned char>& keep);

    // Lists glowing triangles for light sampling. Call after BuildBVH.
    void BuildEmitters();

    // Bytes the scene will take on the GPU (geometry, BVH, textures, environment).
    size_t GpuBytes() const;

    // Builds the sky importance-sampling tables from a lat-long envTexels.
    void BuildSkyCdf();

    // Adds a mesh for instancing (object-space triangles; colors may be
    // empty). Returns its index.
    // close (optional): the mesh's triangles at shutter close, for objects
    // that change shape (motion blur); t holds them at shutter open.
    int AddMesh(const std::vector<RtTri>& t, const std::vector<RtTriShade>& sh,
                const std::vector<RtTriUV>& uv, const std::vector<RtTriColor>& col,
                const std::vector<RtTri>* close = 0);
    float aoDist;                  // ambient occlusion element: ray length (0 = off)
    // Caustics (RtScene::photons), made by BuildPhotons.
    std::vector<RtPhoton> photons;
    std::vector<int>      photonCells;
    int                   photonTable;
    float                 photonRadius;
    // Caustics: sends 'count' photons from the lights towards the glass and
    // mirror objects (after BuildBVH) and keeps those that reach a diffuse
    // surface through them. radius: of the gather (0 = 2% of the size of
    // those objects). Returns the photons kept (0: no such objects, or no
    // lights); sent and radius say how many went out and the radius used.
    int BuildPhotons(int count, float radius, unsigned int seed, int& sent, float& radiusUsed);
    unsigned int frameSeed;        // animation: noise pattern per frame (0 = still)
    RtVec3 sunDisc, sunDiscDir;    // mr Physical Sky sun disc (RtScene::sunDisc)
    float  sunDiscCos;
    int    giMaxBounces;           // RtScene::giMaxBounces (Russian roulette)
    float  aerialDist;             // RtScene::aerialDist
    float  mediumDensity, mediumG, mediumMaxDist;   // RtScene::medium*
    RtVec3 mediumAlbedo;
    float  indirectClamp;          // RtScene::indirectClamp
    int    sampler;                // RtScene::sampler
    float  cloudCover, cloudBase, cloudTop, cloudSize, cloudDensity, cloudMetres;   // RtScene::cloud*
    RtVec3 cloudOffset, cloudSunDir, cloudSunCol;
    std::vector<RtFog> fogs;       // Max Fog effects (at most RT_MAX_FOGS used)

    // Voxel volumes (smoke, fire). AddVolume takes nx x ny x nz voxels of two
    // bytes (density, heat; x fastest, z slowest); v holds the look and the
    // world -> voxel transform, the rest of it is filled in.
    std::vector<RtVolume> volumes;
    std::vector<unsigned char> volData;
    bool AddVolume(RtVolume v, const std::vector<unsigned char>& voxels, int nx, int ny, int nz);

    // Many lights: builds the tree that picks them (RtScene::lightTree) when
    // there are at least minLights; call once the lights are complete.
    std::vector<RtLightNode> lightTree;
    std::vector<int> lightDistant;
    void BuildLightTree(int minLights = 512);

    // Exclude / Include lists (RtScene::lightMask); 3.0 scene settings, as in RtScene.
    std::vector<unsigned int> lightMask;
    int    extra, lightGroups, fireLit;     // lightGroups: images of the light mixer (0 = off)
    float  velScale, inkWidth, inkCos;
    RtVec3 inkColor;

    // Fire as light: up to eight lights per volume, and one per Fire Effect gizmo,
    // that shine as brightly as the fire itself. mult: brightness; mixer: give them
    // an image of their own in the light mixer. Returns how many were added.
    int AddFireLights(float mult, bool mixer);

    // Places mesh 'mesh' with the object -> world transform o2w (3x4,
    // as rtXform) and its inverse w2o; 'object' indexes objects.
    void AddInstance(int mesh, const float* o2w, const float* w2o, int object, int tag = -1, int motion = -1);

    // Motion blur: an instance's object -> world transforms (3x4, as
    // rtXform) at shutter open, middle and close. Returns the index to
    // pass to AddInstance.
    std::vector<RtVec3> firePts;            // glowing spots of fire (AddFireLights)
    std::vector<RtMatExtra> matExtra;       // (RtMaterial::extra - 1)
    std::vector<RtInstMotion> motions;
    int AddMotion(const float* o2wOpen, const float* o2wMid, const float* o2wClose);
    int motionBlur;               // random ray times in the shutter

    // Render elements: per Max object ("tag", in RtTriShade / RtInstance)
    // its G-buffer ID and wire colour; per material its G-buffer
    // (effects channel) ID. Host only.
    std::vector<int>          tagGbuf;
    std::vector<unsigned int> tagWire;
    std::vector<int>          matGbuf;
    std::vector<void*>        tagNode;      // the object itself (INode*)
    std::vector<std::string>  groupNames;   // light mixer: the light of each image
    std::vector<void*>        groupNodes;   // ... (INode*, NULL: several, or fire)
    int AddTag(int gbuf, unsigned int wire, void* node = 0)
    {
        tagGbuf.push_back(gbuf); tagWire.push_back(wire); tagNode.push_back(node);
        return (int)tagGbuf.size() - 1;
    }

    // Builds the BVHs (world, each mesh, instances) and reorders the
    // triangle data to match. Sets eps.
    void BuildBVH();

    // View of the data for the tracing functions.
    RtScene View() const;
};

// BVH cache (ActiveShade): while on, BuildBVH keeps every triangle range it
// builds (the world triangles, each mesh) and reuses it when the next
// build has a range with the same triangles - only the top level over the
// instances is built again. Entries not used by the latest build are
// dropped. RtBvhCacheClear() frees it.
extern bool gRtBvhCache;
void RtBvhCacheClear();

// Voxel files (.grv, written by the Blender script): "GRV1", int nx, ny, nz,
// float box min xyz and max xyz (metres), then the voxels as in AddVolume.
// Returns NULL, or what is wrong.
const char* RtReadGrv(const char* path, std::vector<unsigned char>& voxels, int n[3], float box[6]);

// Smoke from particles: n points (xyz each, any units) become voxels of side
// 'voxel' (made larger if there would be more than maxVoxels). Each is a soft
// ball of radius radii[i]; heat[i] (0..1, may be NULL) becomes the heat.
// Out: the grid size and its lower corner. False: nothing to do.
bool RtVoxelizePoints(const float* xyz, const float* radii, const float* heat, int n, float& voxel, int maxVoxels,
                      std::vector<unsigned char>& voxels, int dim[3], float origin[3]);

#endif
