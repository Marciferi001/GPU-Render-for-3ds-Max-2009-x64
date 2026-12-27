/**********************************************************************
    gpurender.h - the renderer plugin's classes, shared by its source files
 **********************************************************************/
#ifndef GPURENDER_H
#define GPURENDER_H

#include "backends.h"

#define GPURENDER_CLASS_ID Class_ID(0x5a3c71e2, 0x1f9b4d06)

TCHAR* GrGetString(int id);
inline TCHAR* GetString(int id) { return GrGetString(id); }

// The last render's results, shared by all renderer instances: Max may
// render with a copy of the renderer (e.g. MAXScript render()), and the
// rollup should still show what happened.
struct LastRender
{
    bool        valid;
    ExportStats stats;
    DWORD       exportMs, traceMs;
    TSTR        device, error, memInfo;
    LastRender() : valid(false), exportMs(0), traceMs(0) {}
};
extern LastRender gLast;

//---------------------------------------------------------------------
// Renderer
//---------------------------------------------------------------------
class GPURenderParamDlg;

//---------------------------------------------------------------------
// Render elements
//---------------------------------------------------------------------
// Max's standard render elements that GPU Render fills in.
enum ElemKind
{
    EK_DIFFUSE, EK_SPECULAR, EK_REFLECT, EK_REFRACT, EK_EMIT, EK_BACKGROUND, EK_LIGHTING,
    EK_Z, EK_ALPHA, EK_OBJECTID, EK_MATERIALID, EK_AO, EK_SHADOW, EK_VELOCITY
};

static int ElementKind(Animatable* e)
{
    if (!e) return -1;
    // Ambient occlusion: mental ray's "mr A&D Raw: Ambient Occlusion"
    // element (Max 2009 has no standard AO element).
    TSTR cls;
    e->GetClassName(cls);
    if (_tcsstr(cls.data(), _T("Ambient Occlusion"))) return EK_AO;
    Class_ID c = e->ClassID();
    if (c.PartB() != 0) return -1;
    switch (c.PartA())
    {
    case 0x04: return EK_DIFFUSE;
    case 0x02: return EK_SPECULAR;
    case 0x06: return EK_REFLECT;
    case 0x07: return EK_REFRACT;
    case 0x05: return EK_EMIT;          // Self-Illumination
    case 0x0f: return EK_BACKGROUND;
    case 0x11: return EK_LIGHTING;
    case 0x0c: return EK_Z;
    case 0x0d: return EK_ALPHA;
    case 0x15: return EK_OBJECTID;
    case 0x14: return EK_MATERIALID;
    case 0x08: case 0x0e: return EK_SHADOW;
    case 0x13: return EK_VELOCITY;
    }
    return -1;
}

// Path-traced element (RT_AOV_*) for a kind, or -1.
static int ElementAov(int kind)
{
    switch (kind)
    {
    case EK_DIFFUSE:    return RT_AOV_DIFFUSE;
    case EK_SPECULAR:   return RT_AOV_SPECULAR;
    case EK_REFLECT:    return RT_AOV_REFLECT;
    case EK_REFRACT:    return RT_AOV_REFRACT;
    case EK_EMIT:       return RT_AOV_EMIT;
    case EK_BACKGROUND: return RT_AOV_BACKGROUND;
    case EK_LIGHTING:   return RT_AOV_LIGHTING;
    case EK_AO:         return RT_AOV_AO;
    case EK_SHADOW: case EK_VELOCITY: return RT_AOV_EXTRA;
    }
    return -1;
}

struct ElemOut
{
    IRenderElement* el;
    int kind;
    Bitmap* bm;
    TSTR name;
};

// Max asks the renderer which element types it fills in.
struct GrElementCompat : public IRenderElementCompatible
{
    BOOL IsCompatible(IRenderElement* e) { return ElementKind(e) >= 0; }
};
extern GrElementCompat gElementCompat;

