/**********************************************************************
    gpurender.cpp - GPU Render for 3ds Max 2009 x64

    The renderer plugin: the Render Setup rollup and its saved settings,
    loading the CUDA back end (gpurender_cuda.dll), and the render flow:
      export the scene (export.cpp) -> region / exposure / depth of field
      -> texture memory
      -> trace on the GPUs (or the CPU fallback, cpurender.cpp)
      -> denoise (denoise.cpp) -> write the Max frame buffer.
    Every render writes a diagnostic log to %TEMP%\gpurender_log.txt.
    Also registers the GPU PBR Material (pbrmtl.cpp).
 **********************************************************************/

#include "max.h"
#include "bmmlib.h"   // defines BMMExport, then includes bitmap.h
#include "render.h"
#include "resource.h"
#include "export.h"
#include "cpurender.h"
#include "grc_api.h"
#include "pbrmtl.h"
#include "denoise.h"
#include "renderelements.h"
#include "pbbitmap.h"
#include "gbuf.h"
#include "toneop.h"
#include "iFnPub.h"
#include "stdmat.h"
#include "interactiverender.h"
#include <stdarg.h>
#include <stdio.h>
#include <vector>
#include <algorithm>

#define GPURENDER_CLASS_ID Class_ID(0x5a3c71e2, 0x1f9b4d06)

HINSTANCE hInstance = NULL;

static TCHAR* GetString(int id)
{
    static TCHAR buf[256];
    if (hInstance && LoadString(hInstance, id, buf, sizeof(buf) / sizeof(buf[0])))
        return buf;
    return _T("");
}

// Shared with the other source files.
TCHAR* GrGetString(int id) { return GetString(id); }

//---------------------------------------------------------------------
// CUDA back end, loaded at runtime from gpurender_cuda.dll next to
// this plugin. If it is missing or no CUDA device works, we render on
// the CPU instead.
//---------------------------------------------------------------------
class GpuBridge
{
public:
    GpuBridge() : module(NULL), tried(false), devices(0), minMem(0),
                  fnDeviceCount(NULL), fnDeviceInfo(NULL), fnRender(NULL), fnDenoise(NULL) {}

    // GPU denoising; false if unavailable or it failed (use the CPU then).
    bool Denoise(float* rgba, const DenoiseGuide& g, float strength, TSTR& error)
    {
        if (!Available() || !fnDenoise) return false;
        char err[256] = { 0 };
        int r = fnDenoise(rgba, &g.normal[0], &g.depth[0], &g.albedo[0], g.w, g.h, strength, err, sizeof(err));
        error = err;
        return r == GRC_OK;
    }

    // Memory of the smallest GPU, in bytes (0 if none).
    size_t MinMemory() { Load(); return minMem; }

    bool Available()
    {
        Load();
        return fnRender != NULL && devices > 0;
    }

    const TSTR& Status() { Load(); return status; }

    int Render(const RtScene& scene, int width, int height, int aa, float noise, const GrcOptions& opt,
               float* rgba, GrcProgressFn progress, void* user, TSTR& error, GrcRenderStats& stats)
    {
        char err[512] = { 0 };
        int r = fnRender(&scene, width, height, aa, noise, &opt, rgba, progress, user, err, sizeof(err), &stats);
        error = err;
        return r;
    }

private:
    HMODULE module;
    bool tried;
    int devices;
    size_t minMem;
    TSTR status;
    GrcDeviceCountFn fnDeviceCount;
    GrcDeviceInfoFn  fnDeviceInfo;
    GrcRenderFn      fnRender;
    GrcDenoiseFn     fnDenoise;

    void Load()
    {
        if (tried) return;
        tried = true;

        // Look next to this plugin.
        TCHAR path[MAX_PATH];
        DWORD n = GetModuleFileName(hInstance, path, MAX_PATH);
        while (n > 0 && path[n - 1] != _T('\\')) n--;
        path[n] = 0;
        _tcsncat(path, _T(GRC_DLL_NAME), MAX_PATH - n - 1);

        module = LoadLibraryEx(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!module)
        {
            DWORD e = GetLastError();
            if (e == ERROR_MOD_NOT_FOUND || e == ERROR_FILE_NOT_FOUND)
                status = _T("CPU (gpurender_cuda.dll not found)");
            else
                status.printf(_T("CPU (CUDA DLL failed to load, error %u)"), (unsigned)e);
            return;
        }

        GrcApiVersionFn fnVersion = (GrcApiVersionFn)GetProcAddress(module, "grcApiVersion");
        fnDeviceCount = (GrcDeviceCountFn)GetProcAddress(module, "grcDeviceCount");
        fnDeviceInfo  = (GrcDeviceInfoFn)GetProcAddress(module, "grcDeviceInfo");
        fnRender      = (GrcRenderFn)GetProcAddress(module, "grcRender");
        fnDenoise     = (GrcDenoiseFn)GetProcAddress(module, "grcDenoise");
        if (!fnVersion || !fnDeviceCount || !fnDeviceInfo || !fnRender || fnVersion() != GRC_API_VERSION)
        {
            fnRender = NULL;
            status = _T("CPU (CUDA DLL is the wrong version)");
            return;
        }

        devices = fnDeviceCount();
        if (devices <= 0)
        {
            status = _T("CPU (no CUDA device / driver too old)");
            return;
        }

        GrcDeviceInfo info;
        for (int d = 0; d < devices; d++)
        {
            memset(&info, 0, sizeof(info));
            if (fnDeviceInfo(d, &info) && (minMem == 0 || info.memBytes < minMem))
                minMem = info.memBytes;
        }
        memset(&info, 0, sizeof(info));
        fnDeviceInfo(0, &info);
        if (devices == 1)
            status.printf(_T("GPU: %s"), info.name);
        else
            status.printf(_T("GPU: %d x %s"), devices, info.name);
    }
};

static GpuBridge gGpu;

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
static LastRender gLast;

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
    EK_Z, EK_ALPHA, EK_OBJECTID, EK_MATERIALID, EK_AO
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
static GrElementCompat gElementCompat;

class GPURenderer;
class GrIRender;
void* GrIRenderInterface(GPURenderer* r, GrIRender*& ir);   // ActiveShade (below)
void GrIRenderDelete(GrIRender* ir);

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
    int         bladeCount;   // depth of field: aperture blades (0 = round)
    float       exposureEV;   // exposure in stops (+ = brighter)
    BOOL        denoise;      // filter the finished image
    float       denoiseAmt;   // 0..1
    BOOL        bucketsAlways;// render in row bands even when the frame fits
    BOOL        dofEnabled;   // depth of field from the camera target, at fStop
    float       fStop;
    BOOL        motionBlur;   // moving objects and camera blurred over the shutter
    float       shutter;      // shutter open, in frames (centred on the frame)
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

    RendParamDlg* CreateParamDialog(IRendParams* ir, BOOL prog = FALSE);
    void ResetParams()
    {
        forceCPU = FALSE; aaGrid = 2; maxDepth = 6;
        giEnabled = FALSE; giBounces = 2; giPaths = 4; lightSamples = 4; lightPicks = 8; wavefront = FALSE; caustics = FALSE; causticPhotons = 1000000; causticRadius = 0.0f; skyMult = 1.0f;
        noiseThresh = 0.02f; timeLimit = 0.0f;
        texLimit = 0; texCompress = FALSE; bucketsAlways = FALSE; exposureEV = 0.0f;
        clayRender = FALSE; aoDistance = 0.0f; bladeCount = 0;
        denoise = TRUE; denoiseAmt = 1.0f;
        dofEnabled = FALSE; fStop = 2.8f; checkOnly = false;
        motionBlur = FALSE; shutter = 0.5f;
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
        r->caustics = caustics; r->causticPhotons = causticPhotons; r->causticRadius = causticRadius;
        r->skyMult = skyMult;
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

    GPURenderParamDlg(GPURenderer* r, IRendParams* i, BOOL prog);
    ~GPURenderParamDlg();
    void AcceptParams() {}
    void DeleteThis() { delete this; }
    void UpdateInfo();
    void LoadControls(BOOL prog);
    void CheckScene();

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

static INT_PTR CALLBACK PanelDlgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GPURenderParamDlg* dlg = reinterpret_cast<GPURenderParamDlg*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtr(hWnd, GWLP_USERDATA, lParam);
        return TRUE;
    case WM_COMMAND:
        if (dlg && LOWORD(wParam) == IDC_FORCE_CPU && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->forceCPU = IsDlgButtonChecked(hWnd, IDC_FORCE_CPU) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_GI && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->giEnabled = IsDlgButtonChecked(hWnd, IDC_GI) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_DENOISE && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->denoise = IsDlgButtonChecked(hWnd, IDC_DENOISE) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_BUCKETS && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->bucketsAlways = IsDlgButtonChecked(hWnd, IDC_BUCKETS) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_DOF && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->dofEnabled = IsDlgButtonChecked(hWnd, IDC_DOF) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_CLAY && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->clayRender = IsDlgButtonChecked(hWnd, IDC_CLAY) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_TEXCOMP && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->texCompress = IsDlgButtonChecked(hWnd, IDC_TEXCOMP) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_MBLUR && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->motionBlur = IsDlgButtonChecked(hWnd, IDC_MBLUR) == BST_CHECKED;
        if (dlg && HIWORD(wParam) == BN_CLICKED
            && (LOWORD(wParam) == IDC_PRESET_DRAFT || LOWORD(wParam) == IDC_PRESET_PREVIEW
                || LOWORD(wParam) == IDC_PRESET_FINAL))
        {
            dlg->rend->ApplyPreset(LOWORD(wParam) == IDC_PRESET_DRAFT ? 0 : (LOWORD(wParam) == IDC_PRESET_PREVIEW ? 1 : 2));
            dlg->LoadControls(FALSE);
        }
        if (dlg && LOWORD(wParam) == IDC_CHECK_SCENE && HIWORD(wParam) == BN_CLICKED)
            dlg->CheckScene();
        return TRUE;
    case CC_SPINNER_CHANGE:
        if (dlg)
        {
            ISpinnerControl* spin = reinterpret_cast<ISpinnerControl*>(lParam);
            switch (LOWORD(wParam))
            {
            case IDC_AA_SPIN:    dlg->rend->aaGrid = spin->GetIVal(); break;
            case IDC_DEPTH_SPIN: dlg->rend->maxDepth = spin->GetIVal(); break;
            case IDC_GIB_SPIN:   dlg->rend->giBounces = spin->GetIVal(); break;
            case IDC_GIP_SPIN:   dlg->rend->giPaths = spin->GetIVal(); break;
            case IDC_LS_SPIN:    dlg->rend->lightSamples = spin->GetIVal(); break;
            case IDC_SKY_SPIN:   dlg->rend->skyMult = spin->GetFVal(); break;
            case IDC_NOISE_SPIN: dlg->rend->noiseThresh = spin->GetFVal(); break;
            case IDC_TLIMIT_SPIN: dlg->rend->timeLimit = spin->GetFVal(); break;
            case IDC_TEX_SPIN:   dlg->rend->texLimit = spin->GetIVal(); break;
            case IDC_EXPO_SPIN:  dlg->rend->exposureEV = spin->GetFVal(); break;
            case IDC_DN_SPIN:    dlg->rend->denoiseAmt = spin->GetFVal(); break;
            case IDC_FSTOP_SPIN: dlg->rend->fStop = spin->GetFVal(); break;
            case IDC_SHUTTER_SPIN: dlg->rend->shutter = spin->GetFVal(); break;
            case IDC_AODIST_SPIN: dlg->rend->aoDistance = spin->GetFVal(); break;
            case IDC_BLADES_SPIN: dlg->rend->bladeCount = spin->GetIVal(); break;
            }
        }
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (dlg)
            dlg->ir->RollupMouseMessage(hWnd, msg, wParam, lParam);
        return TRUE;
    default:
        return FALSE;
    }
}

GPURenderParamDlg::GPURenderParamDlg(GPURenderer* r, IRendParams* i, BOOL prog)
    : rend(r), ir(i), hPanel(NULL)
{
    hPanel = ir->AddRollupPage(hInstance, MAKEINTRESOURCE(IDD_GPURENDER_PANEL),
                               PanelDlgProc, GetString(IDS_PANEL_TITLE),
                               reinterpret_cast<LPARAM>(this));
    rend->activeDlg = this;
    LoadControls(prog);
    UpdateInfo();
}

