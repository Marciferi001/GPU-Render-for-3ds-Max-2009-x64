/**********************************************************************
    panel.cpp - the two rollups in Render Setup
 **********************************************************************/
#include "gpurender.h"

static INT_PTR CALLBACK PanelDlgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GPURenderParamDlg* dlg = reinterpret_cast<GPURenderParamDlg*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtr(hWnd, GWLP_USERDATA, lParam);
        return TRUE;
    case WM_COMMAND:
        if (dlg && LOWORD(wParam) == IDC_GPUS && HIWORD(wParam) == BN_CLICKED)
        {
            // Which GPUs render (per machine, as GPURender.setDevices): a
            // menu with a tick per GPU, and the CPU joining them.
            int n = gGpu.DeviceCount();
            if (n > 31) n = 31;
            unsigned full = n > 0 ? ((1u << n) - 1u) : 0u;
            unsigned m = GrDevMask();
            if (m == 0u) m = full;
            HMENU menu = CreatePopupMenu();
            for (int d = 0; d < n; d++)
                AppendMenu(menu, MF_STRING | (((m >> d) & 1u) ? MF_CHECKED : 0), 1 + d, gGpu.MenuName(d).data());
            if (n == 0) AppendMenu(menu, MF_STRING | MF_GRAYED, 100, _T("No GPU found - rendering on the CPU"));
            AppendMenu(menu, MF_SEPARATOR, 0, NULL);
            AppendMenu(menu, MF_STRING | (gDevCpu ? MF_CHECKED : 0) | (n == 0 ? MF_GRAYED : 0), 50,
                       _T("CPU joins the GPUs (work queue)"));
            AppendMenu(menu, MF_STRING | (n == 0 ? MF_GRAYED : 0), 51, _T("All GPUs"));
            RECT rc;
            GetWindowRect(GetDlgItem(hWnd, IDC_GPUS), &rc);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, rc.right, rc.bottom, 0, hWnd, NULL);
            DestroyMenu(menu);
            bool cpu = gDevCpu;
            if (cmd >= 1 && cmd <= n)
            {
                unsigned nm = m ^ (1u << (cmd - 1));
                if (nm != 0u) m = nm;              // keep at least one GPU
            }
            else if (cmd == 50) cpu = !cpu;
            else if (cmd == 51) m = full;
            if (cmd > 0 && n > 0)
            {
                GrSetDevMask(m == full ? 0u : m, cpu);
                dlg->UpdateInfo();
            }
        }
        if (dlg && LOWORD(wParam) == IDC_FORCE_CPU && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->forceCPU = IsDlgButtonChecked(hWnd, IDC_FORCE_CPU) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_GI && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->giEnabled = IsDlgButtonChecked(hWnd, IDC_GI) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_DENOISE && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->denoise = IsDlgButtonChecked(hWnd, IDC_DENOISE) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_BUCKETS && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->bucketsAlways = IsDlgButtonChecked(hWnd, IDC_BUCKETS) == BST_CHECKED;
        if (dlg && LOWORD(wParam) == IDC_CONTINUE && HIWORD(wParam) == BN_CLICKED)
            dlg->rend->keepProgress = IsDlgButtonChecked(hWnd, IDC_CONTINUE) == BST_CHECKED;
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

static INT_PTR CALLBACK RealismDlgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GPURenderParamDlg* dlg = reinterpret_cast<GPURenderParamDlg*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtr(hWnd, GWLP_USERDATA, lParam);
        return TRUE;
    case WM_COMMAND:
        if (dlg && HIWORD(wParam) == BN_CLICKED) dlg->RealismChanged(LOWORD(wParam), NULL);
        return TRUE;
    case CC_SPINNER_CHANGE:
        if (dlg) dlg->RealismChanged(LOWORD(wParam), reinterpret_cast<ISpinnerControl*>(lParam));
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (dlg) dlg->ir->RollupMouseMessage(hWnd, msg, wParam, lParam);
        return TRUE;
    default:
        return FALSE;
    }
}