// The light mixer (one for the program): the last render with "Light mixer"
// on, kept as one image per light, to change their brightness afterwards.
struct GrMixer
{
    int w, h;                         // 0: nothing kept
    std::vector<float> rgba;          // the finished picture before image effects
    std::vector<float> lights;        // per pixel: rgb of each light
    std::vector<std::string> names;
    std::vector<INode*> nodes;        // NULL: several lights, or fire
    float mult[RT_MAX_GROUPS + 1];    // brightness per light; [RT_MAX_GROUPS]: sky, glow, background
    bool apply;                       // the next render only mixes again
    GrMixer() : w(0), h(0), apply(false) { for (int i = 0; i <= RT_MAX_GROUPS; i++) mult[i] = 1.0f; }
    void Mix(std::vector<float>& out) const;
    bool Changed() const { for (int i = 0; i <= RT_MAX_GROUPS; i++) if (mult[i] != 1.0f) return true; return false; }
};
extern GrMixer gMixer;
bool GrRemix();                       // renders the mix into Max's frame window
int  GrMixToLights();                 // multiplies the lights themselves; how many were changed

class GPURenderer;
class GrIRender;
void* GrIRenderInterface(GPURenderer* r, GrIRender*& ir);   // ActiveShade (below)
void GrIRenderDelete(GrIRender* ir);

class BitmapMonitor;
class GPURenderer : public Renderer
{
public:
    GrIRender* irender;           // ActiveShade, made on first request
    // ActiveShade: keep the exported scene (keepExport) so the full pass
    // after a quick one can trace it again without exporting (reuseExport).
    RtSceneData kept;
    bool keptValid, keepExport, reuseExport;
    void* GetInterface(ULONG id)
    {
        if (id == IRenderElementCompatible::IID) return static_cast<IRenderElementCompatible*>(&gElementCompat);
        if (id == I_RENDER_ID) return GrIRenderInterface(this, irender);
        return Renderer::GetInterface(id);
    }
    BaseInterface* GetInterface(Interface_ID id) { return Renderer::GetInterface(id); }

    INode*      sceneNode;
    INode*      viewNode;
    ViewParams  viewParams;
    TemporalHistory history;      // animation: the previous frame, for temporal denoising
    // Animation (several frames between Open and Close): from the second
    // frame the scene cache is on (unchanged objects and their BVHs are
    // reused), and each frame gets a line in %TEMP%\gpurender_frames.txt.
    int         framesSinceOpen;
    bool        animCache;
    bool        renderBegun;      // RenderBegin sent to the scene (Open), RenderEnd due (Close)
    DWORD       animStartMs, animSlowMs;
    int         animSlowFrame;
    RendParams  RP;
    std::vector<DefaultLight> defLights;

    // Results of the last render, shown in the rollup.
    ExportStats lastStats;
    DWORD       lastExportMs, lastTraceMs;
    int         lastThreads;
    TSTR        lastError;
    TSTR        lastDevice;

