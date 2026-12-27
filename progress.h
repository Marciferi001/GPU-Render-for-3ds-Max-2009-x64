/**********************************************************************
    progress.h - a stopped render kept to go on with later

    The state of every pixel (GrcState) with a key of the scene it belongs to:
    in memory, and in a file, so it also survives closing Max.
 **********************************************************************/
#ifndef GR_PROGRESS_H
#define GR_PROGRESS_H
#include <stdio.h>
#include <string.h>
#include <vector>
#include "grscene.h"

typedef unsigned long long GrKey;

inline GrKey grHash(const void* data, size_t bytes, GrKey h = 14695981039346656037ull)
{
    const unsigned char* p = (const unsigned char*)data;
    for (; bytes >= 8; bytes -= 8, p += 8)
    {
        GrKey v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 1099511628211ull;
        h ^= h >> 32;
    }
    for (; bytes; bytes--, p++) h = (h ^ *p) * 1099511628211ull;
    return h;
}

// The same scene, view and quality settings give the same key.
inline GrKey grSceneKey(const RtScene& scene, int w, int h, int aa, float noise, bool aov)
{
    RtScene s = scene;
    const void** ptr[GRS_ARRAYS];
    size_t bytes[GRS_ARRAYS];
    grsArrays(s, ptr, bytes);
    GrKey k = GRC_API_VERSION;
    for (int i = 0; i < GRS_ARRAYS; i++)
    {
        if (bytes[i]) k = grHash(*ptr[i], bytes[i], k);
        *ptr[i] = NULL;
    }
    k = grHash(&s, sizeof(s), k);
    int set[4] = { w, h, aa, aov ? 1 : 0 };
    k = grHash(set, sizeof(set), k);
    return grHash(&noise, sizeof(noise), k);
}

struct GrProgress
{
    GrKey key;
    int w, h;
    std::vector<float> accum, lumSq, aov;
    std::vector<int> count;
    GrProgress() : key(0), w(0), h(0) {}

    void Clear() { *this = GrProgress(); }
    void Size(int W, int H, int numAov)       // numAov: images per pixel, 0 = none
    {
        size_t n = (size_t)W * H;
        w = W; h = H;
        accum.assign(n * 4, 0.0f); lumSq.assign(n, 0.0f); count.assign(n, 0);
        aov.assign(n * numAov * 3, 0.0f);
    }
    // Samples taken, in % of total samples a pixel (finished pixels count fully).
    double Percent(int total) const
    {
        double s = 0.0;
        for (size_t i = 0; i < count.size(); i++) s += count[i] < 0 ? total : count[i];
        return count.empty() ? 0.0 : 100.0 * s / ((double)count.size() * total);
    }
    bool Save(const char* path) const
    {
        FILE* f = fopen(path, "wb");
        if (!f) return false;
        const int head[4] = { 0x31505247, w, h, aov.empty() ? 0 : 1 };      // "GRP1"
        bool ok = fwrite(head, sizeof(head), 1, f) == 1 && fwrite(&key, sizeof(key), 1, f) == 1
               && fwrite(&accum[0], accum.size() * 4, 1, f) == 1 && fwrite(&lumSq[0], lumSq.size() * 4, 1, f) == 1
               && fwrite(&count[0], count.size() * 4, 1, f) == 1
               && (aov.empty() || fwrite(&aov[0], aov.size() * 4, 1, f) == 1);
        return fclose(f) == 0 && ok;
    }
    // Only the state of the render 'want' describes.
    bool Load(const char* path, GrKey want, int W, int H, int numAov)
    {
        FILE* f = fopen(path, "rb");
        if (!f) return false;
        int head[4];
        GrKey k = 0;
        bool ok = fread(head, sizeof(head), 1, f) == 1 && fread(&k, sizeof(k), 1, f) == 1 && head[0] == 0x31505247
               && k == want && head[1] == W && head[2] == H && head[3] == (numAov ? 1 : 0);
        if (ok)
        {
            Size(W, H, numAov);
            key = k;
            ok = fread(&accum[0], accum.size() * 4, 1, f) == 1 && fread(&lumSq[0], lumSq.size() * 4, 1, f) == 1
              && fread(&count[0], count.size() * 4, 1, f) == 1
              && (aov.empty() || fread(&aov[0], aov.size() * 4, 1, f) == 1);
            if (!ok) Clear();
        }
        fclose(f);
        return ok;
    }
};
#endif
