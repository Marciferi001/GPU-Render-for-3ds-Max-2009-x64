/**********************************************************************
    export.h - 3ds Max scene -> RtSceneData
 **********************************************************************/
#ifndef GPURENDER_EXPORT_H
#define GPURENDER_EXPORT_H

#include "max.h"
#include "render.h"
#include "rtbuild.h"

struct ExportStats
{
    int  objects;
    int  faces;
    int  lights;
    int  materials;
    int  textures;
    int  failedMaps;     // maps that could not be evaluated outside a render
    bool defaultLights;
    bool envMap;
    ExportStats() : objects(0), faces(0), lights(0), materials(0), textures(0), failedMaps(0),
                    defaultLights(false), envMap(false) {}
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
};

// Fills the camera from a ViewParams. Exposed for the renderer.
void MakeCamera(const ViewParams& vp, int width, int height, float pixelAspect, RtCamera& cam);

// Builds ViewParams for a camera node. Returns false if the node is not a camera.
bool ViewFromCameraNode(INode* node, TimeValue t, int width, ViewParams& vp);

void ExportScene(const ExportInput& in, RtSceneData& out, ExportStats& stats);

// Plugin parameters by internal (MAXScript) name, for objects whose SDK
// we don't have (V-Ray). Return 'def' if there is no such parameter.
float PbFloat(Animatable* a, const TCHAR* name, TimeValue t, float def);
int   PbInt(Animatable* a, const TCHAR* name, TimeValue t, int def);
Color PbColor(Animatable* a, const TCHAR* name, TimeValue t, const Color& def);

// Diagnostic log: %TEMP%\gpurender_log.txt, rewritten for each render.
void GrLogOpen();
void GrLog(const TCHAR* fmt, ...);
void GrLogClose();

#endif