    // Parameters (saved with the scene).
    BOOL        forceCPU;
    int         aaGrid;       // antialiasing: aaGrid x aaGrid samples per pixel
    int         maxDepth;     // max reflection/refraction bounces
    BOOL        giEnabled;    // global illumination (path traced)
    int         giBounces;    // diffuse bounces
    int         giPaths;      // paths per antialiasing sample
    int         lightSamples; // samples per area light
    int         lightPicks;   // many lights: lights shadow-tested per shading point (0 = all)
    BOOL        wavefront;    // GPU: wavefront mode (MAXScript option, not saved)
    BOOL        workQueue;    // GPU through the plugin's work queue even alone (MAXScript option, not saved; for testing)
    BOOL        caustics;     // photon-mapped caustics from the lights through glass and mirrors
    int         causticPhotons; // photons sent per frame
    float       causticRadius;  // gather radius (0 = 2% of the size of the glass / mirror objects)
    float       skyMult;      // sky / environment light multiplier
    float       noiseThresh;  // adaptive sampling: stop when this clean (0 = off)
    float       timeLimit;    // seconds of tracing, then stop (0 = none; GPU)
    int         texLimit;     // largest texture side in pixels (0 = no limit)
    BOOL        texCompress;  // block-compress textures (else only when they wouldn't fit)
    BOOL        clayRender;   // every material plain grey (checking lighting and modelling)
    float       aoDistance;   // ambient occlusion element ray length (0 = 5% of the scene)
    // Image (post effects on the finished image, all off by default; denoise.h)
    float       bloom, bloomSize, glare, glareAngle, chromatic, distortion, grain;
    int         glareSpikes;
    BOOL        filmic;
    // Realism (all off by default): GI bounces with Russian roulette up to
    // giMaxBounces; aerial perspective distance; scattering medium.
    int         giMaxBounces;
    float       aerialDist, mediumDensity, mediumAlbedo, mediumG, mediumMaxDist;
    BOOL        lowNoise;         // low-discrepancy samples
    BOOL        clampBounce;      // firefly clamp on bounce light only
    BOOL        keepProgress;     // a stopped render can go on later (progress.h)
    float       cloudCover, cloudBase, cloudTop, cloudSize, cloudDensity;   // metres; density 1 = normal
    int         cloudSeed;
    int         bladeCount;   // depth of field: aperture blades (0 = round)
    float       exposureEV;   // exposure in stops (+ = brighter)
    BOOL        denoise;      // filter the finished image
    float       denoiseAmt;   // 0..1
    BOOL        bucketsAlways;// render in row bands even when the frame fits
    BOOL        dofEnabled;   // depth of field from the camera target, at fStop
    float       fStop;
    BOOL        motionBlur;   // moving objects and camera blurred over the shutter
    float       shutter;      // shutter open, in frames (centred on the frame)
    // 3.0: outlines (width in pixels, crease angle in degrees, colour 0xRRGGBB),
    // fire as light (brightness), the light mixer.
    BOOL        outlines;
    float       outlineWidth, outlineAngle;
    int         outlineColor;
    float       fireLight;
    BOOL        lightMixer;
    // 360 degree picture: 0 off, 1 one, 2 one per eye; the eyes' distance (0 = 65 mm).
    int         panorama;
    float       eyeDistance;
    bool        checkOnly;    // Check scene: export and report, don't trace
    TSTR        checkReport;
    TSTR        lastMemInfo;  // memory / bucket summary of the last render

    GPURenderParamDlg* activeDlg;

    GPURenderer() : irender(NULL), keptValid(false), keepExport(false), reuseExport(false), framesSinceOpen(0), animCache(false), renderBegun(false), animStartMs(0), animSlowMs(0), animSlowFrame(0), sceneNode(NULL), viewNode(NULL), lastExportMs(0), lastTraceMs(0),
                    lastThreads(0), activeDlg(NULL) { ResetParams(); }
    ~GPURenderer() { if (irender) GrIRenderDelete(irender); }

    IOResult Save(ISave* isave);
    IOResult Load(ILoad* iload);

    int Open(INode* scene, INode* vnode, ViewParams* viewPar, RendParams& rp,
             HWND hwnd, DefaultLight* defaultLights = NULL, int numDefLights = 0,
             RendProgressCallback* prog = NULL);
    int Render(TimeValue t, Bitmap* tobm, FrameRendParams& frp, HWND hwnd,
               RendProgressCallback* prog = NULL, ViewParams* vp = NULL);
    void Close(HWND hwnd, RendProgressCallback* prog = NULL);
    // Image effects and exposure control on the finished picture.
    void FinishImage(std::vector<float>& rgba, int width, int height, TimeValue t, ToneOperator* tone, BitmapMonitor& mon);