// Shows the renderer's settings in the panel (also after a preset).
void GPURenderParamDlg::LoadControls(BOOL prog)
{
    if (hPanel)
    {
        CheckDlgButton(hPanel, IDC_FORCE_CPU, rend->forceCPU ? BST_CHECKED : BST_UNCHECKED);
        SetupSpinner(IDC_AA_SPIN, IDC_AA_EDIT, 1, 8, rend->aaGrid, prog);
        SetupSpinner(IDC_DEPTH_SPIN, IDC_DEPTH_EDIT, 0, 16, rend->maxDepth, prog);
        CheckDlgButton(hPanel, IDC_GI, rend->giEnabled ? BST_CHECKED : BST_UNCHECKED);
        SetupSpinner(IDC_GIB_SPIN, IDC_GIB_EDIT, 1, 8, rend->giBounces, prog);
        SetupSpinner(IDC_GIP_SPIN, IDC_GIP_EDIT, 1, 256, rend->giPaths, prog);
        SetupSpinner(IDC_LS_SPIN, IDC_LS_EDIT, 1, 64, rend->lightSamples, prog);
        SetupFloatSpinner(IDC_SKY_SPIN, IDC_SKY_EDIT, 0.0f, 100.0f, rend->skyMult, prog);
        SetupFloatSpinner(IDC_NOISE_SPIN, IDC_NOISE_EDIT, 0.0f, 1.0f, rend->noiseThresh, prog, 0.001f);
        SetupFloatSpinner(IDC_TLIMIT_SPIN, IDC_TLIMIT_EDIT, 0.0f, 100000.0f, rend->timeLimit, prog, 1.0f);
        SetupSpinner(IDC_TEX_SPIN, IDC_TEX_EDIT, 0, 16384, rend->texLimit, prog);
        CheckDlgButton(hPanel, IDC_TEXCOMP, rend->texCompress ? BST_CHECKED : BST_UNCHECKED);
        if (prog) EnableWindow(GetDlgItem(hPanel, IDC_TEXCOMP), FALSE);
        SetupFloatSpinner(IDC_EXPO_SPIN, IDC_EXPO_EDIT, -20.0f, 20.0f, rend->exposureEV, prog, 0.1f);
        CheckDlgButton(hPanel, IDC_DENOISE, rend->denoise ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_DN_SPIN, IDC_DN_EDIT, 0.0f, 1.0f, rend->denoiseAmt, prog, 0.01f);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_DENOISE), FALSE);
        CheckDlgButton(hPanel, IDC_BUCKETS, rend->bucketsAlways ? BST_CHECKED : BST_UNCHECKED);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_BUCKETS), FALSE);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_GI), FALSE);
        if (prog)
            EnableWindow(GetDlgItem(hPanel, IDC_FORCE_CPU), FALSE);
        CheckDlgButton(hPanel, IDC_DOF, rend->dofEnabled ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_FSTOP_SPIN, IDC_FSTOP_EDIT, 0.5f, 64.0f, rend->fStop, prog, 0.1f);
        CheckDlgButton(hPanel, IDC_MBLUR, rend->motionBlur ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_SHUTTER_SPIN, IDC_SHUTTER_EDIT, 0.01f, 2.0f, rend->shutter, prog, 0.05f);
        CheckDlgButton(hPanel, IDC_CLAY, rend->clayRender ? BST_CHECKED : BST_UNCHECKED);
        SetupFloatSpinner(IDC_AODIST_SPIN, IDC_AODIST_EDIT, 0.0f, 1000000.0f, rend->aoDistance, prog, 1.0f);
        SetupSpinner(IDC_BLADES_SPIN, IDC_BLADES_EDIT, 0, 16, rend->bladeCount, prog);
        if (prog) EnableWindow(GetDlgItem(hPanel, IDC_CLAY), FALSE);
        if (prog)
        {
            EnableWindow(GetDlgItem(hPanel, IDC_DOF), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_MBLUR), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_PRESET_DRAFT), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_PRESET_PREVIEW), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_PRESET_FINAL), FALSE);
            EnableWindow(GetDlgItem(hPanel, IDC_CHECK_SCENE), FALSE);
        }
    }
}

// Check scene: runs the export through the normal render path (with the
// active viewport and the render size) but stops before tracing, then
// shows what would be skipped and how much GPU memory the scene needs.
void GPURenderParamDlg::CheckScene()
{
    Interface* ip = GetCOREInterface();
    if (ip->GetProductionRenderer() != rend)
    {
        MessageBox(hPanel, _T("Set GPU Render as the production renderer first."), _T("GPU Render"), MB_OK);
        return;
    }
    int w = ip->GetRendWidth(), h = ip->GetRendHeight();
    if (w <= 0 || h <= 0) { w = 640; h = 480; }
    BitmapInfo bi;
    bi.SetWidth(w);
    bi.SetHeight(h);
    bi.SetType(BMM_TRUE_32);
    bi.SetFlags(MAP_HAS_ALPHA);
    Bitmap* bm = TheManager->Create(&bi);
    if (!bm) return;
    ViewExp* vpt = ip->GetActiveViewport();
    INode* cam = vpt ? vpt->GetViewCamera() : NULL;
    rend->checkOnly = true;
    rend->checkReport = _T("");
    if (ip->OpenCurRenderer(cam, vpt, RENDTYPE_NORMAL, w, h))
    {
        ip->CurRendererRenderFrame(ip->GetTime(), bm);
        ip->CloseCurRenderer();
    }
    rend->checkOnly = false;
    if (vpt) ip->ReleaseViewport(vpt);
    bm->DeleteThis();
    MessageBox(hPanel, rend->checkReport.Length() > 0 ? rend->checkReport.data() : _T("The scene check did not run."),
               _T("GPU Render: scene check"), MB_OK | MB_ICONINFORMATION);
}

GPURenderParamDlg::~GPURenderParamDlg()
{
    if (rend && rend->activeDlg == this)
        rend->activeDlg = NULL;
    if (hPanel)
        ir->DeleteRollupPage(hPanel);
}

void GPURenderParamDlg::UpdateInfo()
{
    if (!hPanel)
        return;
    SetDlgItemText(hPanel, IDC_DEVICE, gGpu.Status().data());

    const ExportStats& st = gLast.stats;
    TSTR s;
    if (!gLast.valid)
        s = _T("Nothing rendered yet.");
    else
        s.printf(_T("%d objects, %d tris, %d mtls, %d maps%s, %d lights%s%s\nexport %.2fs, trace %.2fs on %s"),
                 st.objects, st.faces, st.materials, st.textures,
                 st.envMap ? _T(" (+env)") : _T(""), st.lights,
                 st.defaultLights ? _T(" (default)") : _T(""),
                 st.failedMaps ? _T(", SOME MAPS SKIPPED") : _T(""),
                 gLast.exportMs / 1000.0f, gLast.traceMs / 1000.0f, gLast.device.data());
    if (gLast.valid && st.instances > 0)
    {
        TSTR inst;
        inst.printf(_T(" (%d instances of %d meshes)"), st.instances, st.meshes);
        s += inst;
    }
    if (gLast.memInfo.Length() > 0)
    {
        s += _T("\n");
        s += gLast.memInfo;
    }
    if (gLast.error.Length() > 0)
    {
        s += _T("\n");
        s += gLast.error;
    }
    SetDlgItemText(hPanel, IDC_INFO, s.data());
}

RendParamDlg* GPURenderer::CreateParamDialog(IRendParams* ir, BOOL prog)
{
    return new GPURenderParamDlg(this, ir, prog);
}

//---------------------------------------------------------------------
// Open / Render / Close
//---------------------------------------------------------------------
// Max's renderers call RenderBegin on everything in the scene before
// rendering and RenderEnd afterwards: objects and modifiers switch to their
// render state then (TurboSmooth / MeshSmooth render iterations, Hair and
// Fur's geometry, particle render counts, ...). Not done for ActiveShade.
class GrRenderStateProc : public RefEnumProc
{
public:
    TimeValue t;
    bool begin;
    ULONG flags;
    GrRenderStateProc(TimeValue tt, bool b, ULONG f) : t(tt), begin(b), flags(f) {}
    int proc(ReferenceMaker* rm)
    {
        if (begin) rm->RenderBegin(t, flags); else rm->RenderEnd(t);
        return REF_ENUM_CONTINUE;
    }
};

static void GrEnumNodes(INode* n, RefEnumProc& p)
{
    if (!n) return;
    n->EnumRefHierarchy(p);
    for (int i = 0; i < n->NumberOfChildren(); i++)
        GrEnumNodes(n->GetChildNode(i), p);
}

static void GrRenderState(INode* scene, TimeValue t, bool begin, ULONG flags = 0)
{
    GrRenderStateProc p(t, begin, flags);
    p.BeginEnumeration();
    GrEnumNodes(scene, p);
    p.EndEnumeration();
}

// Animation time report: %TEMP%\gpurender_frames.txt (first: start a new file).
static void GrFrameNote(bool first, const TCHAR* fmt, ...)
{
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 40) return;
    _tcscat(path, _T("gpurender_frames.txt"));
    FILE* f = _tfopen(path, first ? _T("w") : _T("a"));
    if (!f) return;
    va_list a;
    va_start(a, fmt);
    _vftprintf(f, fmt, a);
    va_end(a);
    _ftprintf(f, _T("\n"));
    fclose(f);
}

int GPURenderer::Open(INode* scene, INode* vnode, ViewParams* viewPar, RendParams& rp,
                      HWND hwnd, DefaultLight* defaultLights, int numDefLights,
                      RendProgressCallback* prog)
{
    sceneNode = scene;
    viewNode  = vnode;
    history = TemporalHistory();
    framesSinceOpen = 0;
    animCache = false;
    animStartMs = GetTickCount(); animSlowMs = 0; animSlowFrame = 0;
    if (scene && !renderBegun)
    {
        if (!rp.inMtlEdit) BroadcastNotification(NOTIFY_PRE_RENDER, (void*)&rp);   // as Max's renderers do
        GrRenderState(scene, GetCOREInterface()->GetTime(), true, rp.inMtlEdit ? RENDERBEGIN_IN_MEDIT : 0);
        renderBegun = true;
    }
    if (viewPar)
        viewParams = *viewPar;
    RP = rp;
    defLights.clear();
    for (int i = 0; defaultLights && i < numDefLights; i++)
        defLights.push_back(defaultLights[i]);
    return 1;
}

// Max's exposure controls that look at the image (Automatic, Linear)
// sample it in BuildMaps by asking for a sub-render. We give them the
// finished render instead: every pixel goes to SubRenderSample, and the
// requested bitmap gets a scaled copy.
class GrToneContext : public RenderMapsContext
{
public:
    ToneOperator* op;
    const float* rgba;
    int w, h;
    ViewParams view;
    int samples;
    GrToneContext(ToneOperator* o, const float* px, int ww, int hh, const ViewParams& v)
        : op(o), rgba(px), w(ww), h(hh), view(v), samples(0) {}
    INode* GetNode() { return NULL; }
    int NodeRenderID() { return 0; }
    void GetCurrentViewParams(ViewParams& vp) { vp = view; }
    void GetSubRendParams(SubRendParams& srp)
    {
        srp.rendType = RENDTYPE_NORMAL;
        srp.fieldRender = FALSE; srp.evenLines = FALSE; srp.doingMirror = FALSE; srp.doEnvMap = TRUE;
        srp.devWidth = w; srp.devHeight = h; srp.devAspect = 1.0f;
        srp.xorg = 0; srp.yorg = 0; srp.xmin = 0; srp.ymin = 0; srp.xmax = w; srp.ymax = h;
        srp.blowupCenter = Point2(0.5f, 0.5f); srp.blowupFactor = Point2(1.0f, 1.0f);
    }
    int SubMtlIndex() { return 0; }
    void SetSubMtlIndex(int) {}
    void FindMtlPlane(float pl[4]) { pl[0] = pl[1] = pl[3] = 0.0f; pl[2] = 1.0f; }
    void FindMtlScreenBox(Rect& sbox, Matrix3*, int) { sbox.left = 0; sbox.top = 0; sbox.right = w; sbox.bottom = h; }
    Box3 CameraSpaceBoundingBox() { return Box3(); }
    Box3 ObjectSpaceBoundingBox() { return Box3(); }
    Matrix3 ObjectToWorldTM() { return Matrix3(1); }
    int Render(Bitmap* bm, ViewParams&, SubRendParams&, Point4*, int)
    {
        // At most about 250,000 samples.
        int step = 1;
        while ((w / step) * (h / step) > 250000) step++;
        for (int y = 0; y < h; y += step)
            for (int x = 0; x < w; x += step)
            {
                const float* p = rgba + ((size_t)y * w + x) * 4;
                float e[3] = { p[0], p[1], p[2] };
                op->SubRenderSample(e);
                samples++;
            }
        if (bm && bm->Width() > 0 && bm->Height() > 0)
        {
            int bw = bm->Width(), bh = bm->Height();
            std::vector<BMM_Color_fl> row(bw);
            for (int y = 0; y < bh; y++)
            {
                int sy = (int)((y + 0.5f) * h / bh);
                for (int x = 0; x < bw; x++)
                {
                    int sx = (int)((x + 0.5f) * w / bw);
                    const float* p = rgba + ((size_t)(sy < h ? sy : h - 1) * w + (sx < w ? sx : w - 1)) * 4;
                    row[x] = BMM_Color_fl(p[0], p[1], p[2], p[3]);
                }
                bm->PutPixels(0, y, bw, &row[0]);
            }
        }
        return 1;
    }
};

// Focus distance of a camera: the distance to its target when it has one
// (the camera's own stored value is only updated when the viewports redraw),
// else its Target Distance.
static float FocusDistance(CameraObject* co, INode* camNode, TimeValue t)
{
    INode* tgt = camNode ? camNode->GetTarget() : NULL;
    if (tgt)
    {
        float d = Length(tgt->GetNodeTM(t).GetTrans() - camNode->GetNodeTM(t).GetTrans());
        if (d > 0.0f) return d;
    }
    return co->GetTDist(t);
}

