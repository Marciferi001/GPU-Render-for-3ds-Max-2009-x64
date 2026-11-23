/**********************************************************************
    mapeval.h - evaluating 3ds Max texture maps outside a render

    MapContext is a minimal ShadeContext: we set the point, normal, view
    direction and UVWs, then call Texmap::EvalColor(). Used to bake
    procedural maps into images, environment maps into a lat-long image,
    and 3D maps at mesh vertices. Main thread only.

    "Internal" space is camera space, as Max expects of a ShadeContext.
 **********************************************************************/
#ifndef GPURENDER_MAPEVAL_H
#define GPURENDER_MAPEVAL_H

#include "max.h"
#include "imtl.h"

class MapContext : public ShadeContext
{
public:
    enum { kMaxChannels = 100 };

    MapContext(TimeValue t, const Matrix3& worldToCam);

    // Object being shaded (optional). Sets object-space transforms.
    void SetObject(INode* node, const Matrix3& objToWorld, const Box3& objBox);
    // World-space point, normal and view direction.
    void SetPoint(const Point3& pWorld, const Point3& nWorld, const Point3& viewWorld);
    void SetUVW(int channel, const Point3& uvw);
    void SetAllUVW(const Point3& uvw);
    void SetScreen(float u, float v, int x, int y);
    void SetFilterSize(float duv, float dp) { duvSize = duv; dpSize = dp; }

    // ShadeContext
    BOOL InMtlEditor() { return FALSE; }
    LightDesc* Light(int n) { return NULL; }
    TimeValue CurTime() { return time; }
    int NodeID() { return node ? 1 : -1; }
    INode* Node() { return node; }
    int FaceNumber() { return 0; }
    int ProjType() { return 0; }
    Point3 Normal() { return nCam; }
    void SetNormal(Point3 p) { nCam = p; }
    Point3 GNormal() { return nCam; }
    Point3 V() { return vCam; }
    void SetView(Point3 p) { vCam = p; }
    Point3 ReflectVector();
    Point3 RefractVector(float ior) { return vCam; }
    Point3 CamPos() { return Point3(0.0f, 0.0f, 0.0f); }
    Point3 P() { return pCam; }
    Point3 DP() { return Point3(dpSize, dpSize, dpSize); }
    Point3 PObj() { return pObj; }
    Point3 DPObj() { return Point3(dpSize, dpSize, dpSize); }
    Box3 ObjectBox() { return objBox; }
    Point3 PObjRelBox();
    Point3 DPObjRelBox() { return Point3(0.0f, 0.0f, 0.0f); }
    void ScreenUV(Point2& uv, Point2& duv);
    IPoint2 ScreenCoord() { return IPoint2(scrX, scrY); }
    Point3 UVW(int channel = 0);
    Point3 DUVW(int channel = 0) { return Point3(duvSize, duvSize, 0.0f); }
    void DPdUVW(Point3 dP[3], int channel = 0);
    void GetBGColor(Color& bgcol, Color& transp, BOOL fogBG = TRUE);
    Point3 PointTo(const Point3& p, RefFrame ito);
    Point3 PointFrom(const Point3& p, RefFrame ifrom);
    Point3 VectorTo(const Point3& p, RefFrame ito);
    Point3 VectorFrom(const Point3& p, RefFrame ifrom);

private:
    TimeValue time;
    INode* node;
    Matrix3 worldToCam, camToWorld, camToObj, objToCam;
    Box3 objBox;
    Point3 pCam, nCam, vCam, pObj;
    Point3 uvw[kMaxChannels];
    float scrU, scrV;
    int scrX, scrY;
    float duvSize, dpSize;
};

// Prepares a map tree for evaluation (loads bitmaps, updates params).
void PrepareTexmap(Texmap* tex, TimeValue t);

#endif