    RendParamDlg* CreateParamDialog(IRendParams* ir, BOOL prog = FALSE);
    void ResetParams()
    {
        forceCPU = FALSE; aaGrid = 2; maxDepth = 6;
        giEnabled = FALSE; giBounces = 2; giPaths = 4; lightSamples = 4; lightPicks = 8; wavefront = FALSE; workQueue = FALSE; caustics = FALSE; causticPhotons = 1000000; causticRadius = 0.0f; skyMult = 1.0f;
        noiseThresh = 0.02f; timeLimit = 0.0f;
        texLimit = 0; texCompress = FALSE; bucketsAlways = FALSE; exposureEV = 0.0f;
        clayRender = FALSE; aoDistance = 0.0f; bladeCount = 0;
        denoise = TRUE; denoiseAmt = 1.0f;
        dofEnabled = FALSE; fStop = 2.8f; checkOnly = false;
        motionBlur = FALSE; shutter = 0.5f;
        bloom = 0.0f; bloomSize = 1.0f; glare = 0.0f; glareSpikes = 6; glareAngle = 0.0f;
        chromatic = 0.0f; distortion = 0.0f; grain = 0.0f; filmic = FALSE;
        giMaxBounces = 0; aerialDist = 0.0f; mediumDensity = 0.0f; mediumAlbedo = 0.9f;
        mediumG = 0.6f; mediumMaxDist = 0.0f;
        lowNoise = FALSE; clampBounce = FALSE; keepProgress = FALSE;
        outlines = FALSE; outlineWidth = 1.5f; outlineAngle = 40.0f; outlineColor = 0; panorama = 0; eyeDistance = 0.0f;
        fireLight = 1.0f; lightMixer = FALSE;
        cloudCover = 0.0f; cloudBase = 1200.0f; cloudTop = 3000.0f; cloudSize = 1500.0f; cloudDensity = 1.0f; cloudSeed = 1;
    }

    // Draft / Preview / Final buttons.
    void ApplyPreset(int which)
    {
        static const int   aa[3]     = { 1, 2, 4 };
        static const int   depth[3]  = { 4, 6, 8 };
        static const int   bounce[3] = { 1, 2, 3 };
        static const int   paths[3]  = { 2, 4, 8 };
        static const int   ls[3]     = { 2, 4, 8 };
        static const float noise[3]  = { 0.05f, 0.02f, 0.01f };
        aaGrid = aa[which]; maxDepth = depth[which]; giEnabled = TRUE; giBounces = bounce[which];
        giPaths = paths[which]; lightSamples = ls[which]; noiseThresh = noise[which];
        denoise = TRUE; denoiseAmt = 1.0f;
    }

    RefTargetHandle Clone(RemapDir& remap)
    {
        GPURenderer* r = new GPURenderer();
        r->forceCPU = forceCPU;
        r->aaGrid = aaGrid;
        r->maxDepth = maxDepth;
        r->giEnabled = giEnabled;
        r->giBounces = giBounces;
        r->giPaths = giPaths;
        r->lightSamples = lightSamples;
        r->lightPicks = lightPicks;
        r->wavefront = wavefront;
        r->workQueue = workQueue;
        r->caustics = caustics; r->causticPhotons = causticPhotons; r->causticRadius = causticRadius;
        r->skyMult = skyMult;
        r->bloom = bloom; r->bloomSize = bloomSize; r->glare = glare; r->glareSpikes = glareSpikes;
        r->glareAngle = glareAngle; r->chromatic = chromatic; r->distortion = distortion;
        r->grain = grain; r->filmic = filmic;
        r->giMaxBounces = giMaxBounces; r->aerialDist = aerialDist; r->mediumDensity = mediumDensity;
        r->mediumAlbedo = mediumAlbedo; r->mediumG = mediumG; r->mediumMaxDist = mediumMaxDist;
        r->lowNoise = lowNoise; r->clampBounce = clampBounce; r->keepProgress = keepProgress; r->cloudCover = cloudCover; r->cloudBase = cloudBase;
        r->cloudTop = cloudTop; r->cloudSize = cloudSize; r->cloudDensity = cloudDensity; r->cloudSeed = cloudSeed;
        r->outlines = outlines; r->outlineWidth = outlineWidth; r->outlineAngle = outlineAngle;
        r->outlineColor = outlineColor; r->fireLight = fireLight; r->lightMixer = lightMixer;
        r->panorama = panorama; r->eyeDistance = eyeDistance;
        r->noiseThresh = noiseThresh;
        r->timeLimit = timeLimit;
        r->texLimit = texLimit;
        r->texCompress = texCompress;
        r->clayRender = clayRender;
        r->aoDistance = aoDistance;
        r->bladeCount = bladeCount;
        r->bucketsAlways = bucketsAlways;
        r->exposureEV = exposureEV;
        r->denoise = denoise;
        r->denoiseAmt = denoiseAmt;
        r->dofEnabled = dofEnabled;
        r->fStop = fStop;
        r->motionBlur = motionBlur;
        r->shutter = shutter;
        BaseClone(this, r, remap);
        return r;
    }
    Class_ID ClassID() { return GPURENDER_CLASS_ID; }
    void GetClassName(TSTR& s) { s = GetString(IDS_CLASS_NAME); }
    void DeleteThis() { delete this; }