// Copies finished rows from the CPU renderer into the Max frame buffer.
// mr Photographic Exposure Control. Max's exposure-control interface
// passes it through unchanged (mental ray applies it as a lens shader), so
// it is applied here, with the curve measured from mental ray
// (tests\probes\mrexpo_curve.ms): x = k L / whitepoint; highlights
// t = x (1 + burn x) / (1 + x); shadows below 1: t^1.5 (1 - t^2c) + t t^2c
// (c = Shadows); then ^ 1 / (gamma x midtones). k = 533.76 / 2^EV for
// mr Sun / mr Sky values; other light is divided by physical scale / pi
// (gMrPhysBoost scales the mr lights up instead).
struct MrPhoto
{
    bool  on;
    float k, burn, shadows, invGamma;
    float wp[3];          // divide by (the whitepoint, green = 1)
    float sat, vig;       // Saturation, Vignetting
    MrPhoto() : on(false), sat(1.0f), vig(0.0f) {}

    void Read(ToneOperator* op, TimeValue t)
    {
        TSTR cls;
        op->GetClassName(cls);
        on = _tcsicmp(cls.data(), _T("mr Photographic Exposure Control")) == 0;
        if (!on) return;
        float ev = PbFloat(op, _T("exposure_value"), t, 15.0f);
        if (PbInt(op, _T("exposure_mode"), t, 0) == 1)
        {
            // Shutter 1/N s, f-stop, film ISO: EV at ISO 100.
            float n = PbFloat(op, _T("f_stop"), t, 16.0f), sh = PbFloat(op, _T("shutter_speed"), t, 125.0f);
            float iso = PbFloat(op, _T("film_iso"), t, 100.0f);
            ev = logf(rtMaxf(n * n * sh, 1e-6f) / rtMaxf(iso / 100.0f, 1e-6f)) / logf(2.0f);
        }
        float phys = rtMaxf(PbFloat(op, _T("physical_scale"), t, 1500.0f), 1e-3f);
        gMrPhysBoost = phys / 3.14159265f;
        k = 533.76f * powf(2.0f, -ev) / gMrPhysBoost;
        burn = PbFloat(op, _T("burn_highlights"), t, 0.25f);
        shadows = rtMaxf(0.0f, PbFloat(op, _T("shadows"), t, 0.2f));
        float g = PbInt(op, _T("gammaOnOff"), t, 1) ? PbFloat(op, _T("gamma"), t, 2.2f) : 1.0f;
        invGamma = 1.0f / rtMaxf(g * PbFloat(op, _T("midtones"), t, 1.0f), 1e-3f);
        Color w = PbColor(op, _T("WhitePoint"), t, Color(1.0f, 1.0f, 1.0f));
        float wg = rtMaxf(w.g, 1e-6f);
        wp[0] = rtMaxf(w.r / wg, 1e-3f); wp[1] = 1.0f; wp[2] = rtMaxf(w.b / wg, 1e-3f);
        GrLog(_T("  mr Photographic: EV %.2f, highlights %.2f, shadows %.2f, gamma x midtones %.2f, physical scale %.0f"),
              ev, burn, shadows, 1.0f / invGamma, phys);
        // Saturation and Vignetting, measured against mental ray
        // (tests\probes\mrexpo_settings.ms): saturation mixes each colour
        // with its Rec. 709 luminance before the gamma; vignetting darkens
        // the final image by 1 - k sin^2 (angle off axis), k = 0.2518 v / (1 + 0.018 v)
        // (fitted at v = 2, 5, 10).
        sat = rtMaxf(0.0f, PbFloat(op, _T("saturation"), t, 1.0f));
        vig = rtMaxf(0.0f, PbFloat(op, _T("vignetting"), t, 0.0f));
    }

    float Map(float L, int c) const
    {
        float x = rtMaxf(0.0f, L * k / wp[c]);
        float tt = x * (1.0f + burn * x) / (1.0f + x);
        if (tt < 1.0f)
        {
            float s = powf(tt, 2.0f * shadows);
            tt = tt * sqrtf(tt) * (1.0f - s) + tt * s;
        }
        return tt;
    }

    // The whole mapping of a pixel: curve, saturation, gamma, vignetting
    // (s2: sin^2 of the pixel's angle off the view axis).
    void MapRgb(const float* px, float* e, float s2) const
    {
        for (int c = 0; c < 3; c++) e[c] = Map(px[c], c);
        if (fabsf(sat - 1.0f) > 1e-4f)
        {
            float L = 0.2126f * e[0] + 0.7152f * e[1] + 0.0722f * e[2];
            for (int c = 0; c < 3; c++) e[c] = rtMaxf(0.0f, L + sat * (e[c] - L));
        }
        float v = vig > 0.0f ? rtMaxf(0.0f, 1.0f - 0.2518f * vig / (1.0f + 0.018f * vig) * s2) : 1.0f;
        for (int c = 0; c < 3; c++) e[c] = powf(e[c], invGamma) * v;
    }
};

class BitmapMonitor : public CpuRenderMonitor
{
public:
    Bitmap* bm;
    RendProgressCallback* prog;
    int width, height;     // rendered image
    int ox, oy;            // where it goes in the bitmap (render region)
    std::vector<unsigned char> pushed;
    std::vector<BMM_Color_fl> row;
    ToneOperator* tone;    // Max's exposure control (Environment dialog), or NULL
    bool toneBG;           // also apply it to the background
    MrPhoto mrp;           // tone is the mr Photographic Exposure Control
    RtCamera cam;          // for vignetting (angle of each pixel off the axis)

    BitmapMonitor(Bitmap* b, RendProgressCallback* p, int w, int h, int x0 = 0, int y0 = 0)
        : bm(b), prog(p), width(w), height(h), ox(x0), oy(y0), pushed(h, 0), row(w), tone(NULL), toneBG(false) {}

    BMM_Color_fl Out(const float* px, int x, int y)
    {
        if (!tone) return BMM_Color_fl(px[0], px[1], px[2], px[3]);
        float e[3] = { px[0], px[1], px[2] };
        if (mrp.on)
        {
            float s2 = 0.0f;
            if (mrp.vig > 0.0f && !cam.ortho)
            {
                float fx = cam.winX0 + (x + 0.5f) * cam.winInv, fy = cam.winY0 + (y + 0.5f) * cam.winInv;
                float tx = (fx - cam.cx) / cam.xscale, ty = (fy - cam.cy) / cam.yscale;
                float t2 = tx * tx + ty * ty;
                s2 = t2 / (1.0f + t2);
            }
            mrp.MapRgb(px, e, s2);
        }
        else tone->ScaledToRGB(e);
        // Without "Process Background", only the covered part is mapped.
        float k = toneBG ? 1.0f : (px[3] < 0.0f ? 0.0f : (px[3] > 1.0f ? 1.0f : px[3]));
        return BMM_Color_fl(e[0] * k + px[0] * (1.0f - k), e[1] * k + px[1] * (1.0f - k),
                            e[2] * k + px[2] * (1.0f - k), px[3]);
    }

    void Reset() { std::fill(pushed.begin(), pushed.end(), 0); }
    // Every row has had at least one pass (so every pixel has a value).
    bool AllRowsSeen() const
    {
        for (size_t y = 0; y < pushed.size(); y++) if (!pushed[y]) return false;
        return true;
    }

    // rowDone[y] is a version number: push the row whenever it changed.
    bool Update(const float* rgba, const unsigned char* rowDone, int rowsDone)
    {
        bool any = false;
        for (int y = 0; y < height; y++)
        {
            if (!rowDone[y] || pushed[y] == rowDone[y]) continue;
            const float* src = rgba + (size_t)y * width * 4;
            for (int x = 0; x < width; x++)
                row[x] = Out(src + x * 4, x, y);
            bm->PutPixels(ox, oy + y, width, &row[0]);
            pushed[y] = rowDone[y];
            any = true;
        }
        if (any)
            bm->RefreshWindow();
        if (prog && prog->Progress(rowsDone, height) == RENDPROG_ABORT)
            return false;
        return true;
    }
};

// Progress callback from the CUDA DLL (called on this thread).
static int __cdecl GpuProgress(void* user, const float* rgba, const unsigned char* rowDone, int rowsDone)
{
    return static_cast<BitmapMonitor*>(user)->Update(rgba, rowDone, rowsDone) ? 1 : 0;
}

// True if any material has blurry reflection or refraction (PBR).
static bool SceneHasGlossy(const RtSceneData& d)
{
    for (size_t i = 0; i < d.materials.size(); i++)
    {
        const RtMaterial& m = d.materials[i];
        if (m.model == RT_MODEL_PBR && (m.roughness > 0.05f || rtSlotOn(m.roughMap)))
            return true;
    }
    return false;
}

// Fills Max's render element images from the render.
static void WriteElements(const std::vector<ElemOut>& elems, const RtScene& scene, const RtSceneData& data,
                          const std::vector<float>& aov, const std::vector<float>& rgba,
                          int width, int height, int aa, int outX, int outY, TimeValue t)
{
    DWORD t0 = GetTickCount();
    bool needPass = false;
    for (size_t e = 0; e < elems.size(); e++)
    {
        int k = elems[e].kind;
        needPass = needPass || k == EK_Z || k == EK_OBJECTID || k == EK_MATERIALID ||
                   (k == EK_DIFFUSE && !PbInt(elems[e].el, _T("lightingOn"), t, 1));
    }
    ElementPass ep;
    if (needPass)
        ComputeElementPass(scene, width, height, aa, ep);

    std::vector<BMM_Color_fl> row(width);
    for (size_t e = 0; e < elems.size(); e++)
    {
        const ElemOut& eo = elems[e];
        int kind = eo.kind;
        int a = ElementAov(kind);
        bool unlit = kind == EK_DIFFUSE && !PbInt(eo.el, _T("lightingOn"), t, 1);
        if (unlit) a = -1;
        if (a >= 0 && aov.empty()) continue;
        float zMin = 0.0f, zMax = 1.0f;
        if (kind == EK_Z)
        {
            zMin = PbFloat(eo.el, _T("zMin"), t, 100.0f);
            zMax = PbFloat(eo.el, _T("zMax"), t, 300.0f);
            if (zMax <= zMin) zMax = zMin + 1.0f;
        }
        int objMode = kind == EK_OBJECTID ? PbInt(eo.el, _T("colorMode"), t, 1) : 1;
        // mr Photographic: light elements stay in the scene's physical units
        // (x physical scale / pi), as mental ray's do (measured: within 1%,
        // tests\probes\mrexpo_elements2.ms); only the main image is exposed.
        for (int y = 0; y < height; y++)
        {
            for (int x = 0; x < width; x++)
            {
                size_t p = (size_t)y * width + x;
                float alpha = rgba[p * 4 + 3];
                BMM_Color_fl c(0.0f, 0.0f, 0.0f, alpha);
                if (a >= 0)
                {
                    const float* v = &aov[(p * RT_AOV_COUNT + a) * 3];
                    c.r = v[0]; c.g = v[1]; c.b = v[2];
                    if (kind == EK_BACKGROUND) c.a = 1.0f;
                }
                else if (unlit)
                {
                    c.r = ep.albedo[p * 3]; c.g = ep.albedo[p * 3 + 1]; c.b = ep.albedo[p * 3 + 2];
                    c.a = ep.cover[p];
                }
                else if (kind == EK_ALPHA)
                {
                    c.r = c.g = c.b = alpha; c.a = 1.0f;
                }
                else if (kind == EK_Z)
                {
                    float z = ep.z[p], v = 0.0f;
                    if (z >= 0.0f) v = z <= zMin ? 1.0f : (z >= zMax ? 0.0f : 1.0f - (z - zMin) / (zMax - zMin));
                    c.r = c.g = c.b = v; c.a = ep.z[p] >= 0.0f ? 1.0f : 0.0f;
                }
                else if (kind == EK_OBJECTID || kind == EK_MATERIALID)
                {
                    c.a = 1.0f;
                    int id = -1;
                    if (kind == EK_OBJECTID && ep.tag[p] >= 0 && ep.tag[p] < (int)data.tagGbuf.size())
                    {
                        if (objMode == 0)
                        {
                            DWORD w = data.tagWire[ep.tag[p]];
                            c.r = GetRValue(w) / 255.0f; c.g = GetGValue(w) / 255.0f; c.b = GetBValue(w) / 255.0f;
                        }
                        else
                            id = data.tagGbuf[ep.tag[p]];
                    }
                    if (kind == EK_MATERIALID && ep.mtl[p] >= 0 && ep.mtl[p] < (int)data.matGbuf.size())
                        id = data.matGbuf[ep.mtl[p]];
                    if (id >= 0)
                    {
                        BMM_Color_24 g;
                        GBuffer::ColorById(id, g);
                        c.r = g.r / 255.0f; c.g = g.g / 255.0f; c.b = g.b / 255.0f;
                    }
                }
                row[x] = c;
            }
            eo.bm->PutPixels(outX, outY + y, width, &row[0]);
        }
        eo.bm->RefreshWindow();
    }
    GrLog(_T("Render elements: %d filled in %.2fs"), (int)elems.size(), (GetTickCount() - t0) / 1000.0f);
}