// Outlines, fire light and light mixer: the settings go through the same table
// as the realism rollup's; the nine mixer rows are gMixer's.
static INT_PTR CALLBACK MixerDlgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GPURenderParamDlg* dlg = reinterpret_cast<GPURenderParamDlg*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
    const int id = LOWORD(wParam);
    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtr(hWnd, GWLP_USERDATA, lParam);
        return TRUE;
    case WM_COMMAND:
        if (!dlg || HIWORD(wParam) != BN_CLICKED) return TRUE;
        if (id == IDC_M_REMIX)
        {
            if (!GrRemix())
                MessageBox(hWnd, _T("Nothing to mix yet: switch on \"Keep each light's share\" and render once."), _T("GPU Render"), MB_OK);
        }
        else if (id == IDC_M_TOLIGHTS)
        {
            int n = GrMixToLights();
            TSTR s;
            s.printf(n > 0 ? _T("%d light(s) changed (Edit > Undo takes it back). Render again to see it with the reflections of the new settings.")
                           : _T("No light was changed: the mixer is at 1, or these lights have no multiplier."), n);
            MessageBox(hWnd, s.data(), _T("GPU Render"), MB_OK);
            dlg->LoadMixer(FALSE);
        }
        else dlg->RealismChanged(id, NULL);
        return TRUE;
    case CC_SPINNER_CHANGE:
        if (dlg)
        {
            ISpinnerControl* spin = reinterpret_cast<ISpinnerControl*>(lParam);
            if (id >= IDC_M_SPIN0 && id <= IDC_M_SPIN0 + RT_MAX_GROUPS)
            {
                int row = id - IDC_M_SPIN0, n = (int)gMixer.names.size();
                if (row <= n) gMixer.mult[row == n ? RT_MAX_GROUPS : row] = spin->GetFVal();
            }
            else dlg->RealismChanged(id, spin);
        }
        return TRUE;
    case CC_COLOR_CHANGE:
        if (dlg && id == IDC_M_OUTC)
        {
            COLORREF c = reinterpret_cast<IColorSwatch*>(lParam)->GetColor();
            dlg->rend->outlineColor = (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
        }
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (dlg) dlg->ir->RollupMouseMessage(hWnd, msg, wParam, lParam);
        return TRUE;
    default:
        return FALSE;
    }
}

GPURenderParamDlg::GPURenderParamDlg(GPURenderer* r, IRendParams* i, BOOL prog)
    : rend(r), ir(i), hPanel(NULL), hRealism(NULL), hMixer(NULL)
{
    hPanel = ir->AddRollupPage(hInstance, MAKEINTRESOURCE(IDD_GPURENDER_PANEL),
                               PanelDlgProc, GetString(IDS_PANEL_TITLE),
                               reinterpret_cast<LPARAM>(this));
    hRealism = ir->AddRollupPage(hInstance, MAKEINTRESOURCE(IDD_REALISM_PANEL), RealismDlgProc,
                                 _T("GPU Render: Realism"), reinterpret_cast<LPARAM>(this), APPENDROLL_CLOSED);
    hMixer = ir->AddRollupPage(hInstance, MAKEINTRESOURCE(IDD_MIXER_PANEL), MixerDlgProc,
                               _T("GPU Render: Outlines, Fire, Light mixer"), reinterpret_cast<LPARAM>(this), APPENDROLL_CLOSED);
    rend->activeDlg = this;
    LoadControls(prog);
    UpdateInfo();
}

// Shows the renderer's settings in the panel (also after a preset).
void GPURenderParamDlg::LoadControls(BOOL prog)
{
    LoadRealism(prog);
    LoadMixer(prog);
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
        CheckDlgButton(hPanel, IDC_CONTINUE, rend->keepProgress ? BST_CHECKED : BST_UNCHECKED);
        if (prog) EnableWindow(GetDlgItem(hPanel, IDC_CONTINUE), FALSE);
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
    if (hRealism)
        ir->DeleteRollupPage(hRealism);
    if (hMixer)
        ir->DeleteRollupPage(hMixer);
}