    RefResult NotifyRefChanged(Interval, RefTargetHandle, PartID&, RefMessage)
    {
        return REF_SUCCEED;
    }
};

//---------------------------------------------------------------------
// Render Setup rollup
//---------------------------------------------------------------------
class GPURenderParamDlg : public RendParamDlg
{
public:
    GPURenderer* rend;
    IRendParams* ir;
    HWND         hPanel;
    HWND         hRealism;      // second rollup: the realism options
    HWND         hMixer;        // third rollup: outlines, fire, light mixer

    GPURenderParamDlg(GPURenderer* r, IRendParams* i, BOOL prog);
    ~GPURenderParamDlg();
    void AcceptParams() {}
    void DeleteThis() { delete this; }
    void UpdateInfo();
    void LoadControls(BOOL prog);
    void LoadRealism(BOOL prog);
    void RealismChanged(int id, ISpinnerControl* spin);     // spin NULL: a check box
    void CheckScene();
    void LoadMixer(BOOL prog);
    // The rollup (Realism or the third) that has control id.
    HWND PageOf(int id) { return hMixer && GetDlgItem(hMixer, id) ? hMixer : hRealism; }

    void SetupSpinner(int spinID, int editID, int lo, int hi, int value, BOOL readOnly)
    {
        ISpinnerControl* spin = GetISpinner(GetDlgItem(hPanel, spinID));
        if (!spin) return;
        spin->LinkToEdit(GetDlgItem(hPanel, editID), EDITTYPE_INT);
        spin->SetLimits(lo, hi, FALSE);
        spin->SetValue(value, FALSE);
        if (readOnly) spin->Disable();
        ReleaseISpinner(spin);
    }

    void SetupFloatSpinner(int spinID, int editID, float lo, float hi, float value, BOOL readOnly,
                           float scale = 0.05f)
    {
        ISpinnerControl* spin = GetISpinner(GetDlgItem(hPanel, spinID));
        if (!spin) return;
        spin->LinkToEdit(GetDlgItem(hPanel, editID), EDITTYPE_FLOAT);
        spin->SetLimits(lo, hi, FALSE);
        spin->SetScale(scale);
        spin->SetValue(value, FALSE);
        if (readOnly) spin->Disable();
        ReleaseISpinner(spin);
    }
};

// (gpurender.cpp) RenderBegin / RenderEnd on everything in the scene.
void GrRenderState(INode* scene, TimeValue t, bool begin, ULONG flags = 0);

// (settings.cpp) The settings by their MAXScript names.
struct GrOption
{
    const TCHAR* name;
    int   GPURenderer::* i;     // int / BOOL setting, or NULL
    float GPURenderer::* f;     // float setting, or NULL
    float lo, hi;               // the panel's limits
};
const GrOption* FindOption(const TCHAR* name);

#endif