int GPURenderer::Render(TimeValue t, Bitmap* tobm, FrameRendParams& frp, HWND hwnd,
                        RendProgressCallback* prog, ViewParams* vp)
{
    if (!tobm)
        return 0;
    const int bmW = tobm->Width();
    const int bmH = tobm->Height();
    if (bmW <= 0 || bmH <= 0)
        return 0;
    lastError = _T("");
    lastMemInfo = _T("");

    // The full frame, and the part of it this render covers:
    //   region - a rectangle of the full frame, into the same place in the bitmap
    //   crop   - the rectangle only (the bitmap is the rectangle's size)
    //   blowup - the rectangle, enlarged to fill the bitmap
    int fullW = RP.width > 0 ? RP.width : bmW, fullH = RP.height > 0 ? RP.height : bmH;
    int rt = RP.rendType;
    bool isRegion = rt == RENDTYPE_REGION || rt == RENDTYPE_REGION_SEL;
    bool isCrop   = rt == RENDTYPE_REGIONCROP || rt == RENDTYPE_CROP_SEL;
    bool isBlowup = rt == RENDTYPE_BLOWUP || rt == RENDTYPE_BLOWUP_SEL;
    int rx0 = frp.regxmin < 0 ? 0 : frp.regxmin, ry0 = frp.regymin < 0 ? 0 : frp.regymin;
    int rx1 = frp.regxmax + 1 > fullW ? fullW : frp.regxmax + 1;
    int ry1 = frp.regymax + 1 > fullH ? fullH : frp.regymax + 1;
    bool rectOk = rx1 > rx0 && ry1 > ry0;
    if (isCrop && bmW == fullW && bmH == fullH) { isCrop = false; isRegion = true; }
    if (!rectOk || (!isRegion && !isCrop && !isBlowup))
    {
        isRegion = isCrop = isBlowup = false;
        fullW = bmW; fullH = bmH;
    }
    float winX0 = 0.0f, winY0 = 0.0f, scaleX = 1.0f, scaleY = 1.0f;
    int width = bmW, height = bmH, outX = 0, outY = 0;
    if (isRegion)
    {
        winX0 = (float)rx0; winY0 = (float)ry0;
        width = rx1 - rx0; height = ry1 - ry0;
        outX = rx0; outY = ry0;
    }
    else if (isCrop)
    {
        winX0 = (float)rx0; winY0 = (float)ry0;
        width = bmW; height = bmH;
    }
    else if (isBlowup)
    {
        winX0 = (float)rx0; winY0 = (float)ry0;
        scaleX = (float)bmW / (float)(rx1 - rx0);
        scaleY = (float)bmH / (float)(ry1 - ry0);
    }

    // Which view: explicit per-frame view, else the camera node, else
    // the viewport parameters given to Open().
    ViewParams view;
    if (vp)
        view = *vp;
    else if (!ViewFromCameraNode(viewNode, t, fullW, view))
        view = viewParams;

    GrLogOpen();
    if (isRegion || isCrop || isBlowup)
        GrLog(_T("%s: pixels %d,%d - %d,%d of %d x %d, output %d x %d"),
              isRegion ? _T("Region") : (isCrop ? _T("Crop") : _T("Blowup")),
              rx0, ry0, rx1, ry1, fullW, fullH, width, height);

    // Renderers must broadcast this before evaluating the scene (Max SDK):
    // Hair and Fur builds its geometry-mode hairs into the mesh then.
    if (!RP.inMtlEdit)
        BroadcastNotification(NOTIFY_RENDER_PREEVAL, (void*)&t);

    // --- Export (main thread: the Max SDK is not thread-safe) ---
    if (prog)
        prog->SetTitle(_T("GPU Render: exporting scene"));
    DWORD t0 = GetTickCount();

    RtSceneData localData;
    RtSceneData& data = keepExport ? kept : localData;
    ExportInput in;
    in.root         = sceneNode;
    in.t            = t;
    in.rp           = &RP;
    in.frp          = &frp;
    in.view         = &view;
    in.width        = fullW;
    in.height       = fullH;
    in.pixelAspect  = tobm->Aspect();
    in.defLights    = defLights.empty() ? NULL : &defLights[0];
    in.numDefLights = (int)defLights.size();
    in.shutter      = motionBlur ? (shutter < 0.01f ? 0.01f : (shutter > 2.0f ? 2.0f : shutter)) : 0.0f;
    in.clay         = clayRender != FALSE;
    // Animation: from the second frame since Open, keep each object's
    // triangles and BVH and reuse them while its shape is unchanged (Max's
    // validity interval), as ActiveShade does. Every object becomes an
    // instance for this (tracing is a few percent slower, exporting much
    // faster). Close frees the cache.
    const bool animFrame = !keepExport && framesSinceOpen > 0;
    if (animFrame && !animCache)
    {
        GeomCacheClear();               // nothing from another render
        animCache = true;
    }
    in.instanceAll  = keepExport || animFrame;   // ActiveShade / animation
    // mr Photographic Exposure Control: read before exporting (it scales
    // the mr Sun and mr Sky, gMrPhysBoost).
    gMrPhysBoost = 1.0f;
    gRtBvhCache = keepExport || animFrame;   // reuse unchanged objects' BVHs
    gGeomCacheOn = keepExport || animFrame;  // ... and their triangles
    MrPhoto mrPhoto;
    if (RP.pToneOp && !RP.pToneOp->TestAFlag(A_TONEOP_DISABLED)) mrPhoto.Read(RP.pToneOp, t);
    if (keepExport && reuseExport && keptValid)
        GrLog(_T("ActiveShade: scene unchanged since the quick pass - not exported again"));
    else
    {
        if (keepExport) kept = RtSceneData();
        ExportScene(in, data, lastStats);
        keptValid = keepExport;
    }

    // Motion blur: moving objects were exported as moving instances; a
    // moving render camera blurs everything.
    if (in.shutter > 0.0f)
    {
        data.motionBlur = lastStats.moving > 0 ? 1 : 0;
        TimeValue half = (TimeValue)(in.shutter * 0.5f * GetTicksPerFrame() + 0.5f);
        ViewParams v0, v1;
        if (!vp && viewNode && half > 0 && ViewFromCameraNode(viewNode, t - half, fullW, v0)
            && ViewFromCameraNode(viewNode, t + half, fullW, v1))
        {
            RtCamera c0, c1;
            memset(&c0, 0, sizeof(c0)); memset(&c1, 0, sizeof(c1));
            MakeCamera(v0, fullW, fullH, tobm->Aspect(), c0);
            MakeCamera(v1, fullW, fullH, tobm->Aspect(), c1);
            float d = rtLength(c0.trans - c1.trans) + rtLength(c0.row0 - c1.row0)
                    + rtLength(c0.row1 - c1.row1) + rtLength(c0.row2 - c1.row2);
            if (d > 1e-5f * (1.0f + rtLength(c0.trans)))
            {
                RtCamera& c = data.cam;
                c.row0 = c0.row0; c.row1 = c0.row1; c.row2 = c0.row2; c.trans = c0.trans;
                c.row0b = c1.row0; c.row1b = c1.row1; c.row2b = c1.row2; c.transb = c1.trans;
                c.moving = 1;
                data.motionBlur = 1;
                GrLog(_T("Motion blur: the camera moves %.1f units during the shutter"), rtLength(c0.trans - c1.trans));
            }
        }
    }

    // Render only the window: shift and scale the camera.
    if (isRegion || isCrop || isBlowup)
    {
        RtCamera& c = data.cam;
        c.cx = (c.cx - winX0) * scaleX;
        c.cy = (c.cy - winY0) * scaleY;
        c.xscale *= scaleX;
        c.yscale *= scaleY;
        c.pixelSpread /= scaleX;
        c.winX0 = winX0; c.winY0 = winY0;
        c.winInv = 1.0f / scaleX;
    }

    // Exposure (manual stops) and depth of field from the render camera.
    {
        float stops = powf(2.0f, exposureEV);
        data.exposure = rtV(stops, stops, stops);
        if (exposureEV != 0.0f)
            GrLog(_T("Exposure: %+.1f stops"), exposureEV);

        INode* camNode = viewNode;
        Object* camObj = camNode ? camNode->EvalWorldState(t).obj : NULL;
        CameraObject* co = (camObj && camObj->SuperClassID() == CAMERA_CLASS_ID)
                           ? static_cast<CameraObject*>(camObj) : NULL;
        TSTR camCls;
        if (camObj) camObj->GetClassName(camCls);
        if (camObj && _tcsnicmp(camCls.data(), _T("VRay"), 4) == 0)
            GrLog(_T("Camera %s: V-Ray camera settings (exposure, depth of field) not supported - ignored"),
                  camCls.data());

        // Depth of field: the camera's Depth of Field multi-pass effect
        // (its sample radius is the lens radius), else this panel's f-stop
        // with the lens of a 36 mm film at the camera's field of view.
        Interval iv = FOREVER;
        IMultiPassCameraEffect* fx = (co && co->GetMultiPassEffectEnabled(t, iv)) ? co->GetIMultiPassCameraEffect() : NULL;
        float radius = fx ? PbFloat(fx, _T("sampleRadius"), t, 0.0f) : 0.0f;
        // Per-camera f-stop: the camera's "Depth of Field (mental ray)"
        // multi-pass effect, focused at the camera's target distance.
        float camFStop = fx ? PbFloat(fx, _T("fStop"), t, 0.0f) : 0.0f;
        if (co && camFStop > 0.0f && !data.cam.ortho)
        {
            float N = camFStop < 0.5f ? 0.5f : camFStop;
            float fov = co->GetFOV(t);
            float focal = 18.0f / tanf(0.5f * (fov > 0.01f ? fov : 0.01f));      // mm, 36 mm film
            float mmPerUnit = (float)GetMasterScale(UNITS_MILLIMETERS);
            if (mmPerUnit <= 0.0f) mmPerUnit = 1.0f;
            float focus = FocusDistance(co, camNode, t);
            data.cam.lensRadius = 0.5f * focal / N / mmPerUnit;
            data.cam.focusDist = focus > 0.0f ? focus : 1.0f;
            GrLog(_T("Depth of field (camera's mental ray effect): %.0f mm lens at f/%.1f, focus at %.1f units, lens radius %.3f units"),
                  focal, N, data.cam.focusDist, data.cam.lensRadius);
        }
        else if (co && radius > 0.0f)
        {
            float focus = PbInt(fx, _T("useTargetDistance"), t, 1) ? FocusDistance(co, camNode, t)
                                                                  : PbFloat(fx, _T("focalDepth"), t, 100.0f);
            data.cam.lensRadius = radius;
            data.cam.focusDist = focus > 0.0f ? focus : 1.0f;
            GrLog(_T("Depth of field (camera multi-pass effect): radius %.2f, focus at %.1f units"),
                  radius, data.cam.focusDist);
        }
        else if (co && dofEnabled && !data.cam.ortho)
        {
            float N = fStop < 0.5f ? 0.5f : fStop;
            float fov = co->GetFOV(t);
            float focal = 18.0f / tanf(0.5f * (fov > 0.01f ? fov : 0.01f));      // mm, 36 mm film
            float mmPerUnit = (float)GetMasterScale(UNITS_MILLIMETERS);
            if (mmPerUnit <= 0.0f) mmPerUnit = 1.0f;
            float focus = FocusDistance(co, camNode, t);
            data.cam.lensRadius = 0.5f * focal / N / mmPerUnit;
            data.cam.focusDist = focus > 0.0f ? focus : 1.0f;
            GrLog(_T("Depth of field: %.0f mm lens at f/%.1f, focus at the target (%.1f units), lens radius %.3f units"),
                  focal, N, data.cam.focusDist, data.cam.lensRadius);
        }
        else if (dofEnabled)
            GrLog(_T("Depth of field: needs a camera view (with a target distance) - ignored"));
        if (data.cam.lensRadius > 0.0f && bladeCount >= 3)
        {
            data.cam.blades = bladeCount > 16 ? 16 : bladeCount;
            GrLog(_T("Depth of field: %d aperture blades"), data.cam.blades);
        }
    }

    // Texture memory: the user's size limit, then whatever it takes for
    // the scene to fit on the smallest GPU.
    {
        size_t texBudget = 0;
        size_t gpuMem = (!forceCPU && gGpu.Available()) ? gGpu.MinMemory() : 0;
        if (gpuMem > 0)
        {
            const double MB = 1024.0 * 1024.0;
            double other = (double)(data.GpuBytes() - data.texels.size() * sizeof(unsigned int));
            // Keep room for the CUDA context and at least some frame buffer.
            double usable = (double)gpuMem * 0.85 - 400.0 * MB - other;
            texBudget = usable > 4.0 * MB ? (size_t)(usable / sizeof(unsigned int)) : (size_t)(1024 * 1024);
        }
        size_t before = data.texels.size();
        // Compression first (4-8x smaller, little visible loss): when asked
        // for, or when the textures would otherwise be shrunk to fit.
        // Normal and bump maps stay as they are (blocks would show).
        if (!data.textures.empty() && (texCompress || (texBudget > 0 && data.texels.size() > texBudget)))
        {
            std::vector<unsigned char> keep(data.textures.size(), 0);
            for (size_t i = 0; i < data.materials.size(); i++)
            {
                const RtMaterial& m = data.materials[i];
                if (m.normalMap.tex >= 0 && m.normalMap.tex < (int)keep.size()) keep[m.normalMap.tex] = 1;
                if (m.bumpMap.tex >= 0 && m.bumpMap.tex < (int)keep.size()) keep[m.bumpMap.tex] = 1;
            }
            DWORD tc = GetTickCount();
            int nc = data.CompressTextures(keep);
            GrLog(_T("Textures: %d of %d compressed%s in %.2fs: %.0f MB -> %.0f MB (normal and bump maps kept)"),
                  nc, (int)data.textures.size(), texCompress ? _T("") : _T(" to fit the GPU"),
                  (GetTickCount() - tc) / 1000.0f, before * 4.0 / (1024.0 * 1024.0), data.texels.size() * 4.0 / (1024.0 * 1024.0));
            before = data.texels.size();
        }
        std::vector<std::string> tlog;
        int shrunk = data.LimitTextures(texLimit, texBudget, &tlog);
        if (shrunk > 0)
        {
            GrLog(_T("Textures: %d shrunk to fit (limit %d px, GPU budget %.0f MB): %.0f MB -> %.0f MB"),
                  shrunk, texLimit, texBudget * 4.0 / (1024.0 * 1024.0),
                  before * 4.0 / (1024.0 * 1024.0), data.texels.size() * 4.0 / (1024.0 * 1024.0));
            for (size_t i = 0; i < tlog.size(); i++)
                GrLog(_T("  %hs"), tlog[i].c_str());
        }
    }

    // Render elements to fill in (enabled, with an output bitmap).
    std::vector<ElemOut> elems;
    bool needAov = false;
    {
        IRenderElementMgr* mgr = RP.GetRenderElementMgr();
        int n = (mgr && mgr->GetElementsActive()) ? mgr->NumRenderElements() : 0;
        for (int i = 0; i < n; i++)
        {
            IRenderElement* el = mgr->GetRenderElement(i);
            if (!el || !el->IsEnabled()) continue;
            ElemOut eo;
            eo.el = el;
            eo.kind = ElementKind(el);
            eo.name = el->ElementName();
            TSTR cls;
            el->GetClassName(cls);
            if (eo.kind < 0)
            {
                GrLog(_T("Render element \"%s\" (%s): not supported - left empty"), eo.name.data(), cls.data());
                continue;
            }
            PBBitmap* pb = NULL;
            el->GetPBBitmap(pb);
            eo.bm = pb ? pb->bm : NULL;
            if (!eo.bm)
            {
                GrLog(_T("Render element \"%s\": Max gave no image to fill - skipped"), eo.name.data());
                continue;
            }
            if (eo.bm->Width() != bmW || eo.bm->Height() != bmH)
            {
                GrLog(_T("Render element \"%s\": image size %d x %d differs from the render - skipped"),
                      eo.name.data(), eo.bm->Width(), eo.bm->Height());
                continue;
            }
            if (ElementAov(eo.kind) >= 0 && !(eo.kind == EK_DIFFUSE && !PbInt(el, _T("lightingOn"), t, 1)))
                needAov = true;
            elems.push_back(eo);
            GrLog(_T("Render element \"%s\" (%s)"), eo.name.data(), cls.data());
        }
    }

    DWORD t1 = GetTickCount();
    lastExportMs = t1 - t0;

    // Check scene: report and stop before tracing.
    if (checkOnly)
    {
        const double MB = 1024.0 * 1024.0;
        double sceneMB = data.GpuBytes() / MB;
        double frameMB = (double)width * height * 48.0 / MB;
        checkReport.printf(_T("%d objects, %d triangles, %d materials, %d maps, %d lights%s\n\n")
                           _T("GPU memory: scene %.0f MB, frame about %.0f MB (less in bucket mode)."),
                           lastStats.objects, lastStats.faces, lastStats.materials, lastStats.textures,
                           lastStats.lights, lastStats.defaultLights ? _T(" (default lights)") : _T(""),
                           sceneMB, frameMB);
        if (lastStats.instances > 0)
        {
            TSTR in;
            in.printf(_T("\nInstancing: %d objects share %d meshes (each mesh is stored once)."),
                      lastStats.instances, lastStats.meshes);
            checkReport += in;
        }
        size_t gpuMem = gGpu.Available() ? gGpu.MinMemory() : 0;
        if (gpuMem > 0)
        {
            TSTR g;
            g.printf(_T("\nSmallest GPU: %.0f MB%s"), gpuMem / MB,
                     sceneMB + 400.0 > gpuMem / MB * 0.85 ? _T(" - the scene may NOT fit; textures will be shrunk.") : _T(" - fits."));
            checkReport += g;
        }
        int nw = 0;
        const TSTR& warn = GrWarnings(nw);
        if (nw == 0)
            checkReport += _T("\n\nNo problems found: everything in the scene is supported.");
        else
        {
            TSTR head;
            head.printf(_T("\n\n%d warning%s:\n"), nw, nw == 1 ? _T("") : _T("s"));
            checkReport += head;
            checkReport += warn;
            if (nw > 30)
            {
                TSTR more;
                more.printf(_T("... and %d more (see gpurender_log.txt in the temp folder)."), nw - 30);
                checkReport += more;
            }
        }
        GrLog(_T("Scene check only: not traced."));
        GrLogClose();
        return 1;
    }

    // --- Trace ---
    const int aa = aaGrid < 1 ? 1 : (aaGrid > 8 ? 8 : aaGrid);
    data.maxDepth = maxDepth < 0 ? 0 : (maxDepth > 16 ? 16 : maxDepth);
    data.giEnabled = giEnabled ? 1 : 0;
    data.giBounces = giBounces < 1 ? 1 : (giBounces > 8 ? 8 : giBounces);
    // Glossy (blurry) reflections and refractions are sampled one ray at
    // a time, so they need the extra paths even with GI off.
    bool glossy = SceneHasGlossy(data);
    // Ambient occlusion element: its ray length (auto: 5% of the scene's size).
    for (size_t e = 0; e < elems.size(); e++)
        if (elems[e].kind == EK_AO)
        {
            float diag = data.eps * 1e5f;           // BuildBVH: eps = 1e-5 x scene diagonal
            data.aoDist = aoDistance > 0.0f ? aoDistance : 0.05f * diag;
            GrLog(_T("Ambient occlusion element: rays %.1f units long%s"), data.aoDist,
                  aoDistance > 0.0f ? _T("") : _T(" (5% of the scene)"));
        }
    bool multiPath = giEnabled || glossy || data.motionBlur || data.aoDist > 0.0f;
    data.pathsPerSample = multiPath ? (giPaths < 1 ? 1 : giPaths) : 1;
    data.lightSamples = lightSamples < 1 ? 1 : lightSamples;
    data.lightPicks = lightPicks < 0 ? 0 : lightPicks;
    if (data.lightPicks > 0 && (int)data.lights.size() > 2 * data.lightPicks)
        GrLog(_T("Many lights: %d lights, up to %d shadow-tested per shading point (chosen by their brightness there)"),
              (int)data.lights.size(), data.lightPicks);
    data.skyMult = skyMult;
    // Clamp rare very bright samples (fireflies): 10 x the scene's light
    // level (at least 10), so daylight in physical units (mr Sun / mr Sky,
    // sky radiance 20-100) isn't clamped along with the fireflies.
    {
        float level = rtMax3(data.skyColor) * skyMult;
        for (size_t i = 0; i < data.lights.size(); i++)
            if (data.lights[i].type == RT_LIGHT_DIRECT) level = rtMaxf(level, rtMax3(data.lights[i].color));
        if ((data.envMode == RT_ENV_LATLONG || data.envMode == RT_ENV_SKYLIGHT) && !data.envTexels.empty())
        {
            double sum = 0.0;
            size_t n = data.envTexels.size() / 3;
            for (size_t i = 0; i < n; i++) sum += rtMax3(rtV(data.envTexels[i * 3], data.envTexels[i * 3 + 1], data.envTexels[i * 3 + 2]));
            level = rtMaxf(level, (float)(sum / (n ? n : 1)) * skyMult);
        }
        level *= rtMax3(data.exposure);
        data.sampleClamp = multiPath ? 10.0f * rtMaxf(1.0f, level) : 0.0f;
        if (multiPath && level > 1.0f) GrLog(_T("Firefly clamp: %.0f (scene light level %.1f)"), data.sampleClamp, level);
    }
    if (glossy && !giEnabled)
        GrLog(_T("Glossy materials: %d paths per sample with GI off"), data.pathsPerSample);
    std::vector<float> rgba((size_t)width * height * 4, 0.0f);
    std::vector<float> aov(needAov ? (size_t)width * height * RT_AOV_COUNT * 3 : 0, 0.0f);
    data.aaScale = 1.0f / aa;
    // Animation with the denoiser (frames after the first of one render
    // session): when the camera moves, each frame gets its own noise
    // pattern, which the temporal filter averages out; with a still camera
    // the same pattern keeps still areas steady.
    const bool animation = denoise && denoiseAmt > 0.0f;
    if (animation && history.w == width && history.h == height)
    {
        const RtCamera& a = history.cam;
        const RtCamera& b = data.cam;
        float moved = rtLength(a.trans - b.trans) + rtLength(a.row0 - b.row0) + rtLength(a.row1 - b.row1)
                    + rtLength(a.row2 - b.row2) + fabsf(a.xscale - b.xscale) / rtMaxf(fabsf(b.xscale), 1e-6f);
        if (moved > 1e-5f || b.moving)
            data.frameSeed = rtHash((unsigned int)t) | 1u;
    }
    // Caustics: the photon map, after the BVH (the photons are traced on
    // the CPU, on all cores) and before tracing.
    if (caustics)
    {
        DWORD tc = GetTickCount();
        int sent = 0;
        float rad = 0.0f;
        // The same seed every frame: photons don't depend on the camera, so a
        // still part of the scene keeps the same photon map (no boiling in
        // animations; a new seed per frame measured 0.7 levels of flicker).
        int kept = data.BuildPhotons(causticPhotons, causticRadius, 0x5bd1e995u, sent, rad);
        if (kept > 0)
            GrLog(_T("Caustics: %d of %d photons reached a diffuse surface through glass or mirrors, gather radius %.3g, %.2fs"),
                  kept, sent, rad, (GetTickCount() - tc) / 1000.0f);
        else
            GrLog(_T("Caustics: none (%s)"), sent > 0 ? _T("no photon got through the glass / mirrors") : _T("no glass or mirror objects, or no lights"));
    }
    RtScene scene = data.View();
    BitmapMonitor mon(tobm, prog, width, height, outX, outY);
    // Max's exposure control (Rendering > Environment > Exposure Control).
    ToneOperator* tone = RP.pToneOp;
    if (tone && tone->TestAFlag(A_TONEOP_DISABLED)) tone = NULL;
    if (tone)
    {
        Interval iv = FOREVER;
        tone->Update(t, iv);
        mon.tone = tone;
        mon.toneBG = tone->GetProcessBackground();
        mon.mrp = mrPhoto;
        mon.cam = data.cam;
        TSTR cls;
        tone->GetClassName(cls);
        GrLog(_T("Exposure control: %s (physical scale %.0f%s)"), cls.data(), tone->GetPhysicalUnit(t),
              mon.toneBG ? _T(", background too") : _T(""));
    }

    bool aborted = false;
    bool done = false;
    double pathsTaken = 0.0;
    if (!forceCPU && gGpu.Available())
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: tracing on GPU"));
        TSTR err;
        GrcRenderStats gs;
        memset(&gs, 0, sizeof(gs));
        GrcOptions opt;
        memset(&opt, 0, sizeof(opt));
        opt.bucketMode = bucketsAlways ? 1 : 0;
        opt.aov = needAov ? &aov[0] : NULL;
        opt.timeLimit = timeLimit;
        opt.wavefront = wavefront ? 1 : 0;
        int r = gGpu.Render(scene, width, height, aa, noiseThresh, opt, &rgba[0], GpuProgress, &mon, err, gs);
        pathsTaken = gs.samplesTaken;
        if (gs.freeMB > 0.0)
        {
            if (gs.buckets > 0)
                lastMemInfo.printf(_T("GPU memory: scene %.0f MB, buckets %d x %d rows (%.0f MB), %.0f MB free"),
                                   gs.sceneMB, gs.buckets, gs.bandRows, gs.frameMB, gs.freeMB);
            else
                lastMemInfo.printf(_T("GPU memory: scene %.0f MB, frame %.0f MB, %.0f MB free"),
                                   gs.sceneMB, gs.frameMB, gs.freeMB);
            GrLog(_T("%s"), lastMemInfo.data());
        }
        if (gs.totalSamples > 0.0)
            GrLog(_T("Adaptive sampling: %.0f%% of the maximum samples taken (noise threshold %.3f, 8 x 8 tiles)%s"),
                  100.0 * gs.samplesTaken / gs.totalSamples, noiseThresh,
                  gs.timedOut ? _T(", stopped at the time limit") : _T(""));
        if (r == GRC_ERROR)
        {
            // Fall back to the CPU so the user still gets an image.
            lastError = _T("GPU failed, used CPU: ");
            lastError += err;
            std::fill(rgba.begin(), rgba.end(), 0.0f);
            std::fill(aov.begin(), aov.end(), 0.0f);
            mon.Reset();
        }
        else
        {
            aborted = (r == GRC_ABORTED);
            lastDevice = gGpu.Status();
            if (wavefront) lastDevice += _T(" (wavefront)");
            done = true;
        }
    }
    if (!done)
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: tracing on CPU"));
        CpuRenderResult res = CpuRender(scene, width, height, aa, &rgba[0], &mon, needAov ? &aov[0] : NULL);
        aborted = res.aborted;
        lastDevice.printf(_T("CPU, %d threads"), res.threads);
        if (res.crashed)
            lastError = _T("Render stopped: internal error in the tracer.");
    }

    // Stopped by the user: if every pixel has had at least one pass, the
    // image is whole, only noisier, so it is still denoised, tone mapped
    // and written to the render elements; otherwise left as it is (the
    // denoiser would smear the unfinished parts).
    const bool whole = !aborted || mon.AllRowsSeen();
    if (aborted)
        GrLog(whole ? _T("Stopped: every pixel had at least one pass - finishing the image as it is")
                    : _T("Stopped before the first pass finished - image left as rendered"));
    if (denoise && denoiseAmt > 0.0f && whole)
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: denoising"));
        DWORD td = GetTickCount();
        try
        {
            DenoiseGuide guide;
            DenoiseComputeGuide(scene, width, height, guide);
            DWORD tg = GetTickCount();
            TSTR derr;
            bool onGpu = !forceCPU && gGpu.Denoise(&rgba[0], guide, denoiseAmt, derr);
            if (!onGpu)
            {
                if (derr.Length() > 0) GrLog(_T("GPU denoising unavailable (%s), using the CPU"), derr.data());
                DenoiseImage(&rgba[0], guide, denoiseAmt);
            }
            // The noisy path-traced render elements too (not glow or background).
            if (needAov)
            {
                std::vector<float> tmp((size_t)width * height * 4);
                const int dn[] = { RT_AOV_DIFFUSE, RT_AOV_SPECULAR, RT_AOV_REFLECT, RT_AOV_REFRACT, RT_AOV_LIGHTING, RT_AOV_AO };
                for (int k = 0; k < 6; k++)
                {
                    bool wanted = false;
                    for (size_t e = 0; e < elems.size(); e++) wanted = wanted || ElementAov(elems[e].kind) == dn[k];
                    if (!wanted) continue;
                    const size_t np = (size_t)width * height;
                    for (size_t p = 0; p < np; p++)
                    {
                        const float* a = &aov[(p * RT_AOV_COUNT + dn[k]) * 3];
                        tmp[p * 4 + 0] = a[0]; tmp[p * 4 + 1] = a[1]; tmp[p * 4 + 2] = a[2]; tmp[p * 4 + 3] = 1.0f;
                    }
                    TSTR e2;
                    if (!(onGpu && gGpu.Denoise(&tmp[0], guide, denoiseAmt, e2)))
                        DenoiseImage(&tmp[0], guide, denoiseAmt);
                    for (size_t p = 0; p < np; p++)
                    {
                        float* a = &aov[(p * RT_AOV_COUNT + dn[k]) * 3];
                        a[0] = tmp[p * 4 + 0]; a[1] = tmp[p * 4 + 1]; a[2] = tmp[p * 4 + 2];
                    }
                }
            }
            if (animation)
            {
                int reused = TemporalFilter(&rgba[0], guide, scene.cam, history);
                if (history.w == width && (reused > 0 || history.outside + history.badDepth + history.badNormal > 0))
                    GrLog(_T("Temporal filter: %d%% of pixels blended with the previous frame%s (not: %d outside, %d depth, %d normal)"),
                          (int)(100.0 * reused / ((double)width * height)), data.frameSeed ? _T(" (camera moving)") : _T(""),
                          history.outside, history.badDepth, history.badNormal);
            }
            std::vector<unsigned char> all(height, 1);
            mon.Reset();
            mon.Update(&rgba[0], &all[0], height);
            GrLog(_T("Denoised (strength %.2f): guide %.2fs, filter %.2fs on the %s"), denoiseAmt,
                  (tg - td) / 1000.0f, (GetTickCount() - tg) / 1000.0f, onGpu ? _T("GPU") : _T("CPU"));
        }
        catch (...)
        {
            GrLog(_T("Denoising failed; image left as rendered"));
        }
    }

    // Exposure controls that measure the image do it now, on the finished
    // render; then the frame buffer is filled again with the final mapping.
    if (tone && whole)
    {
        GrToneContext ctx(tone, &rgba[0], width, height, viewParams);
        if (!tone->BuildMaps(t, ctx))
            GrLog(_T("Exposure control: could not measure the image - using its current settings"));
        else if (ctx.samples > 0)
            GrLog(_T("Exposure control: measured %d pixels"), ctx.samples);
        std::vector<unsigned char> all(height, 1);
        mon.Reset();
        mon.Update(&rgba[0], &all[0], height);
    }

    if (!elems.empty() && whole)
        WriteElements(elems, scene, data, aov, rgba, width, height, aa, outX, outY, t);

    lastTraceMs = GetTickCount() - t1;
    if (pathsTaken > 0.0 && lastTraceMs > 0)
        GrLog(_T("Speed: %.0f million paths in %.1fs = %.2f million paths/s"),
              pathsTaken / 1e6, lastTraceMs / 1000.0, pathsTaken / 1e6 / (lastTraceMs / 1000.0));
    GrLog(_T("Trace: %s, AA %d, depth %d, GI %s (bounces %d, paths %d), light samples %d, sky x%.2f, export %.2fs, trace %.2fs%s%s%s"),
          lastDevice.data(), aa, data.maxDepth, data.giEnabled ? _T("on") : _T("off"), data.giBounces,
          data.pathsPerSample, data.lightSamples, data.skyMult, lastExportMs / 1000.0f, lastTraceMs / 1000.0f, aborted ? _T(", aborted") : _T(""),
          lastError.Length() ? _T(", ") : _T(""), lastError.data());
    GrLogClose();

    if (!keepExport)
    {
        // Animation time report (a single frame writes it too: one line).
        DWORD ms = GetTickCount() - t0;
        int frame = t / GetTicksPerFrame();
        if (framesSinceOpen == 0)
            GrFrameNote(true, _T("frame  export_s  trace_s  total_s  objects_reused"));
        GrFrameNote(false, _T("%5d  %8.2f  %7.2f  %7.2f  %d"), frame, lastExportMs / 1000.0f, lastTraceMs / 1000.0f,
                    ms / 1000.0f, lastStats.cachedObjects);
        if (ms > animSlowMs) { animSlowMs = ms; animSlowFrame = frame; }
        framesSinceOpen++;
    }

    gLast.valid = true;
    gLast.stats = lastStats;
    gLast.exportMs = lastExportMs;
    gLast.traceMs = lastTraceMs;
    gLast.device = lastDevice;
    gLast.error = lastError;
    gLast.memInfo = lastMemInfo;

    tobm->RefreshWindow();
    if (activeDlg)
        activeDlg->UpdateInfo();

    return aborted ? 0 : 1;
}