// The mixer's rows and the outline colour.
void GPURenderParamDlg::LoadMixer(BOOL prog)
{
    if (!hMixer) return;
    if (IColorSwatch* cs = GetIColorSwatch(GetDlgItem(hMixer, IDC_M_OUTC)))
    {
        int c = rend->outlineColor;
        cs->SetColor(RGB((c >> 16) & 255, (c >> 8) & 255, c & 255), FALSE);
        ReleaseIColorSwatch(cs);
    }
    const int n = gMixer.w > 0 ? (int)gMixer.names.size() + 1 : 0;
    for (int i = 0; i <= RT_MAX_GROUPS; i++)
    {
        const bool on = i < n || (n == 0 && i == 0);
        SetDlgItemText(hMixer, IDC_M_NAME0 + i, n == 0 && i == 0 ? _T("(render with the box on)")
                       : (i >= n ? _T("") : (i == n - 1 ? _T("Sky, glow, background") : TSTR(gMixer.names[i].c_str()).data())));
        ShowWindow(GetDlgItem(hMixer, IDC_M_NAME0 + i), on ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hMixer, IDC_M_EDIT0 + i), i < n ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hMixer, IDC_M_SPIN0 + i), i < n ? SW_SHOW : SW_HIDE);
        ISpinnerControl* spin = GetISpinner(GetDlgItem(hMixer, IDC_M_SPIN0 + i));
        if (!spin) continue;
        spin->LinkToEdit(GetDlgItem(hMixer, IDC_M_EDIT0 + i), EDITTYPE_FLOAT);
        spin->SetLimits(0.0f, 1000.0f, FALSE);
        spin->SetScale(0.05f);
        spin->SetValue(gMixer.mult[i == n - 1 ? RT_MAX_GROUPS : i], FALSE);
        ReleaseISpinner(spin);
    }
}

