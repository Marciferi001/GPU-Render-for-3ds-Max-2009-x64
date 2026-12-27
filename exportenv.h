/**********************************************************************
    exportenv.h - shared by export.cpp and exportenv.cpp: the state of the
    running export that the sky, sun and fog need
 **********************************************************************/
#ifndef GPURENDER_EXPORTENV_H
#define GPURENDER_EXPORTENV_H
#include "export.h"
#include "mapeval.h"

inline RtVec3 ToRt(const Point3& p) { return rtV(p.x, p.y, p.z); }
inline RtVec3 ToRt(const Color& c)  { return rtV(c.r, c.g, c.b); }

inline unsigned int PackColor(const AColor& c)
{
    float v[4] = { c.r, c.g, c.b, c.a };
    unsigned int out = 0;
    for (int i = 0; i < 4; i++)
    {
        float x = v[i] < 0.0f ? 0.0f : (v[i] > 1.0f ? 1.0f : v[i]);
        out |= ((unsigned int)(x * 255.0f + 0.5f)) << (i * 8);
    }
    return out;
}

// (export.cpp)
TSTR Describe(MtlBase* m);
bool SafeEvalColor(Texmap* tex, MapContext& sc, AColor& out);
void CheckPoints(int w, int h, std::vector<int>& xs, std::vector<int>& ys);
bool IsVRay(Animatable* a);

// (exportenv.cpp)
struct VlPending { int fog; std::vector<INode*> nodes; };
struct MrSkySettings { float mult, haze, red, sat; RtVec3 ground; };
struct MrSunPending { int light; float mult; int inherit; float haze, red, sat; };
extern std::vector<INode*> s_lightNodes;
extern bool   s_iesSky, s_haveSun;
extern float  s_skyCover;
extern RtVec3 s_skyBase, s_sunDir;
extern std::vector<VlPending> s_vlPending;
extern bool s_mrSky;           // an mr Sky light is on
extern bool s_mrEnv;           // the environment map is mr Physical Sky
extern Animatable* s_mrEnvMap;  // ... that map (its sun disc settings)
extern bool s_mrSunFound;      // an mr Sun exists (its direction is known)
extern RtVec3 s_mrSunDir;              // towards the sun
extern MrSkySettings s_mrSkyS, s_mrEnvS;
extern std::vector<MrSunPending> s_mrSuns;
MrSkySettings MrReadSky(Animatable* a, TimeValue t);
void BakeEnvironment(const ExportInput& in, RtSceneData& out, ExportStats& stats);
void MakeCieSky(RtSceneData& out);
void MakeMrSky(RtSceneData& out);
void ExportFog(const ExportInput& in, RtSceneData& out);

#endif