//---------------------------------------------------------------------
// Save / load
//---------------------------------------------------------------------
#define CHUNK_FORCE_CPU 0x0100
#define CHUNK_AA_GRID   0x0110
#define CHUNK_MAX_DEPTH 0x0120
#define CHUNK_GI        0x0130
#define CHUNK_GI_BOUNCE 0x0140
#define CHUNK_GI_PATHS  0x0150
#define CHUNK_LIGHT_SMP 0x0160
#define CHUNK_SKY_MULT  0x0170
#define CHUNK_NOISE     0x0180
#define CHUNK_TEX_LIMIT 0x0190
#define CHUNK_BUCKETS   0x01A0
#define CHUNK_EXPOSURE  0x01B0
#define CHUNK_DENOISE   0x01C0
#define CHUNK_DN_AMT    0x01D0
#define CHUNK_DOF       0x01E0
#define CHUNK_FSTOP     0x01F0
#define CHUNK_MBLUR     0x0200
#define CHUNK_SHUTTER   0x0210
#define CHUNK_TEXCOMP   0x0220
#define CHUNK_CLAY      0x0230
#define CHUNK_AODIST    0x0240
#define CHUNK_BLADES    0x0250
#define CHUNK_TLIMIT    0x0260
#define CHUNK_LPICKS    0x0270
#define CHUNK_CAUSTICS  0x0280
#define CHUNK_CPHOTONS  0x0290
#define CHUNK_CRADIUS   0x02A0

