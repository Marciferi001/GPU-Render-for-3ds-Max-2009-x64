/**********************************************************************
    volumes.cpp - smoke and fire: voxel files and particles -> RtVolume
 **********************************************************************/
#include <vector>
#include <map>
#include <string>
#include <tchar.h>
#include "max.h"
#include "simpobj.h"
#include "units.h"
#include "IParticleObjectExt.h"
#include "ParticleFlow/PFExport.h"
#include "ParticleFlow/IParticleGroup.h"
#include "export.h"
#include "volumes.h"
#include <sstream>
#include <locale>

namespace {

int PropI(INode* n, const TCHAR* key, int def)
{
    int v = def;
    return n->GetUserPropInt(TSTR(key), v) ? v : def;
}

// A text property, without the quotes MAXScript tools put around it.
bool PropS(INode* n, const TCHAR* key, TSTR& out)
{
    TSTR s;
    if (!n->GetUserPropString(TSTR(key), s)) return false;
    const TCHAR* p = s.data();
    int len = s.Length();
    while (len > 0 && (*p == _T('"') || *p == _T(' '))) { p++; len--; }
    while (len > 0 && (p[len - 1] == _T('"') || p[len - 1] == _T(' '))) len--;
    std::basic_string<TCHAR> t(p, len);
    out = TSTR(t.c_str());
    return true;
}

// Numbers; MAXScript writes them with the decimal mark of the PC's language.
int PropNums(INode* n, const TCHAR* key, float* v, int count)
{
    TSTR s;
    if (!PropS(n, key, s)) return 0;
    std::string t;
    for (const TCHAR* c = s.data(); *c; c++) t += *c == _T(',') ? '.' : (char)*c;
    std::istringstream in(t);
    in.imbue(std::locale::classic());
    int k = 0;
    float x;
    while (k < count && (in >> x)) v[k++] = x;
    return k;
}
float PropF(INode* n, const TCHAR* key, float def)
{
    float v;
    return PropNums(n, key, &v, 1) == 1 ? v : def;
}

// The part of the look every volume shares. side: the volume's largest side
// in world units; density 1 makes smoke that is thick but not solid whatever its size.
void ReadLook(INode* n, float side, RtVolume& v)
{
    memset(&v, 0, sizeof(v));
    if (side <= 0.0f) side = 1.0f;
    float c[3] = { 0.8f, 0.8f, 0.8f };
    PropNums(n, _T("gr_color"), c, 3);
    v.albedo = rtV(rtClamp01(c[0]), rtClamp01(c[1]), rtClamp01(c[2]));
    v.sigma = rtMaxf(PropF(n, _T("gr_density"), 1.0f), 0.0f) * 12.0f / side;
    v.g = rtMaxf(-0.9f, rtMinf(0.9f, PropF(n, _T("gr_forward"), 0.3f)));
    v.fire = rtMaxf(PropF(n, _T("gr_fire"), 1.0f), 0.0f) * 12.0f / side;
    v.fireLow = PropF(n, _T("gr_fire_low"), 1100.0f);
    v.fireHigh = PropF(n, _T("gr_fire_high"), 2300.0f);
    v.fireRate = 24.0f / side;
}

void SetW2G(RtVolume& v, const Matrix3& w2l, const float* lo, const float* hi, const int* n)
{
    for (int a = 0; a < 3; a++)
    {
        float k = n[a] / (hi[a] - lo[a]);
        for (int j = 0; j < 3; j++) v.w2g[a * 4 + j] = w2l.GetRow(j)[a] * k;
        v.w2g[a * 4 + 3] = (w2l.GetTrans()[a] - lo[a]) * k;
    }
}

float WorldSide(const Matrix3& tm, const float* lo, const float* hi)
{
    float side = 0.0f;
    for (int a = 0; a < 3; a++) side = rtMaxf(side, Length(tm.GetRow(a)) * (hi[a] - lo[a]));
    return side;
}

// smoke_####.grv -> smoke_0042.grv
std::string FramePath(const TCHAR* pattern, int frame)
{
    std::string p;
    for (const TCHAR* c = pattern; *c; c++) p += (char)*c;
    size_t a = p.find('#');
    if (a == std::string::npos) return p;
    size_t b = a;
    while (b < p.size() && p[b] == '#') b++;
    char num[32];
    sprintf(num, "%0*d", (int)(b - a), frame);
    return p.substr(0, a) + num + p.substr(b);
}

struct VoxelFile { FILETIME time; int n[3]; float box[6]; std::vector<unsigned char> voxels; };
std::map<std::string, VoxelFile> gFiles;      // the last few files read

const VoxelFile* ReadFile(const std::string& path, const char*& err)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &a)) { err = "not found"; return NULL; }
    std::map<std::string, VoxelFile>::iterator it = gFiles.find(path);
    if (it != gFiles.end() && CompareFileTime(&it->second.time, &a.ftLastWriteTime) == 0) return &it->second;
    if (gFiles.size() >= 4) gFiles.clear();
    VoxelFile& f = gFiles[path];
    f.time = a.ftLastWriteTime;
    err = RtReadGrv(path.c_str(), f.voxels, f.n, f.box);
    if (err) { gFiles.erase(path); return NULL; }
    return &f;
}

