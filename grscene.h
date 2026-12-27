/**********************************************************************
    grscene.h - GPU Render scene files (.grs)

    An exported scene (RtScene and its arrays) plus the render settings,
    written by the plugin (GPURender.saveScene) and read by grtest.exe, so a
    back-end DLL can be tested without 3ds Max. Only plain C++ (VS2005 too).
    The file holds this build's struct sizes: a file from a build with a
    different layout is refused, not misread.
 **********************************************************************/
#ifndef GRSCENE_H
#define GRSCENE_H
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include "grc_api.h"

#define GRS_MAGIC  0x31535247u   // "GRS1"
#define GRS_ARRAYS 31

struct GrsSettings
{
    int   width, height, aa;
    float noise;
    int   bucketMode, bucketRows, wavefront;
    float timeLimit;
};

// Every array of a scene: where its pointer is and how many bytes it holds.
inline void grsArrays(RtScene& s, const void** ptr[GRS_ARRAYS], size_t bytes[GRS_ARRAYS])
{
    int k = 0;
#define GRS_A(p, n) ptr[k] = (const void**)&s.p; bytes[k] = s.p ? (size_t)(n) * sizeof(*s.p) : 0; k++;
    GRS_A(tris, s.numTris)            GRS_A(shade, s.numTris)          GRS_A(uvs, s.numTris)
    GRS_A(colors, s.numTris)          GRS_A(nodes, s.numNodes)         GRS_A(materials, s.numMaterials)
    GRS_A(lights, s.numLights)        GRS_A(textures, s.numTextures)   GRS_A(texels, s.numTexels)
    GRS_A(procOps, s.numProcOps)      GRS_A(objects, s.numObjects)     GRS_A(instances, s.numInstances)
    GRS_A(tlas, s.numTlas)            GRS_A(motions, s.numMotions)     GRS_A(deformTris, s.numDeformTris)
    GRS_A(emitTris, s.numEmit)        GRS_A(emitCdf, s.numEmit + 1)    GRS_A(iesData, s.numIesData)
    GRS_A(envTexels, (size_t)s.envW * s.envH * 3)
    GRS_A(envMarginal, s.envCdfH + 1) GRS_A(envConditional, (size_t)s.envCdfH * (s.envCdfW + 1))
    GRS_A(photons, s.numPhotons)      GRS_A(photonCells, s.photonTable + 1)
    GRS_A(volumes, s.numVolumes)      GRS_A(volData, s.numVolData)
    GRS_A(lightTree, s.numLightTree)  GRS_A(lightDistant, s.numLightDistant)
    GRS_A(lightMask, s.numLightMask)  GRS_A(matExtra, s.numMatExtra)
    GRS_A(fogs, s.numFogs)            GRS_A(firePts, s.numFirePts)
#undef GRS_A
}

// Returns NULL, or what went wrong.
inline const char* grsSave(const char* path, const RtScene& scene, const GrsSettings& set)
{
    FILE* f = fopen(path, "wb");
    if (!f) return "can't create the file";
    unsigned head[2 + GRC_LAYOUT_COUNT];
    head[0] = GRS_MAGIC; head[1] = GRC_API_VERSION;
    grcLayoutSizes(head + 2);
    RtScene s = scene;
    const void** ptr[GRS_ARRAYS];
    size_t bytes[GRS_ARRAYS];
    grsArrays(s, ptr, bytes);
    bool ok = fwrite(head, sizeof(head), 1, f) == 1 && fwrite(&set, sizeof(set), 1, f) == 1
           && fwrite(&s, sizeof(s), 1, f) == 1;
    for (int k = 0; ok && k < GRS_ARRAYS; k++)
    {
        unsigned long long n = bytes[k];
        ok = fwrite(&n, sizeof(n), 1, f) == 1 && (n == 0 || fwrite(*ptr[k], (size_t)n, 1, f) == 1);
    }
    ok = fclose(f) == 0 && ok;
    return ok ? NULL : "can't write the file (disk full?)";
}

// A loaded scene: its arrays live in data, scene points into them.
struct GrsFile
{
    RtScene scene;
    GrsSettings set;
    std::vector<char> data[GRS_ARRAYS];
};

inline const char* grsLoad(const char* path, GrsFile& out)
{
    FILE* f = fopen(path, "rb");
    if (!f) return "can't open the file";
    unsigned head[2 + GRC_LAYOUT_COUNT], mine[GRC_LAYOUT_COUNT];
    grcLayoutSizes(mine);
    const char* err = NULL;
    if (fread(head, sizeof(head), 1, f) != 1 || head[0] != GRS_MAGIC) err = "not a GPU Render scene file";
    else if (head[1] != GRC_API_VERSION || memcmp(head + 2, mine, sizeof(mine)) != 0)
        err = "made by a different GPU Render version (interface or struct layout differs)";
    else if (fread(&out.set, sizeof(out.set), 1, f) != 1 || fread(&out.scene, sizeof(out.scene), 1, f) != 1)
        err = "the file is cut short";
    const void** ptr[GRS_ARRAYS];
    size_t bytes[GRS_ARRAYS];
    if (!err) grsArrays(out.scene, ptr, bytes);
    for (int k = 0; !err && k < GRS_ARRAYS; k++)
    {
        unsigned long long n = 0;
        if (fread(&n, sizeof(n), 1, f) != 1 || n > 0x7fffffffull) { err = "the file is cut short"; break; }
        out.data[k].resize((size_t)n);
        if (n && fread(&out.data[k][0], (size_t)n, 1, f) != 1) { err = "the file is cut short"; break; }
        *ptr[k] = n ? (const void*)&out.data[k][0] : NULL;
    }
    fclose(f);
    return err;
}

// A checksum of the image as 8-bit sRGB-ish (gamma 2.2) RGB, and its mean
// brightness (0..1). Cards of different generations round differently, so
// the checksum is equal on the same card type; compare the mean across them.
inline unsigned grsChecksum(const float* rgba, int w, int h, double& mean)
{
    unsigned hash = 2166136261u;
    double sum = 0.0;
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int c = 0; c < 3; c++)
        {
            float v = rgba[i * 4 + c];
            v = v <= 0.0f ? 0.0f : (v >= 1.0f ? 1.0f : v);
            unsigned char b = (unsigned char)(255.0 * pow((double)v, 1.0 / 2.2) + 0.5);
            sum += b;
            hash = (hash ^ b) * 16777619u;
        }
    mean = sum / (255.0 * 3.0 * (double)w * h);
    return hash;
}

#ifdef _WIN32
// The CUDA version the installed NVIDIA driver supports (e.g. 9010 = 9.1),
// 0 if there is no NVIDIA driver.
inline int grsDriverCuda()
{
    HMODULE m = LoadLibraryA("nvcuda.dll");
    if (!m) return 0;
    typedef int (__stdcall *VerFn)(int*);
    VerFn fn = (VerFn)GetProcAddress(m, "cuDriverGetVersion");
    int v = 0;
    if (!fn || fn(&v) != 0) v = 0;
    return v;
}
#endif

#endif
