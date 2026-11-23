/**********************************************************************
    mapeval.cpp - minimal ShadeContext for evaluating texture maps
 **********************************************************************/
#include "mapeval.h"

MapContext::MapContext(TimeValue t, const Matrix3& w2c)
    : time(t), node(NULL), worldToCam(w2c), scrU(0.5f), scrV(0.5f), scrX(0), scrY(0),
      duvSize(1.0f / 1024.0f), dpSize(1e-3f)
{
    camToWorld = Inverse(worldToCam);
    camToObj.IdentityMatrix();
    objToCam.IdentityMatrix();
    objBox = Box3(Point3(-1.0f, -1.0f, -1.0f), Point3(1.0f, 1.0f, 1.0f));
    pCam = pObj = Point3(0.0f, 0.0f, 0.0f);
    nCam = Point3(0.0f, 0.0f, 1.0f);
    vCam = Point3(0.0f, 0.0f, -1.0f);
    for (int i = 0; i < kMaxChannels; i++)
        uvw[i] = Point3(0.0f, 0.0f, 0.0f);

    // ShadeContext public state.
    mode = SCMODE_NORMAL;
    doMaps = TRUE;
    filterMaps = TRUE;
    shadow = FALSE;
    backFace = FALSE;
    mtlNum = 0;
    ambientLight = Color(0.0f, 0.0f, 0.0f);
    nLights = 0;
    rayLevel = 0;
    xshadeID = 0;
    atmosSkipLight = NULL;
    globContext = NULL;
}

void MapContext::SetObject(INode* n, const Matrix3& objToWorld, const Box3& box)
{
    node = n;
    objToCam = objToWorld * worldToCam;
    camToObj = Inverse(objToCam);
    objBox = box;
}

void MapContext::SetPoint(const Point3& pWorld, const Point3& nWorld, const Point3& viewWorld)
{
    pCam = pWorld * worldToCam;
    nCam = Normalize(VectorTransform(worldToCam, nWorld));
    vCam = Normalize(VectorTransform(worldToCam, viewWorld));
    pObj = pCam * camToObj;
    xshadeID++;
}

void MapContext::SetUVW(int channel, const Point3& p)
{
    if (channel >= 0 && channel < kMaxChannels)
        uvw[channel] = p;
}

void MapContext::SetAllUVW(const Point3& p)
{
    for (int i = 0; i < kMaxChannels; i++)
        uvw[i] = p;
}

void MapContext::SetScreen(float u, float v, int x, int y)
{
    scrU = u; scrV = v; scrX = x; scrY = y;
}

Point3 MapContext::ReflectVector()
{
    return vCam - 2.0f * DotProd(vCam, nCam) * nCam;
}

Point3 MapContext::PObjRelBox()
{
    Point3 c = objBox.Center();
    Point3 h = 0.5f * (objBox.pmax - objBox.pmin);
    Point3 p = pObj - c;
    return Point3(h.x > 0.0f ? p.x / h.x : 0.0f, h.y > 0.0f ? p.y / h.y : 0.0f, h.z > 0.0f ? p.z / h.z : 0.0f);
}

void MapContext::ScreenUV(Point2& uv, Point2& duv)
{
    uv = Point2(scrU, scrV);
    duv = Point2(duvSize, duvSize);
}

Point3 MapContext::UVW(int channel)
{
    return (channel >= 0 && channel < kMaxChannels) ? uvw[channel] : uvw[1];
}

void MapContext::DPdUVW(Point3 dP[3], int channel)
{
    dP[0] = Point3(1.0f, 0.0f, 0.0f);
    dP[1] = Point3(0.0f, 1.0f, 0.0f);
    dP[2] = Point3(0.0f, 0.0f, 1.0f);
}

void MapContext::GetBGColor(Color& bgcol, Color& transp, BOOL fogBG)
{
    bgcol = Color(0.0f, 0.0f, 0.0f);
    transp = Color(1.0f, 1.0f, 1.0f);
}

Point3 MapContext::PointTo(const Point3& p, RefFrame ito)
{
    switch (ito)
    {
    case REF_WORLD:  return p * camToWorld;
    case REF_OBJECT: return p * camToObj;
    default:         return p;
    }
}

Point3 MapContext::PointFrom(const Point3& p, RefFrame ifrom)
{
    switch (ifrom)
    {
    case REF_WORLD:  return p * worldToCam;
    case REF_OBJECT: return p * objToCam;
    default:         return p;
    }
}

Point3 MapContext::VectorTo(const Point3& p, RefFrame ito)
{
    switch (ito)
    {
    case REF_WORLD:  return VectorTransform(camToWorld, p);
    case REF_OBJECT: return VectorTransform(camToObj, p);
    default:         return p;
    }
}

Point3 MapContext::VectorFrom(const Point3& p, RefFrame ifrom)
{
    switch (ifrom)
    {
    case REF_WORLD:  return VectorTransform(worldToCam, p);
    case REF_OBJECT: return VectorTransform(objToCam, p);
    default:         return p;
    }
}

void PrepareTexmap(Texmap* tex, TimeValue t)
{
    if (!tex) return;
    tex->LoadMapFiles(t);
    Interval valid = FOREVER;
    tex->Update(t, valid);
}
