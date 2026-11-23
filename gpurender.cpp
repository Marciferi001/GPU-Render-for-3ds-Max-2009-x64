/**********************************************************************
    gpurender.cpp - GPU Render for 3ds Max 2009 x64

    The renderer plugin: the Render Setup rollup and its saved settings,
    loading the CUDA back end (gpurender_cuda.dll), and the render flow:
      export the scene (export.cpp) -> region / exposure / texture memory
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

class GPURenderer : public Renderer
{
public:
    INode*      sceneNode;
    INode*      viewNode;
    ViewParams  viewParams;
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
    float       skyMult;      // sky / environment light multiplier
    float       noiseThresh;  // adaptive sampling: stop when this clean (0 = off)
    int         texLimit;     // largest texture side in pixels (0 = no limit)
    float       exposureEV;   // extra exposure in stops (on top of a physical camera)
    BOOL        denoise;      // filter the finished image
    float       denoiseAmt;   // 0..1
    BOOL        bucketsAlways;// render in row bands even when the frame fits
    TSTR        lastMemInfo;  // memory / bucket summary of the last render

    GPURenderParamDlg* activeDlg;

    GPURenderer() : sceneNode(NULL), viewNode(NULL), lastExportMs(0), lastTraceMs(0),
                    lastThreads(0), activeDlg(NULL) { ResetParams(); }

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
        giEnabled = FALSE; giBounces = 2; giPaths = 4; lightSamples = 4; skyMult = 1.0f;
        noiseThresh = 0.02f;
        texLimit = 0; bucketsAlways = FALSE; exposureEV = 0.0f;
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
        r->skyMult = skyMult;
        r->noiseThresh = noiseThresh;
        r->texLimit = texLimit;
        r->bucketsAlways = bucketsAlways;
        r->exposureEV = exposureEV;
        r->denoise = denoise;
        r->denoiseAmt = denoiseAmt;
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
            case IDC_TEX_SPIN:   dlg->rend->texLimit = spin->GetIVal(); break;
            case IDC_EXPO_SPIN:  dlg->rend->exposureEV = spin->GetFVal(); break;
            case IDC_DN_SPIN:    dlg->rend->denoiseAmt = spin->GetFVal(); break;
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
        SetupSpinner(IDC_TEX_SPIN, IDC_TEX_EDIT, 0, 16384, rend->texLimit, prog);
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
    }
    UpdateInfo();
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
int GPURenderer::Open(INode* scene, INode* vnode, ViewParams* viewPar, RendParams& rp,
                      HWND hwnd, DefaultLight* defaultLights, int numDefLights,
                      RendProgressCallback* prog)
{
    sceneNode = scene;
    viewNode  = vnode;
    if (viewPar)
        viewParams = *viewPar;
    RP = rp;
    defLights.clear();
    for (int i = 0; defaultLights && i < numDefLights; i++)
        defLights.push_back(defaultLights[i]);
    return 1;
}

// Copies finished rows from the CPU renderer into the Max frame buffer.
class BitmapMonitor : public CpuRenderMonitor
{
public:
    Bitmap* bm;
    RendProgressCallback* prog;
    int width, height;     // rendered image
    int ox, oy;            // where it goes in the bitmap (render region)
    std::vector<unsigned char> pushed;
    std::vector<BMM_Color_fl> row;

    BitmapMonitor(Bitmap* b, RendProgressCallback* p, int w, int h, int x0 = 0, int y0 = 0)
        : bm(b), prog(p), width(w), height(h), ox(x0), oy(y0), pushed(h, 0), row(w) {}

    void Reset() { std::fill(pushed.begin(), pushed.end(), 0); }

    // rowDone[y] is a version number: push the row whenever it changed.
    bool Update(const float* rgba, const unsigned char* rowDone, int rowsDone)
    {
        bool any = false;
        for (int y = 0; y < height; y++)
        {
            if (!rowDone[y] || pushed[y] == rowDone[y]) continue;
            const float* src = rgba + (size_t)y * width * 4;
            for (int x = 0; x < width; x++)
                row[x] = BMM_Color_fl(src[x * 4], src[x * 4 + 1], src[x * 4 + 2], src[x * 4 + 3]);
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

// True if any material has blurry reflection or refraction (PBR or V-Ray).
static bool SceneHasGlossy(const RtSceneData& d)
{
    for (size_t i = 0; i < d.materials.size(); i++)
    {
        const RtMaterial& m = d.materials[i];
        if (m.model == RT_MODEL_PBR)
        {
            if (m.roughness > 0.05f || rtSlotOn(m.roughMap)) return true;
        }
        else if (m.model == RT_MODEL_VRAY)
        {
            float refl = rtMax3(m.reflColor), refr = rtMax3(m.refrColor);
            if ((refl > 0.0f || rtSlotOn(m.reflMap)) && (m.reflGloss < 0.99f || rtSlotOn(m.roughMap))) return true;
            if ((refr > 0.0f || rtSlotOn(m.refrMap)) && (m.refrGloss < 0.99f || rtSlotOn(m.refrGlossMap))) return true;
        }
    }
    return false;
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

    // --- Export (main thread: the Max SDK is not thread-safe) ---
    if (prog)
        prog->SetTitle(_T("GPU Render: exporting scene"));
    DWORD t0 = GetTickCount();

    RtSceneData data;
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
    ExportScene(in, data, lastStats);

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

    // Exposure: a V-Ray Physical Camera's settings (if it is the render
    // camera and its exposure is on), times the manual stops.
    {
        RtVec3 expo = rtV(1.0f, 1.0f, 1.0f);
        float vig = 0.0f;
        INode* camNode = viewNode;
        Object* camObj = camNode ? camNode->EvalWorldState(t).obj : NULL;
        if (camObj && camObj->ClassID() == Class_ID(1079918574, 1332024254))
        {
            if (PbInt(camObj, _T("exposure"), t, 1))
            {
                // Photographic exposure: k = K t (ISO / 100) / N^2, with K
                // calibrated so the V-Ray sun and sky look right at V-Ray's
                // defaults (f/8, 1/200 s, ISO 100), as they do in V-Ray.
                float N = PbFloat(camObj, _T("f_number"), t, 8.0f);
                float shutter = PbFloat(camObj, _T("shutter_speed"), t, 200.0f);   // 1/s
                float iso = PbFloat(camObj, _T("ISO"), t, 100.0f);
                if (N < 0.5f) N = 0.5f;
                if (shutter < 1e-4f) shutter = 1e-4f;
                float k = 200.0f * (1.0f / shutter) * (iso / 100.0f) / (N * N);
                expo = rtV(k, k, k);
                GrLog(_T("V-Ray Physical Camera: f/%.1f, 1/%.0f s, ISO %.0f -> exposure x%.4f"), N, shutter, iso, k);
            }
            Color wb = PbColor(camObj, _T("whiteBalance"), t, Color(1, 1, 1));
            float lum = 0.3f * wb.r + 0.59f * wb.g + 0.11f * wb.b;
            if (wb.r > 0.01f && wb.g > 0.01f && wb.b > 0.01f && lum > 0.01f)
                expo = rtV(expo.x * lum / wb.r, expo.y * lum / wb.g, expo.z * lum / wb.b);
            if (PbInt(camObj, _T("vignetting"), t, 0))
                vig = PbFloat(camObj, _T("vignetting_amount"), t, 1.0f);
        }
        float stops = powf(2.0f, exposureEV);
        data.exposure = expo * stops;
        data.vignette = vig;
        if (exposureEV != 0.0f)
            GrLog(_T("Exposure: %+.1f stops"), exposureEV);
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

    DWORD t1 = GetTickCount();
    lastExportMs = t1 - t0;

    // --- Trace ---
    const int aa = aaGrid < 1 ? 1 : (aaGrid > 8 ? 8 : aaGrid);
    data.maxDepth = maxDepth < 0 ? 0 : (maxDepth > 16 ? 16 : maxDepth);
    data.giEnabled = giEnabled ? 1 : 0;
    data.giBounces = giBounces < 1 ? 1 : (giBounces > 8 ? 8 : giBounces);
    // Glossy (blurry) reflections and refractions are sampled one ray at
    // a time, so they need the extra paths even with GI off.
    bool glossy = SceneHasGlossy(data);
    bool multiPath = giEnabled || glossy;
    data.pathsPerSample = multiPath ? (giPaths < 1 ? 1 : giPaths) : 1;
    data.lightSamples = lightSamples < 1 ? 1 : lightSamples;
    data.skyMult = skyMult;
    // Clamp rare very bright samples (fireflies).
    data.sampleClamp = multiPath ? 10.0f : 0.0f;
    if (glossy && !giEnabled)
        GrLog(_T("Glossy materials: %d paths per sample with GI off"), data.pathsPerSample);
    std::vector<float> rgba((size_t)width * height * 4, 0.0f);
    data.aaScale = 1.0f / aa;
    RtScene scene = data.View();
    BitmapMonitor mon(tobm, prog, width, height, outX, outY);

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
            GrLog(_T("Adaptive sampling: %.0f%% of the maximum samples taken (noise threshold %.3f)"),
                  100.0 * gs.samplesTaken / gs.totalSamples, noiseThresh);
        if (r == GRC_ERROR)
        {
            // Fall back to the CPU so the user still gets an image.
            lastError = _T("GPU failed, used CPU: ");
            lastError += err;
            std::fill(rgba.begin(), rgba.end(), 0.0f);
            mon.Reset();
        }
        else
        {
            aborted = (r == GRC_ABORTED);
            lastDevice = gGpu.Status();
            done = true;
        }
    }
    if (!done)
    {
        if (prog)
            prog->SetTitle(_T("GPU Render: tracing on CPU"));
        CpuRenderResult res = CpuRender(scene, width, height, aa, &rgba[0], &mon);
        aborted = res.aborted;
        lastDevice.printf(_T("CPU, %d threads"), res.threads);
        if (res.crashed)
            lastError = _T("Render stopped: internal error in the tracer.");
    }

    // Denoise the finished image (not after an abort: it would smear the
    // unfinished parts).
    if (denoise && denoiseAmt > 0.0f && !aborted)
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

    lastTraceMs = GetTickCount() - t1;
    if (pathsTaken > 0.0 && lastTraceMs > 0)
        GrLog(_T("Speed: %.0f million paths in %.1fs = %.2f million paths/s"),
              pathsTaken / 1e6, lastTraceMs / 1000.0, pathsTaken / 1e6 / (lastTraceMs / 1000.0));
    GrLog(_T("Trace: %s, AA %d, depth %d, GI %s (bounces %d, paths %d), light samples %d, sky x%.2f, export %.2fs, trace %.2fs%s%s%s"),
          lastDevice.data(), aa, data.maxDepth, data.giEnabled ? _T("on") : _T("off"), data.giBounces,
          data.pathsPerSample, data.lightSamples, data.skyMult, lastExportMs / 1000.0f, lastTraceMs / 1000.0f, aborted ? _T(", aborted") : _T(""),
          lastError.Length() ? _T(", ") : _T(""), lastError.data());
    GrLogClose();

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
    SaveInt(isave, CHUNK_TEX_LIMIT, texLimit);
    SaveInt(isave, CHUNK_BUCKETS, bucketsAlways);
    SaveInt(isave, CHUNK_DENOISE, denoise);
    {
        ULONG nb;
        isave->BeginChunk(CHUNK_SKY_MULT);
        isave->Write(&skyMult, sizeof(skyMult), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_NOISE);
        isave->Write(&noiseThresh, sizeof(noiseThresh), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_EXPOSURE);
        isave->Write(&exposureEV, sizeof(exposureEV), &nb);
        isave->EndChunk();
        isave->BeginChunk(CHUNK_DN_AMT);
        isave->Write(&denoiseAmt, sizeof(denoiseAmt), &nb);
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
        case CHUNK_SKY_MULT:  iload->Read(&skyMult, sizeof(skyMult), &nb); break;
        case CHUNK_NOISE:     iload->Read(&noiseThresh, sizeof(noiseThresh), &nb); break;
        case CHUNK_TEX_LIMIT: if (iload->Read(&v, sizeof(v), &nb) == IO_OK) texLimit = v; break;
        case CHUNK_BUCKETS:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) bucketsAlways = v; break;
        case CHUNK_EXPOSURE:  iload->Read(&exposureEV, sizeof(exposureEV), &nb); break;
        case CHUNK_DENOISE:   if (iload->Read(&v, sizeof(v), &nb) == IO_OK) denoise = v; break;
        case CHUNK_DN_AMT:    iload->Read(&denoiseAmt, sizeof(denoiseAmt), &nb); break;
        }
        iload->CloseChunk();
    }
    return IO_OK;
}

void GPURenderer::Close(HWND hwnd, RendProgressCallback* prog)
{
    sceneNode = NULL;
    viewNode  = NULL;
}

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