void GPURenderParamDlg::UpdateInfo()
{
    LoadMixer(FALSE);
    if (!hPanel)
        return;
    SetDlgItemText(hPanel, IDC_DEVICE, gGpu.Describe(GrDevMask()).data());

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

// The realism rollup: each control edits the MAXScript option of that name;
// the panel shows value x mul (percent, haze per 1000 units).
struct GrRealismItem { int id, edit; const TCHAR* option; float mul, scale; };   // edit 0: check box
static const GrRealismItem kRealism[] =
{
    { IDC_R_FILMIC, 0, _T("filmic"), 1.0f, 1.0f },
    { IDC_R_BLOOM_SPIN, IDC_R_BLOOM_EDIT, _T("bloom"), 100.0f, 0.1f },
    { IDC_R_BLSIZE_SPIN, IDC_R_BLSIZE_EDIT, _T("bloomSize"), 1.0f, 0.05f },
    { IDC_R_GLARE_SPIN, IDC_R_GLARE_EDIT, _T("glare"), 100.0f, 0.1f },
    { IDC_R_GLSPIKE_SPIN, IDC_R_GLSPIKE_EDIT, _T("glareSpikes"), 1.0f, 1.0f },
    { IDC_R_GLANG_SPIN, IDC_R_GLANG_EDIT, _T("glareAngle"), 1.0f, 1.0f },
    { IDC_R_GRAIN_SPIN, IDC_R_GRAIN_EDIT, _T("filmGrain"), 100.0f, 1.0f },
    { IDC_R_CHROM_SPIN, IDC_R_CHROM_EDIT, _T("chromaticAberration"), 100.0f, 0.01f },
    { IDC_R_DISTORT_SPIN, IDC_R_DISTORT_EDIT, _T("lensDistortion"), 100.0f, 0.1f },
    { IDC_R_LDS, 0, _T("lowNoiseSampling"), 1.0f, 1.0f },
    { IDC_R_CLAMPI, 0, _T("clampBounceOnly"), 1.0f, 1.0f },
    { IDC_R_CAUST, 0, _T("caustics"), 1.0f, 1.0f },
    { IDC_R_MAXB_SPIN, IDC_R_MAXB_EDIT, _T("giMaxBounces"), 1.0f, 1.0f },
    { IDC_R_AERIAL_SPIN, IDC_R_AERIAL_EDIT, _T("aerialDistance"), 1.0f, 10.0f },
    { IDC_R_HAZE_SPIN, IDC_R_HAZE_EDIT, _T("mediumDensity"), 1000.0f, 0.01f },
    { IDC_R_HAZEALB_SPIN, IDC_R_HAZEALB_EDIT, _T("mediumAlbedo"), 1.0f, 0.01f },
    { IDC_R_HAZEG_SPIN, IDC_R_HAZEG_EDIT, _T("mediumAnisotropy"), 1.0f, 0.01f },
    { IDC_R_HAZED_SPIN, IDC_R_HAZED_EDIT, _T("mediumDistance"), 1.0f, 10.0f },
    { IDC_R_CCOVER_SPIN, IDC_R_CCOVER_EDIT, _T("cloudCover"), 100.0f, 1.0f },
    { IDC_R_CDENS_SPIN, IDC_R_CDENS_EDIT, _T("cloudDensity"), 1.0f, 0.05f },
    { IDC_R_CBASE_SPIN, IDC_R_CBASE_EDIT, _T("cloudBase"), 1.0f, 10.0f },
    { IDC_R_CTOP_SPIN, IDC_R_CTOP_EDIT, _T("cloudTop"), 1.0f, 10.0f },
    { IDC_R_CSIZE_SPIN, IDC_R_CSIZE_EDIT, _T("cloudSize"), 1.0f, 10.0f },
    { IDC_R_CSEED_SPIN, IDC_R_CSEED_EDIT, _T("cloudSeed"), 1.0f, 1.0f },
    { IDC_M_OUTL, 0, _T("outlines"), 1.0f, 1.0f },
    { IDC_M_OUTW_SPIN, IDC_M_OUTW_EDIT, _T("outlineWidth"), 1.0f, 0.1f },
    { IDC_M_OUTA_SPIN, IDC_M_OUTA_EDIT, _T("outlineAngle"), 1.0f, 1.0f },
    { IDC_M_FIRE_SPIN, IDC_M_FIRE_EDIT, _T("fireLight"), 1.0f, 0.05f },
    { IDC_M_MIX, 0, _T("lightMixer"), 1.0f, 1.0f },
    { IDC_M_PANO_SPIN, IDC_M_PANO_EDIT, _T("panorama"), 1.0f, 1.0f },
    { IDC_M_EYE_SPIN, IDC_M_EYE_EDIT, _T("eyeDistance"), 1.0f, 0.1f },
};
static const int kNumRealism = sizeof(kRealism) / sizeof(kRealism[0]);

void GPURenderParamDlg::LoadRealism(BOOL prog)
{
    if (!hRealism || !hMixer) return;
    for (int k = 0; k < kNumRealism; k++)
    {
        const GrRealismItem& it = kRealism[k];
        const GrOption* o = FindOption(it.option);
        if (!o) continue;
        const HWND page = PageOf(it.id);
        if (it.edit == 0)
        {
            CheckDlgButton(page, it.id, rend->*(o->i) ? BST_CHECKED : BST_UNCHECKED);
            if (prog) EnableWindow(GetDlgItem(page, it.id), FALSE);
            continue;
        }
        ISpinnerControl* spin = GetISpinner(GetDlgItem(page, it.id));
        if (!spin) continue;
        spin->LinkToEdit(GetDlgItem(page, it.edit), o->i ? EDITTYPE_INT : EDITTYPE_FLOAT);
        if (o->i)
        {
            spin->SetLimits((int)o->lo, (int)o->hi, FALSE);
            spin->SetValue(rend->*(o->i), FALSE);
        }
        else
        {
            spin->SetLimits(o->lo * it.mul, o->hi * it.mul, FALSE);
            spin->SetScale(it.scale);
            spin->SetValue(rend->*(o->f) * it.mul, FALSE);
        }
        if (prog) spin->Disable();
        ReleaseISpinner(spin);
    }
}

void GPURenderParamDlg::RealismChanged(int id, ISpinnerControl* spin)
{
    for (int k = 0; k < kNumRealism; k++)
    {
        const GrRealismItem& it = kRealism[k];
        if (it.id != id || (it.edit == 0) != (spin == NULL)) continue;
        const GrOption* o = FindOption(it.option);
        if (!o) return;
        const HWND page = PageOf(it.id);
        if (!spin)     rend->*(o->i) = IsDlgButtonChecked(page, id) == BST_CHECKED;
        else if (o->i) rend->*(o->i) = spin->GetIVal();
        else           rend->*(o->f) = spin->GetFVal() / it.mul;
        return;
    }
}
