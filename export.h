/**********************************************************************
    export.h - 3ds Max scene -> RtSceneData
 **********************************************************************/
#ifndef GPURENDER_EXPORT_H
#define GPURENDER_EXPORT_H

#include "max.h"
#include "render.h"
#include "rtbuild.h"
#include <map>
#include <set>
#include <vector>
#include <string>

struct ExportStats
{
    int  objects;
    int  faces;
    int  lights;
    int  materials;
    int  textures;
    int  failedMaps;     // maps that could not be evaluated outside a render
    int  instances;      // objects rendered as instances of a shared mesh
    int  meshes;         // shared meshes
    int  moving;         // objects with motion blur
    int  cachedObjects;  // ActiveShade: objects reused from the last export
    bool defaultLights;
    bool envMap;
    ExportStats() : objects(0), faces(0), lights(0), materials(0), textures(0), failedMaps(0), instances(0), meshes(0), moving(0),
                    cachedObjects(0), defaultLights(false), envMap(false) {}
};

struct ExportInput
{
    INode*                 root;
    TimeValue              t;
    const RendParams*      rp;
    const FrameRendParams* frp;
    const ViewParams*      view;        // view to render from (already resolved)
    int                    width, height;
    float                  pixelAspect;
    const DefaultLight*    defLights;
    int                    numDefLights;
    float                  shutter;     // motion blur: shutter open, in frames, centred on t (0 = off)
    bool                   clay;        // clay render: every material becomes plain grey
    bool                   gi;          // global illumination is on
    float                  fireLight;   // fire lights the scene: brightness (0 = it doesn't)
    bool                   lightMixer;  // keep each light's share of the picture
    bool                   instanceAll; // every object as a mesh + transform (ActiveShade: a
                                        // move then reuses the object's cached BVH)
};

// Fills the camera from a ViewParams. Exposed for the renderer.
void MakeCamera(const ViewParams& vp, int width, int height, float pixelAspect, RtCamera& cam);

// Builds ViewParams for a camera node. Returns false if the node is not a camera.
bool ViewFromCameraNode(INode* node, TimeValue t, int width, ViewParams& vp);

std::string GrNarrow(const TCHAR* t);        // (backends.cpp)
// One number from a MAXScript expression (exportenv.cpp).
bool MxsNumber(const TCHAR* expr, float& out);
void ExportScene(const ExportInput& in, RtSceneData& out, ExportStats& stats);

// Parameters by internal (MAXScript) name, for Max objects whose classes
// aren't in the SDK headers. Return 'def' if there is no such parameter.
float PbFloat(Animatable* a, const TCHAR* name, TimeValue t, float def);
int   PbInt(Animatable* a, const TCHAR* name, TimeValue t, int def);
Color PbColor(Animatable* a, const TCHAR* name, TimeValue t, const Color& def);

// Diagnostic log: %TEMP%\gpurender_log.txt, rewritten for each render.
void GrLogOpen();
void GrLog(const TCHAR* fmt, ...);
// Log lines since GrLogOpen that report something skipped or unsupported.
const TSTR& GrWarnings(int& count);
void GrLogClose();

// mr Photographic Exposure Control: mr Sun and mr Sky are physical (cd/m2),
// other light is divided by physical scale / pi (as mental ray does). The
// renderer sets this to physical scale / pi before exporting when the
// control is on (else 1); it scales the mr Sun, mr Sky and photometric lights.
extern float gMrPhysBoost;

// ActiveShade object cache: while gGeomCacheOn, objects exported as meshes
// (ExportInput::instanceAll) keep their triangles, and the next export
// reuses them unless gGeomDirtyAll is set or the node is in gGeomDirty (the
// renderer fills those from Max's change messages). GeomCacheClear frees it.
struct GeomCacheEntry
{
    Mtl* mtl;
    Interval valid;                     // times the object's shape stays the same (Max's validity)
    std::vector<RtTri> tris;
    std::vector<RtTriShade> shade;
    std::vector<RtTriUV> uvs;
    struct Mat { int index, matID, channel; };
    std::vector<Mat> mats;              // material index used -> face material ID, UV channel
};
extern bool gGeomCacheOn, gGeomDirtyAll;
extern std::set<INode*> gGeomDirty;
extern std::map<INode*, GeomCacheEntry> gGeomCache;
void GeomCacheClear();

#endif