static void SaveInt(ISave* isave, USHORT id, int v)
{
    ULONG nb;
    isave->BeginChunk(id);
    isave->Write(&v, sizeof(v), &nb);
    isave->EndChunk();
}

IOResult GPURenderer::Save(ISave* isave)
{
    SaveInt(isave, CHUNK_FORCE_CPU, forceCPU);
    SaveInt(isave, CHUNK_AA_GRID, aaGrid);
    SaveInt(isave, CHUNK_MAX_DEPTH, maxDepth);
    SaveInt(isave, CHUNK_GI, giEnabled);
    SaveInt(isave, CHUNK_GI_BOUNCE, giBounces);
    SaveInt(isave, CHUNK_GI_PATHS, giPaths);
    SaveInt(isave, CHUNK_LIGHT_SMP, lightSamples);
    SaveInt(isave, CHUNK_LPICKS, lightPicks);
    SaveInt(isave, CHUNK_CAUSTICS, caustics);
    SaveInt(isave, CHUNK_CPHOTONS, causticPhotons);
    {
        ULONG nb;
        isave->BeginChunk(CHUNK_CRADIUS);
        isave->Write(&causticRadius, sizeof(causticRadius), &nb);
        isave->EndChunk();
    }
    SaveInt(isave, CHUNK_TEX_LIMIT, texLimit);
    SaveInt(isave, CHUNK_BUCKETS, bucketsAlways);
    SaveInt(isave, CHUNK_DENOISE, denoise);
    SaveInt(isave, CHUNK_DOF, dofEnabled);
    SaveInt(isave, CHUNK_MBLUR, motionBlur);
    SaveInt(isave, CHUNK_TEXCOMP, texCompress);
    SaveInt(isave, CHUNK_CLAY, clayRender);
    SaveInt(isave, CHUNK_BLADES, bladeCount);
    {
        ULONG nb;
        isave->BeginChunk(CHUNK_SKY_MULT);
        isave->Write(&skyMult, sizeof(skyMult), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_NOISE);
        isave->Write(&noiseThresh, sizeof(noiseThresh), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_TLIMIT);
        isave->Write(&timeLimit, sizeof(timeLimit), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_EXPOSURE);
        isave->Write(&exposureEV, sizeof(exposureEV), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_DN_AMT);
        isave->Write(&denoiseAmt, sizeof(denoiseAmt), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_FSTOP);
        isave->Write(&fStop, sizeof(fStop), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_SHUTTER);
        isave->Write(&shutter, sizeof(shutter), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_AODIST);
        isave->Write(&aoDistance, sizeof(aoDistance), &nb);
        isave->EndChunk();
    }
    return IO_OK;
}

IOResult GPURenderer::Load(ILoad* iload)
{
    ULONG nb;
    IOResult res;
    while (IO_OK == (res = iload->OpenChunk()))
    {
        int v = 0;
        switch (iload->CurChunkID())
        {
        case CHUNK_FORCE_CPU: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) forceCPU = v; break;
        case CHUNK_AA_GRID:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) aaGrid = v; break;
        case CHUNK_MAX_DEPTH: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) maxDepth = v; break;
        case CHUNK_GI:        if (iload->Read(&v, sizeof(v), &nb) == IO_OK) giEnabled = v; break;
        case CHUNK_GI_BOUNCE: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) giBounces = v; break;
        case CHUNK_GI_PATHS:  if (iload->Read(&v, sizeof(v), &nb) == IO_OK) giPaths = v; break;
        case CHUNK_LIGHT_SMP: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) lightSamples = v; break;
        case CHUNK_LPICKS:    if (iload->Read(&v, sizeof(v), &nb) == IO_OK) lightPicks = v; break;
        case CHUNK_CAUSTICS:  if (iload->Read(&v, sizeof(v), &nb) == IO_OK) caustics = v; break;
        case CHUNK_CPHOTONS:  if (iload->Read(&v, sizeof(v), &nb) == IO_OK) causticPhotons = v; break;
        case CHUNK_CRADIUS:   iload->Read(&causticRadius, sizeof(causticRadius), &nb); break;
        case CHUNK_SKY_MULT:  iload->Read(&skyMult, sizeof(skyMult), &nb); break;
        case CHUNK_NOISE:     iload->Read(&noiseThresh, sizeof(noiseThresh), &nb); break;
        case CHUNK_TLIMIT:    iload->Read(&timeLimit, sizeof(timeLimit), &nb); break;
        case CHUNK_TEX_LIMIT: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) texLimit = v; break;
        case CHUNK_BUCKETS:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) bucketsAlways = v; break;
        case CHUNK_EXPOSURE:  iload->Read(&exposureEV, sizeof(exposureEV), &nb); break;
        case CHUNK_DENOISE:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) denoise = v; break;
        case CHUNK_DN_AMT:    iload->Read(&denoiseAmt, sizeof(denoiseAmt), &nb); break;
        case CHUNK_DOF:       if (iload->Read(&v, sizeof(v), &nb) == IO_OK) dofEnabled = v; break;
        case CHUNK_FSTOP:     iload->Read(&fStop, sizeof(fStop), &nb); break;
        case CHUNK_MBLUR:     if (iload->Read(&v, sizeof(v), &nb) == IO_OK) motionBlur = v; break;
        case CHUNK_TEXCOMP:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) texCompress = v; break;
        case CHUNK_CLAY:      if (iload->Read(&v, sizeof(v), &nb) == IO_OK) clayRender = v; break;
        case CHUNK_AODIST:    iload->Read(&aoDistance, sizeof(aoDistance), &nb); break;
        case CHUNK_BLADES:    if (iload->Read(&v, sizeof(v), &nb) == IO_OK) bladeCount = v; break;
        case CHUNK_SHUTTER:   iload->Read(&shutter, sizeof(shutter), &nb); break;
        }
        iload->CloseChunk();
    }
    return IO_OK;
}