bool FileVolume(INode* node, const ObjectState& os, const TCHAR* pattern, TimeValue t, RtSceneData& out)
{
    int frame = t / GetTicksPerFrame() + PropI(node, _T("gr_frame_offset"), 0);
    std::string path = FramePath(pattern, frame);
    const char* err = NULL;
    const VoxelFile* f = ReadFile(path, err);
    if (!f)
    {
        GrLog(_T("Volume \"%s\": %hs: %hs - skipped"), node->GetName(), path.c_str(), err);
        return true;
    }
    float m = (float)GetMasterScale(UNITS_METERS);
    if (m <= 0.0f) m = 1.0f;
    float lo[3], hi[3];
    for (int a = 0; a < 3; a++) { lo[a] = f->box[a] / m; hi[a] = f->box[a + 3] / m; }
    Matrix3 tm = node->GetObjTMAfterWSM(t);
    const float len = Length(tm.GetRow(0)) * Length(tm.GetRow(1)) * Length(tm.GetRow(2));
    if (len <= 0.0f || fabsf(DotProd(tm.GetRow(0), CrossProd(tm.GetRow(1), tm.GetRow(2)))) < 1e-6f * len)
    {
        GrLog(_T("Volume \"%s\": scaled flat - skipped"), node->GetName());
        return true;
    }
    RtVolume v;
    // Density 1 goes by the size of the object (the wire box): a file's own
    // size changes from frame to frame, and the smoke would get thinner as it grows.
    Box3 bb;
    os.obj->GetDeformBBox(t, bb);
    float side = bb.IsEmpty() ? 0.0f : WorldSide(tm, &bb.pmin.x, &bb.pmax.x);
    ReadLook(node, side > 0.0f ? side : WorldSide(tm, lo, hi), v);
    SetW2G(v, Inverse(tm), lo, hi, f->n);
    if (!out.AddVolume(v, f->voxels, f->n[0], f->n[1], f->n[2]))
        GrLog(_T("Volume \"%s\": too large - skipped"), node->GetName());
    else
        GrLog(_T("Volume \"%s\": %hs, %d x %d x %d voxels, %.1f MB"), node->GetName(), path.c_str(),
              f->n[0], f->n[1], f->n[2], f->voxels.size() / 1048576.0);
    return true;
}