void GPURenderer::Close(HWND hwnd, RendProgressCallback* prog)
{
    if (renderBegun && sceneNode)
    {
        GrRenderState(sceneNode, GetCOREInterface()->GetTime(), false);
        if (!RP.inMtlEdit) BroadcastNotification(NOTIFY_POST_RENDER);
    }
    renderBegun = false;
    sceneNode = NULL;
    viewNode  = NULL;
    if (framesSinceOpen > 1)
    {
        DWORD ms = GetTickCount() - animStartMs;
        GrFrameNote(false, _T("%d frames in %.1f s (%.2f s a frame); slowest frame %d (%.2f s)"),
                    framesSinceOpen, ms / 1000.0f, ms / 1000.0f / framesSinceOpen, animSlowFrame, animSlowMs / 1000.0f);
    }
    if (animCache)
    {
        GeomCacheClear();
        RtBvhCacheClear();
        animCache = false;
    }
    framesSinceOpen = 0;
}

//---------------------------------------------------------------------
// ActiveShade (interactive rendering). Max asks the renderer for
// IInteractiveRender; while a session is open GPU Render watches the
// scene (references to every node: moves, object, modifier, material and
// light edits), the time and the viewport's view, and re-renders: first a
// quick pass (1 sample per pixel, 1 path, denoised), then, once nothing
// changes, a pass with the panel's settings. Renders run on Max's main
// thread from a 100 ms timer. Not watched: Environment / exposure /
// render settings - use ActiveShade's render button after changing those.
//---------------------------------------------------------------------
// ActiveShade activity log: %TEMP%\gpurender_activeshade.txt, one line per
// event (what asked for an update, each pass and how long it took).
static void GrIrNote(const TCHAR* fmt, ...)
{
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 40) return;
    _tcscat(path, _T("gpurender_activeshade.txt"));
    FILE* f = _tfopen(path, _T("a"));
    if (!f) return;
    _ftprintf(f, _T("%10u "), GetTickCount());
    va_list a;
    va_start(a, fmt);
    _vftprintf(f, fmt, a);
    va_end(a);
    _ftprintf(f, _T("\n"));
    fclose(f);
}

class GrSceneWatch : public ReferenceMaker
{
public:
    // Every node, then every material on them (a material edit does not
    // reach the node's dependents).
    std::vector<RefTargetHandle> nodes;
    bool* dirty;
    bool* restale;
    const bool* busy;
    GrSceneWatch(bool* d, bool* r, const bool* b) : dirty(d), restale(r), busy(b) {}
    ~GrSceneWatch() { DeleteAllRefs(); }
    int NumRefs() { return (int)nodes.size(); }
    RefTargetHandle GetReference(int i) { return i >= 0 && i < (int)nodes.size() ? nodes[i] : NULL; }
    void SetReference(int i, RefTargetHandle r) { if (i >= 0 && i < (int)nodes.size()) nodes[i] = r; }
    RefResult NotifyRefChanged(Interval, RefTargetHandle target, PartID& part, RefMessage msg)
    {
        if (*busy) return REF_SUCCEED;           // our own export touching the scene
        // Object cache: a node whose shape (or mapping) changed is exported again.
        if (msg == REFMSG_CHANGE && target && target->SuperClassID() == BASENODE_CLASS_ID
            && (part & (PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR | PART_DISP_APPROX)))
            gGeomDirty.insert(static_cast<INode*>(target));
        if (msg == REFMSG_TARGET_DELETED || msg == REFMSG_SUBANIM_STRUCTURE_CHANGED) gGeomDirtyAll = true;
        if (msg == REFMSG_CHANGE && (part & ~(PART_DISPLAY | PART_SELECT)) == 0) return REF_SUCCEED;
        if (msg == REFMSG_CHANGE || msg == REFMSG_TARGET_DELETED || msg == REFMSG_NODE_MATERIAL_CHANGED
            || msg == REFMSG_SUBANIM_STRUCTURE_CHANGED || msg == REFMSG_NODE_RENDERING_PROP_CHANGED)
        {
            if (!*dirty) GrIrNote(_T("change: message 0x%x, part 0x%x"), (unsigned)msg, (unsigned)part);
            *dirty = true;
        }
        if (msg == REFMSG_NODE_MATERIAL_CHANGED) *restale = true;   // watch the new material
        return REF_SUCCEED;
    }
    static void Collect(INode* n, std::vector<INode*>& all)
    {
        for (int i = 0; n && i < n->NumberOfChildren(); i++)
        {
            all.push_back(n->GetChildNode(i));
            Collect(n->GetChildNode(i), all);
        }
    }
    void Watch(INode* root)
    {
        DeleteAllRefs();
        std::vector<INode*> all;
        Collect(root, all);
        std::vector<RefTargetHandle> refs(all.begin(), all.end());
        for (size_t i = 0; i < all.size(); i++)
        {
            Mtl* m = all[i]->GetMtl();
            if (m && std::find(refs.begin() + all.size(), refs.end(), (RefTargetHandle)m) == refs.end()) refs.push_back(m);
        }
        nodes.assign(refs.size(), (RefTargetHandle)NULL);
        for (size_t i = 0; i < refs.size(); i++) ReplaceReference((int)i, refs[i]);
    }
};

class GrIRender : public IInteractiveRender, public RedrawViewsCallback
{
public:
    GPURenderer* rend;
    HWND owner;
    IIRenderMgr* mgr;
    Bitmap* bmp;
    INode* scene;
    bool useViewNode;
    INode* viewNode;
    ViewExp* vpt;
    Box2 region;
    std::vector<DefaultLight> defl;
    IRenderProgressCallback* prog;
    GrSceneWatch* watch;
    bool dirty, refine, busy, restale, session;
    UINT_PTR timer;
    DWORD doneAt;                 // when the last pass finished
    Matrix3 lastTM; float lastFov; BOOL lastPersp; TimeValue lastT;
    static GrIRender* sActive;    // the open session (the timer finds it)

    GrIRender(GPURenderer* r) : rend(r), owner(NULL), mgr(NULL), bmp(NULL), scene(NULL), useViewNode(false),
        viewNode(NULL), vpt(NULL), prog(NULL), watch(NULL), dirty(false), refine(false), busy(false),
        restale(false), session(false), timer(0), doneAt(0), lastTM(1), lastFov(0.0f), lastPersp(TRUE), lastT(0) {}
    ~GrIRender() { EndSession(); }

    void BeginSession()
    {
        if (session) return;
        session = true;
        sActive = this;
        watch = new GrSceneWatch(&dirty, &restale, &busy);
        GeomCacheClear();
        restale = true; dirty = true;
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_ADDED_NODE);
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_POST_DELETED_NODE);
        RegisterNotification(NodesChanged, this, NOTIFY_FILE_POST_OPEN);
        RegisterNotification(NodesChanged, this, NOTIFY_SYSTEM_POST_RESET);
        GetCOREInterface()->RegisterRedrawViewsCallback(this);
        timer = SetTimer(NULL, 0, 100, TimerProc);
    }
    void EndSession()
    {
        if (!session) return;
        session = false;
        if (timer) KillTimer(NULL, timer);
        timer = 0;
        GetCOREInterface()->UnRegisterRedrawViewsCallback(this);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_ADDED_NODE);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_POST_DELETED_NODE);
        UnRegisterNotification(NodesChanged, this, NOTIFY_FILE_POST_OPEN);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SYSTEM_POST_RESET);
        delete watch;
        watch = NULL;
        RtBvhCacheClear();
        GeomCacheClear();
        rend->kept = RtSceneData(); rend->keptValid = false;
        if (sActive == this) sActive = NULL;
    }
    static void NodesChanged(void* param, NotifyInfo*)
    {
        GrIRender* ir = static_cast<GrIRender*>(param);
        if (!ir->dirty) GrIrNote(_T("change: objects added or deleted"));
        ir->restale = true; ir->dirty = true;
        gGeomDirtyAll = true;
    }
    static void CALLBACK TimerProc(HWND, UINT, UINT_PTR, DWORD)
    {
        if (sActive) sActive->Tick();
    }
    // Viewport redraws: the view or the time may have changed.
    void proc(Interface* ip)
    {
        if (busy || !session) return;
        TimeValue t = ip->GetTime();
        // Time: objects whose shape is animated are read again (the cache
        // checks each object's validity); transforms are always read.
        if (t != lastT) { lastT = t; dirty = true; GrIrNote(_T("change: time")); }
        if (useViewNode || !vpt) return;
        Matrix3 tm; vpt->GetAffineTM(tm);
        BOOL persp = vpt->IsPerspView();
        float fov = vpt->GetFOV();
        if (!(tm == lastTM) || persp != lastPersp || fov != lastFov) { lastTM = tm; lastPersp = persp; lastFov = fov; dirty = true; GrIrNote(_T("change: view")); }
    }
    void Tick()
    {
        if (busy || !session || !bmp || !scene) return;
        if (restale && watch) { busy = true; watch->Watch(scene); busy = false; restale = false; }
        if (dirty) { dirty = false; DoRender(true); refine = true; }
        // The full pass waits half a second, so the quick pass is shown and
        // Max takes input first (another change means another quick pass).
        else if (refine && GetTickCount() - doneAt > 500) { refine = false; DoRender(false); }
    }
    void DoRender(bool quick)
    {
        busy = true;
        Interface* ip = GetCOREInterface();
        TimeValue t = ip->GetTime();
        lastT = t;
        RendParams rp;
        rp.rendType = RENDTYPE_NORMAL;
        rp.width = bmp->Width(); rp.height = bmp->Height();
        rp.frameDur = GetTicksPerFrame();
        rp.envMap = ip->GetUseEnvironmentMap() ? ip->GetEnvironmentMap() : NULL;
        ToneOperatorInterface* toi = static_cast<ToneOperatorInterface*>(GetCOREInterface(TONE_OPERATOR_INTERFACE));
        rp.pToneOp = toi ? toi->GetToneOperator() : NULL;
        FrameRendParams frp;
        Interval iv = FOREVER;
        Point3 amb = ip->GetAmbient(t, iv), bg = ip->GetBackGround(t, iv);
        frp.ambient = Color(amb.x, amb.y, amb.z);
        frp.background = Color(bg.x, bg.y, bg.z);
        frp.regxmin = 0; frp.regymin = 0; frp.regxmax = rp.width - 1; frp.regymax = rp.height - 1;
        frp.blowupCenter = Point2(0.5f, 0.5f); frp.blowupFactor = Point2(1.0f, 1.0f);
        INode* vnode = useViewNode ? viewNode : NULL;
        ViewParams vp;
        bool haveVp = false;
        if (!vnode && vpt)
        {
            vpt->GetAffineTM(vp.affineTM);
            vp.prevAffineTM = vp.affineTM;
            vp.hither = 0.0f; vp.yon = 1e30f; vp.distance = 1.0f;
            vp.nearRange = 0.0f; vp.farRange = 1e30f;
            vp.fov = vpt->GetFOV();
            if (vpt->IsPerspView()) { vp.projType = PROJ_PERSPECTIVE; vp.zoom = 1.0f; }
            else
            {
                // Parallel: the viewport's width in world units, from its
                // left and right edges (GetVPWorldWidth isn't that).
                GraphicsWindow* gw = vpt->getGW();
                int w = gw ? gw->getWinSizeX() : 400, h = gw ? gw->getWinSizeY() : 300;
                IPoint2 a(0, h / 2), b(w, h / 2);
                float ww = Length(vpt->MapScreenToView(b, -1.0f) - vpt->MapScreenToView(a, -1.0f));
                vp.projType = PROJ_PARALLEL;
                vp.zoom = (ww > 0.0f ? ww : 400.0f) / 400.0f;    // Max's VIEW_DEFAULT_WIDTH
            }
            lastTM = vp.affineTM; lastPersp = vpt->IsPerspView(); lastFov = vp.fov;
            haveVp = true;
        }
        // Quick pass: the panel's settings, cut down.
        int aa = rend->aaGrid, paths = rend->giPaths, ls = rend->lightSamples;
        float noise = rend->noiseThresh; BOOL dn = rend->denoise;
        if (quick) { rend->aaGrid = 1; rend->giPaths = 1; rend->lightSamples = 1; rend->noiseThresh = 0.0f; rend->denoise = TRUE; }
        rend->sceneNode = scene;
        rend->viewNode = vnode;
        rend->RP = rp;
        rend->defLights = defl;
        rend->history = TemporalHistory();
        if (haveVp) rend->viewParams = vp;
        rend->keepExport = true;
        rend->reuseExport = !quick;      // the full pass follows a quick pass of the same scene
        if (prog) prog->SetIRenderTitle(quick ? _T("GPU Render ActiveShade (quick)") : _T("GPU Render ActiveShade"));
        // No progress callback: ActiveShade's own one swallows the keys and
        // clicks made while rendering (they reach Max afterwards instead).
        DWORD t0 = GetTickCount();
        GrIrNote(_T("%s pass: start (%d x %d)"), quick ? _T("quick") : _T("full"), rp.width, rp.height);
        // Max's notifications around the pass, as Scanline's ActiveShade sends them
        // (Hair and Fur builds its hairs then); changes they cause are ignored (busy).
        BroadcastNotification(NOTIFY_PRE_RENDER, (void*)&rp);
        rend->Render(t, bmp, frp, owner, NULL, haveVp ? &vp : NULL);
        BroadcastNotification(NOTIFY_POST_RENDER);
        GrIrNote(_T("%s pass: rendered in %u ms (export %u, trace %u)"), quick ? _T("quick") : _T("full"),
                 GetTickCount() - t0, rend->lastExportMs, rend->lastTraceMs);
        if (quick)
        {
            // Keep the quick pass's log (the full pass overwrites gpurender_log.txt).
            TCHAR a[MAX_PATH], b[MAX_PATH];
            DWORD n = GetTempPath(MAX_PATH, a);
            if (n > 0 && n < MAX_PATH - 40)
            {
                _tcscpy(b, a);
                _tcscat(a, _T("gpurender_log.txt"));
                _tcscat(b, _T("gpurender_log_activeshade_quick.txt"));
                CopyFile(a, b, FALSE);
            }
        }
        rend->aaGrid = aa; rend->giPaths = paths; rend->lightSamples = ls; rend->noiseThresh = noise; rend->denoise = dn;
        rend->history = TemporalHistory();
        rend->keepExport = rend->reuseExport = false;
        if (!quick) { rend->kept = RtSceneData(); rend->keptValid = false; }   // free it
        if (mgr)
        {
            mgr->UpdateDisplay();
            if (mgr->GetHWnd()) UpdateWindow(mgr->GetHWnd());
        }
        doneAt = GetTickCount();
        GrIrNote(_T("  shown (%u ms after the start)"), doneAt - t0);
        busy = false;
    }

    void SetOwnerWnd(HWND h) { owner = h; }
    HWND GetOwnerWnd() const { return owner; }
    void SetIIRenderMgr(IIRenderMgr* m) { mgr = m; }
    IIRenderMgr* GetIIRenderMgr(IIRenderMgr*) const { return mgr; }
    void SetBitmap(Bitmap* b) { bmp = b; dirty = true; }
    Bitmap* GetBitmap(Bitmap*) const { return bmp; }
    void SetSceneINode(INode* n) { scene = n; restale = true; dirty = true; }
    INode* GetSceneINode() const { return scene; }
    void SetUseViewINode(bool b) { useViewNode = b; dirty = true; }
    bool GetUseViewINode() const { return useViewNode; }
    void SetViewINode(INode* n) { viewNode = n; dirty = true; }
    INode* GetViewINode() const { return viewNode; }
    void SetViewExp(ViewExp* v) { vpt = v; dirty = true; }
    ViewExp* GetViewExp() const { return vpt; }
    void SetRegion(const Box2& r) { region = r; }
    const Box2& GetRegion() const { return region; }
    void SetDefaultLights(DefaultLight* l, int n) { defl.assign(l, l + (l ? n : 0)); }
    const DefaultLight* GetDefaultLights(int& n) const { n = (int)defl.size(); return defl.empty() ? NULL : &defl[0]; }
    void SetProgressCallback(IRenderProgressCallback* p) { prog = p; }
    const IRenderProgressCallback* GetProgressCallback() const { return prog; }
    // Max's render button: render now (quick, then the full pass).
    void Render(Bitmap* b)
    {
        if (b) bmp = b;
        if (busy || !bmp || !scene) { dirty = true; return; }
        if (restale && watch) { busy = true; watch->Watch(scene); busy = false; restale = false; }
        dirty = false;
        DoRender(true);
        refine = true;
    }
    ULONG GetNodeHandle(int, int) { return 0; }
    bool GetScreenBBox(Box2&, INode*) { return false; }
    ActionTableId GetActionTableId() { return 0; }
    ActionCallback* GetActionCallback() { return NULL; }
    // Only while a pass runs: a pending update must not block a normal
    // render (Max refuses it as "possible recursion").
    BOOL IsRendering() { return busy; }
};
GrIRender* GrIRender::sActive = NULL;

void* GrIRenderInterface(GPURenderer* r, GrIRender*& ir)
{
    if (!ir) ir = new GrIRender(r);
    return static_cast<IInteractiveRender*>(ir);
}
void GrIRenderDelete(GrIRender* ir) { delete ir; }

//---------------------------------------------------------------------
// MAXScript access to the panel settings: a core interface "GPURender".
//   GPURender.setOption "gi" true      -- sets the current renderer's option
//   GPURender.getOption "gi"           -- its value (on/off as 1/0)
//   GPURender.optionNames()            -- all names
//   GPURender.setFogMap 1 1 someMap    -- Fog #1's colour (1) or opacity (2)
//                                         map, which MAXScript cannot set
// Works on the current production renderer when it is GPU Render.
//---------------------------------------------------------------------
struct GrOption
{
    const TCHAR* name;
    int   GPURenderer::* i;     // int / BOOL setting, or NULL
    float GPURenderer::* f;     // float setting, or NULL
    float lo, hi;               // the panel's limits
};

static const GrOption kGrOptions[] =
{
    { _T("renderOnCPU"),      &GPURenderer::forceCPU,      NULL, 0, 1 },
    { _T("antialiasing"),     &GPURenderer::aaGrid,        NULL, 1, 8 },
    { _T("maxDepth"),         &GPURenderer::maxDepth,      NULL, 0, 16 },
    { _T("areaLightSamples"), &GPURenderer::lightSamples,  NULL, 1, 64 },
    { _T("manyLightPicks"),   &GPURenderer::lightPicks,    NULL, 0, 64 },
    { _T("wavefront"),        &GPURenderer::wavefront,     NULL, 0, 1 },
    { _T("caustics"),         &GPURenderer::caustics,      NULL, 0, 1 },
    { _T("causticPhotons"),   &GPURenderer::causticPhotons, NULL, 10000, 50000000 },
    { _T("causticRadius"),    NULL, &GPURenderer::causticRadius, 0, 1000000 },
    { _T("gi"),               &GPURenderer::giEnabled,     NULL, 0, 1 },
    { _T("giBounces"),        &GPURenderer::giBounces,     NULL, 1, 8 },
    { _T("giPaths"),          &GPURenderer::giPaths,       NULL, 1, 256 },
    { _T("skyMultiplier"),    NULL, &GPURenderer::skyMult,       0, 100 },
    { _T("noiseThreshold"),   NULL, &GPURenderer::noiseThresh,   0, 1 },
    { _T("timeLimit"),        NULL, &GPURenderer::timeLimit,     0, 100000 },
    { _T("maxTextureSize"),   &GPURenderer::texLimit,      NULL, 0, 16384 },
    { _T("compressTextures"), &GPURenderer::texCompress,   NULL, 0, 1 },
    { _T("bucketsAlways"),    &GPURenderer::bucketsAlways, NULL, 0, 1 },
    { _T("exposure"),         NULL, &GPURenderer::exposureEV,    -20, 20 },
    { _T("denoise"),          &GPURenderer::denoise,       NULL, 0, 1 },
    { _T("denoiseStrength"),  NULL, &GPURenderer::denoiseAmt,    0, 1 },
    { _T("dof"),              &GPURenderer::dofEnabled,    NULL, 0, 1 },
    { _T("fStop"),            NULL, &GPURenderer::fStop,         0.5f, 64 },
    { _T("apertureBlades"),   &GPURenderer::bladeCount,    NULL, 0, 16 },
    { _T("motionBlur"),       &GPURenderer::motionBlur,    NULL, 0, 1 },
    { _T("shutter"),          NULL, &GPURenderer::shutter,       0.01f, 2 },
    { _T("clay"),             &GPURenderer::clayRender,    NULL, 0, 1 },
    { _T("aoDistance"),       NULL, &GPURenderer::aoDistance,    0, 1000000 },
};

static GPURenderer* CurrentGpuRenderer()
{
    Renderer* r = GetCOREInterface()->GetCurrentRenderer();
    return (r && r->ClassID() == GPURENDER_CLASS_ID) ? static_cast<GPURenderer*>(r) : NULL;
}

static const GrOption* FindOption(const TCHAR* name)
{
    for (int k = 0; k < sizeof(kGrOptions) / sizeof(kGrOptions[0]); k++)
        if (name && _tcsicmp(name, kGrOptions[k].name) == 0) return &kGrOptions[k];
    return NULL;
}

#define GPURENDER_FP_ID Interface_ID(0x6b2e41d7, 0x19a35c08)

class GPURenderFP : public FPStaticInterface
{
public:
    DECLARE_DESCRIPTOR(GPURenderFP)
    enum { fn_set, fn_get, fn_names, fn_fogmap };
    BEGIN_FUNCTION_MAP
        FN_2(fn_set, TYPE_BOOL, SetOption, TYPE_STRING, TYPE_FLOAT)
        FN_1(fn_get, TYPE_FLOAT, GetOption, TYPE_STRING)
        FN_0(fn_names, TYPE_TSTR_BV, OptionNames)
        FN_3(fn_fogmap, TYPE_BOOL, SetFogMap, TYPE_INT, TYPE_INT, TYPE_TEXMAP)
    END_FUNCTION_MAP

    // Fog (Environment > Atmosphere, 1-based index): which 1 = colour map,
    // 2 = opacity map; undefined clears it. Turns the map's Use option on/off.
    BOOL SetFogMap(int index, int which, Texmap* map)
    {
        Interface* ip = GetCOREInterface();
        if (index < 1 || index > ip->NumAtmospheric()) return FALSE;
        Atmospheric* a = ip->GetAtmospheric(index - 1);
        if (!a || a->ClassID() != Class_ID(FOG_CLASS_ID, 0)) return FALSE;
        StdFog* f = static_cast<StdFog*>(a);
        if (which == 1) { f->SetColorMap(map); f->SetUseMap(map != NULL); }
        else if (which == 2) { f->SetOpacMap(map); f->SetUseOpac(map != NULL); }
        else return FALSE;
        return TRUE;
    }

    // False if GPU Render isn't the current renderer or the name is unknown.
    BOOL SetOption(TCHAR* name, float value)
    {
        GPURenderer* r = CurrentGpuRenderer();
        const GrOption* o = FindOption(name);
        if (!r || !o) return FALSE;
        value = value < o->lo ? o->lo : (value > o->hi ? o->hi : value);
        if (o->i) r->*(o->i) = (int)floorf(value + 0.5f);
        else      r->*(o->f) = value;
        if (r->activeDlg) r->activeDlg->LoadControls(FALSE);
        return TRUE;
    }
    float GetOption(TCHAR* name)
    {
        GPURenderer* r = CurrentGpuRenderer();
        const GrOption* o = FindOption(name);
        if (!r || !o) return 0.0f;
        return o->i ? (float)(r->*(o->i)) : r->*(o->f);
    }
    TSTR OptionNames()
    {
        TSTR s;
        for (int k = 0; k < sizeof(kGrOptions) / sizeof(kGrOptions[0]); k++)
        {
            if (k) s += _T(" ");
            s += kGrOptions[k].name;
        }
        return s;
    }
};

static GPURenderFP gGPURenderFP(
    GPURENDER_FP_ID, _T("GPURender"), 0, NULL, FP_CORE,
    GPURenderFP::fn_set, _T("setOption"), 0, TYPE_BOOL, 0, 2,
        _T("name"), 0, TYPE_STRING,
        _T("value"), 0, TYPE_FLOAT,
    GPURenderFP::fn_get, _T("getOption"), 0, TYPE_FLOAT, 0, 1,
        _T("name"), 0, TYPE_STRING,
    GPURenderFP::fn_names, _T("optionNames"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_fogmap, _T("setFogMap"), 0, TYPE_BOOL, 0, 3,
        _T("index"), 0, TYPE_INT,
        _T("which"), 0, TYPE_INT,
        _T("map"), 0, TYPE_TEXMAP,
    end);

//---------------------------------------------------------------------
// Class descriptor and DLL entry points
//---------------------------------------------------------------------
class GPURenderClassDesc : public ClassDesc
{
public:
    int           IsPublic()                 { return 1; }
    void*         Create(BOOL loading)       { return new GPURenderer; }
    const TCHAR*  ClassName()                { return GetString(IDS_CLASS_NAME); }
    SClass_ID     SuperClassID()             { return RENDERER_CLASS_ID; }
    Class_ID      ClassID()                  { return GPURENDER_CLASS_ID; }
    const TCHAR*  Category()                 { return _T(""); }
    void          ResetClassParams(BOOL)     {}
};

static GPURenderClassDesc gpuRenderDesc;

BOOL WINAPI DllMain(HINSTANCE hinstDLL, ULONG fdwReason, LPVOID)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        hInstance = hinstDLL;
        DisableThreadLibraryCalls(hInstance);
    }
    return TRUE;
}

__declspec(dllexport) const TCHAR* LibDescription() { return GetString(IDS_LIBDESCRIPTION); }
__declspec(dllexport) int          LibNumberClasses() { return 2; }
__declspec(dllexport) ClassDesc*   LibClassDesc(int i)
{
    switch (i)
    {
    case 0:  return &gpuRenderDesc;
    case 1:  return GetPbrMtlDesc();
    default: return NULL;
    }
}
__declspec(dllexport) ULONG        LibVersion() { return VERSION_3DSMAX; }