void ParticleVolume(INode* node, const ObjectState& os, TimeValue t, RtSceneData& out)
{
    std::vector<float> xyz, rad, heat;
    const float radius = rtMaxf(PropF(node, _T("gr_radius"), 10.0f), 0.001f);
    const float grow = PropF(node, _T("gr_grow"), 1.0f);              // times larger after a second
    const float fireTime = PropF(node, _T("gr_fire_time"), 0.0f) * GetTicksPerFrame();
    IParticleObjectExt* pe = GetParticleObjectExtInterface(os.obj);
    // The older systems (Spray, Super Spray, PArray, ...) have plain arrays.
    SimpleParticle* sp = pe || !os.obj->IsParticleSystem() ? NULL : dynamic_cast<SimpleParticle*>(os.obj);
    int n = 0;
    if (pe)
    {
        pe->UpdateParticles(node, t);
        n = pe->NumParticles();
    }
    else if (sp)
    {
        sp->UpdateParticles(t, node);
        n = sp->parts.points.Count();
    }
    for (int i = 0; i < n; i++)
    {
        Point3 p; float age, size = 1.0f;
        if (pe)
        {
            const Point3* q = pe->GetParticlePositionByIndex(i);
            if (!q) continue;
            p = *q; age = (float)pe->GetParticleAgeByIndex(i);
            // (GetParticleScaleByIndex includes the size of the particle's shape.)
            const Point3* s = pe->GetParticleScaleXYZByIndex(i);
            if (s) size = (fabsf(s->x) + fabsf(s->y) + fabsf(s->z)) / 3.0f;
        }
        else
        {
            age = i < sp->parts.ages.Count() ? (float)sp->parts.ages[i] : 0.0f;
            if (age < 0.0f) continue;                                 // not alive
            p = sp->parts.points[i];
        }
        xyz.push_back(p.x); xyz.push_back(p.y); xyz.push_back(p.z);
        rad.push_back(radius * rtMaxf(size, 0.01f) * (1.0f + rtMaxf(grow - 1.0f, 0.0f) * age / 4800.0f));
        heat.push_back(fireTime > 0.0f ? rtClamp01(1.0f - age / fireTime) : 0.0f);
    }
    if (rad.empty()) { GrLog(_T("Smoke \"%s\": no particles at this frame"), node->GetName()); return; }
    float voxel = PropF(node, _T("gr_voxel"), 0.0f);
    if (voxel <= 0.0f) voxel = radius * 0.25f;
    const float wanted = voxel;
    std::vector<unsigned char> vox;
    int dim[3]; float org[3];
    if (!RtVoxelizePoints(&xyz[0], &rad[0], fireTime > 0.0f ? &heat[0] : NULL, (int)rad.size(), voxel, 16000000, vox, dim, org))
    {
        GrLog(_T("Smoke \"%s\": the particles could not be turned into smoke - skipped"), node->GetName());
        return;
    }
    float hi[3];
    for (int a = 0; a < 3; a++) hi[a] = org[a] + dim[a] * voxel;
    RtVolume v;
    ReadLook(node, 1.0f, v);
    // Here density 1 is relative to a particle's size: the cloud grows, its smoke doesn't thin out.
    const float side = 8.0f * radius;
    v.sigma /= side; v.fire /= side; v.fireRate /= side;
    SetW2G(v, Matrix3(1), org, hi, dim);
    out.AddVolume(v, vox, dim[0], dim[1], dim[2]);
    GrLog(_T("Smoke \"%s\": %d particles in %d x %d x %d voxels of %.3g%s, %.1f MB"), node->GetName(), (int)rad.size(),
          dim[0], dim[1], dim[2], voxel, voxel > wanted * 1.001f ? _T(" (larger than asked: too many voxels)") : _T(""), vox.size() / 1048576.0);
}

} // namespace

bool ExportVolumeNode(INode* node, const ObjectState& os, TimeValue t, RtSceneData& out)
{
    TSTR path;
    if (PropS(node, _T("gr_volume"), path) && path.Length() > 0)
    {
        if (node->IsNodeHidden(TRUE) || node->GetVisibility(t) <= 0.0f) return true;
        return FileVolume(node, os, path.data(), t, out);
    }
    if (os.obj->SuperClassID() != GEOMOBJECT_CLASS_ID) return false;
    // Particle Flow: the PF Source has the particles of all its events; the
    // events (particle groups) only draw them, so they are skipped.
    Object* base = node->GetObjectRef() ? node->GetObjectRef()->FindBaseObject() : NULL;
    if (IParticleGroup* pg = base ? (IParticleGroup*)base->GetInterface(PARTICLEGROUP_INTERFACE) : NULL)
    {
        INode* src = pg->GetParticleSystem();
        return src && PropI(src, _T("gr_smoke"), 0);
    }
    if (!PropI(node, _T("gr_smoke"), 0)) return false;
    if (node->IsNodeHidden(TRUE)) return true;
    ParticleVolume(node, os, t, out);
    return true;
}
