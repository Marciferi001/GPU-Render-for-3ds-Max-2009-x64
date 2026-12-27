/**********************************************************************
    settings.cpp - the settings: saved with the scene, and by name in MAXScript
 **********************************************************************/
#include "gpurender.h"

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
#define CHUNK_POSTFX    0x02B0      // image effects: 8 floats + 2 ints
#define CHUNK_REALISM   0x02C0      // roulette, aerial, medium: 6 floats + 2 ints
#define CHUNK_REALISM2  0x02D0      // sampling, clamp, clouds: 6 floats + 4 ints

#define CHUNK_V3        0x02E0      // outlines, fire light, light mixer: 4 floats + 4 ints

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
        float pf[8] = { bloom, bloomSize, glare, glareAngle, chromatic, distortion, grain, 0.0f };
        int pi[2] = { glareSpikes, filmic };
        isave->BeginChunk(CHUNK_POSTFX);
        isave->Write(pf, sizeof(pf), &nb);
        isave->Write(pi, sizeof(pi), &nb);
        isave->EndChunk();
    }
    {
        ULONG nb;
        float rf[6] = { aerialDist, mediumDensity, mediumAlbedo, mediumG, mediumMaxDist, 0.0f };
        int ri[2] = { giMaxBounces, 0 };
        isave->BeginChunk(CHUNK_REALISM);
        isave->Write(rf, sizeof(rf), &nb);
        isave->Write(ri, sizeof(ri), &nb);
        isave->EndChunk();
        float cf[6] = { cloudCover, cloudBase, cloudTop, cloudSize, cloudDensity, 0.0f };
        int ci[4] = { lowNoise, clampBounce, cloudSeed, keepProgress };
        isave->BeginChunk(CHUNK_REALISM2);
        isave->Write(cf, sizeof(cf), &nb);
        isave->Write(ci, sizeof(ci), &nb);
        isave->EndChunk();
    }
    {
        ULONG nb;
        float vf[4] = { outlineWidth, outlineAngle, fireLight, eyeDistance };
        int vi[4] = { outlines, outlineColor, lightMixer, panorama };
        isave->BeginChunk(CHUNK_V3);
        isave->Write(vf, sizeof(vf), &nb);
        isave->Write(vi, sizeof(vi), &nb);
        isave->EndChunk();
    }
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
        case CHUNK_POSTFX:
        {
            float pf[8];
            int pi[2];
            if (iload->Read(pf, sizeof(pf), &nb) == IO_OK && iload->Read(pi, sizeof(pi), &nb) == IO_OK)
            {
                bloom = pf[0]; bloomSize = pf[1]; glare = pf[2]; glareAngle = pf[3];
                chromatic = pf[4]; distortion = pf[5]; grain = pf[6];
                glareSpikes = pi[0]; filmic = pi[1];
            }
            break;
        }
        case CHUNK_V3:
        {
            float vf[4];
            int vi[4];
            if (iload->Read(vf, sizeof(vf), &nb) == IO_OK && iload->Read(vi, sizeof(vi), &nb) == IO_OK)
            {
                outlineWidth = vf[0]; outlineAngle = vf[1]; fireLight = vf[2]; eyeDistance = vf[3];
                outlines = vi[0]; outlineColor = vi[1]; lightMixer = vi[2]; panorama = vi[3];
            }
            break;
        }
        case CHUNK_REALISM2:
        {
            float cf[6];
            int ci[4];
            if (iload->Read(cf, sizeof(cf), &nb) == IO_OK && iload->Read(ci, sizeof(ci), &nb) == IO_OK)
            {
                cloudCover = cf[0]; cloudBase = cf[1]; cloudTop = cf[2]; cloudSize = cf[3]; cloudDensity = cf[4];
                lowNoise = ci[0]; clampBounce = ci[1]; cloudSeed = ci[2]; keepProgress = ci[3];
            }
            break;
        }
        case CHUNK_REALISM:
        {
            float rf[6];
            int ri[2];
            if (iload->Read(rf, sizeof(rf), &nb) == IO_OK && iload->Read(ri, sizeof(ri), &nb) == IO_OK)
            {
                aerialDist = rf[0]; mediumDensity = rf[1]; mediumAlbedo = rf[2]; mediumG = rf[3];
                mediumMaxDist = rf[4]; giMaxBounces = ri[0];
            }
            break;
        }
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

//---------------------------------------------------------------------
// MAXScript access to the panel settings: a core interface "GPURender".
//   GPURender.setOption "gi" true      -- sets the current renderer's option
//   GPURender.getOption "gi"           -- its value (on/off as 1/0)
//   GPURender.optionNames()            -- all names
//   GPURender.setFogMap 1 1 someMap    -- Fog #1's colour (1) or opacity (2)
//                                         map, which MAXScript cannot set
// Works on the current production renderer when it is GPU Render.
//---------------------------------------------------------------------
static const GrOption kGrOptions[] =
{
    { _T("renderOnCPU"),      &GPURenderer::forceCPU,      NULL, 0, 1 },
    { _T("antialiasing"),     &GPURenderer::aaGrid,        NULL, 1, 8 },
    { _T("maxDepth"),         &GPURenderer::maxDepth,      NULL, 0, 16 },
    { _T("areaLightSamples"), &GPURenderer::lightSamples,  NULL, 1, 64 },
    { _T("manyLightPicks"),   &GPURenderer::lightPicks,    NULL, 0, 64 },
    { _T("wavefront"),        &GPURenderer::wavefront,     NULL, 0, 1 },
    { _T("workQueue"),        &GPURenderer::workQueue,     NULL, 0, 1 },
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
    { _T("bloom"),            NULL, &GPURenderer::bloom,         0, 0.5f },
    { _T("bloomSize"),        NULL, &GPURenderer::bloomSize,     0.1f, 10 },
    { _T("glare"),            NULL, &GPURenderer::glare,         0, 0.5f },
    { _T("glareSpikes"),      &GPURenderer::glareSpikes,   NULL, 2, 16 },
    { _T("glareAngle"),       NULL, &GPURenderer::glareAngle,    -180, 180 },
    { _T("chromaticAberration"), NULL, &GPURenderer::chromatic,  -0.05f, 0.05f },
    { _T("lensDistortion"),   NULL, &GPURenderer::distortion,    -0.5f, 0.5f },
    { _T("filmGrain"),        NULL, &GPURenderer::grain,         0, 1 },
    { _T("filmic"),           &GPURenderer::filmic,        NULL, 0, 1 },
    { _T("giMaxBounces"),     &GPURenderer::giMaxBounces,  NULL, 0, 32 },
    { _T("aerialDistance"),   NULL, &GPURenderer::aerialDist,    0, 10000000 },
    { _T("mediumDensity"),    NULL, &GPURenderer::mediumDensity, 0, 10 },
    { _T("mediumAlbedo"),     NULL, &GPURenderer::mediumAlbedo,  0, 1 },
    { _T("mediumAnisotropy"), NULL, &GPURenderer::mediumG,       -0.95f, 0.95f },
    { _T("mediumDistance"),   NULL, &GPURenderer::mediumMaxDist, 0, 10000000 },
    { _T("lowNoiseSampling"), &GPURenderer::lowNoise,      NULL, 0, 1 },
    { _T("clampBounceOnly"),  &GPURenderer::clampBounce,   NULL, 0, 1 },
    { _T("continueRender"),   &GPURenderer::keepProgress,  NULL, 0, 1 },
    { _T("cloudCover"),       NULL, &GPURenderer::cloudCover,    0, 1 },
    { _T("cloudBase"),        NULL, &GPURenderer::cloudBase,     0, 20000 },
    { _T("cloudTop"),         NULL, &GPURenderer::cloudTop,      10, 25000 },
    { _T("cloudSize"),        NULL, &GPURenderer::cloudSize,     50, 50000 },
    { _T("cloudDensity"),     NULL, &GPURenderer::cloudDensity,  0.01f, 10 },
    { _T("cloudSeed"),        &GPURenderer::cloudSeed,     NULL, 0, 1000 },
    { _T("outlines"),         &GPURenderer::outlines,      NULL, 0, 1 },
    { _T("outlineWidth"),     NULL, &GPURenderer::outlineWidth,  0.25f, 50 },
    { _T("outlineAngle"),     NULL, &GPURenderer::outlineAngle,  0, 180 },
    { _T("outlineColor"),     &GPURenderer::outlineColor,  NULL, 0, 16777215 },
    { _T("fireLight"),        NULL, &GPURenderer::fireLight,     0, 100 },
    { _T("lightMixer"),       &GPURenderer::lightMixer,    NULL, 0, 1 },
    { _T("panorama"),         &GPURenderer::panorama,      NULL, 0, 2 },
    { _T("eyeDistance"),      NULL, &GPURenderer::eyeDistance,   0, 100000 },
};

static GPURenderer* CurrentGpuRenderer()
{
    Renderer* r = GetCOREInterface()->GetCurrentRenderer();
    return (r && r->ClassID() == GPURENDER_CLASS_ID) ? static_cast<GPURenderer*>(r) : NULL;
}

const GrOption* FindOption(const TCHAR* name)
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
    enum { fn_set, fn_get, fn_names, fn_fogmap, fn_listdev, fn_setdev, fn_getdev, fn_savescene, fn_report, fn_mixnames, fn_mixset, fn_mixget, fn_remix, fn_tolights };
    BEGIN_FUNCTION_MAP
        FN_2(fn_set, TYPE_BOOL, SetOption, TYPE_STRING, TYPE_FLOAT)
        FN_1(fn_get, TYPE_FLOAT, GetOption, TYPE_STRING)
        FN_0(fn_names, TYPE_TSTR_BV, OptionNames)
        FN_3(fn_fogmap, TYPE_BOOL, SetFogMap, TYPE_INT, TYPE_INT, TYPE_TEXMAP)
        FN_0(fn_listdev, TYPE_TSTR_BV, ListDevices)
        FN_1(fn_setdev, TYPE_BOOL, SetDevices, TYPE_STRING)
        FN_0(fn_getdev, TYPE_TSTR_BV, GetDevices)
        FN_1(fn_savescene, TYPE_BOOL, SaveScene, TYPE_STRING)
        FN_0(fn_report, TYPE_TSTR_BV, DeviceReport)
        FN_0(fn_mixnames, TYPE_TSTR_BV, MixNames)
        FN_2(fn_mixset, TYPE_BOOL, SetMix, TYPE_INT, TYPE_FLOAT)
        FN_1(fn_mixget, TYPE_FLOAT, GetMix, TYPE_INT)
        FN_0(fn_remix, TYPE_BOOL, Remix)
        FN_0(fn_tolights, TYPE_INT, MixToLights)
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

    // GPUs (per machine, all renderer instances): listDevices() = a line per
    // installed GPU; setDevices "all" | "0,2"; getDevices() = "all" or "0,2".
    TSTR ListDevices() { return gGpu.List(GrDevMask()); }
    BOOL SetDevices(TCHAR* text)
    {
        unsigned m = 0u;
        bool c = false;
        if (!GrParseDevices(text, m, c)) return FALSE;
        int n = gGpu.DeviceCount();
        if (m != 0u && (n <= 0 || (m & (n >= 32 ? 0xffffffffu : ((1u << n) - 1u))) != m)) return FALSE;   // only installed GPUs
        GrSetDevMask(m, c);
        return TRUE;
    }
    TSTR GetDevices() { return GrDevText(GrDevMask(), gDevCpu); }

    // Light mixer (option "lightMixer"): the lights of the last render, a line
    // each - the last one is the sky, glowing objects and the background; their
    // brightness (1-based index); the picture mixed again; into the lights.
    TSTR MixNames()
    {
        TSTR s;
        if (gMixer.w <= 0) return s;
        for (size_t i = 0; i < gMixer.names.size(); i++) { s += TSTR(gMixer.names[i].c_str()); s += _T("\n"); }
        s += _T("Sky, glow, background");
        return s;
    }
    int MixIndex(int i)
    {
        int n = (int)gMixer.names.size();
        return gMixer.w <= 0 || i < 1 || i > n + 1 ? -1 : (i == n + 1 ? RT_MAX_GROUPS : i - 1);
    }
    BOOL SetMix(int index, float value)
    {
        int k = MixIndex(index);
        unsigned int bits;
        memcpy(&bits, &value, 4);
        if (k < 0 || (bits & 0x7fffffffu) >= 0x7f800000u) return FALSE;
        gMixer.mult[k] = value < 0.0f ? 0.0f : (value > 1000.0f ? 1000.0f : value);
        GPURenderer* r = CurrentGpuRenderer();
        if (r && r->activeDlg) r->activeDlg->LoadMixer(FALSE);
        return TRUE;
    }
    float GetMix(int index) { int k = MixIndex(index); return k < 0 ? 0.0f : gMixer.mult[k]; }
    BOOL Remix() { return GrRemix(); }
    int MixToLights() { return GrMixToLights(); }

    BOOL SaveScene(TCHAR* path) { gSaveScenePath = path ? path : _T(""); return TRUE; }

    // A report for bug reports: Windows, driver, GPUs and back ends, and a
    // benchmark render of gpurender_bench.grs (next to the plugin) on each
    // GPU. Also written to %TEMP%\gpurender_report.txt.
    TSTR DeviceReport()
    {
        TSTR r, one;
        OSVERSIONINFOEX os;
        memset(&os, 0, sizeof(os));
        os.dwOSVersionInfoSize = sizeof(os);
        GetVersionEx((OSVERSIONINFO*)&os);
        GrRealVersion(os);
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int cuda = grsDriverCuda();
        r = _T("GPU Render device report\n");
        one.printf(_T("Windows %d.%d build %d %s, %d CPU cores\n"), (int)os.dwMajorVersion, (int)os.dwMinorVersion,
                   (int)os.dwBuildNumber, os.szCSDVersion, (int)si.dwNumberOfProcessors);
        r += one;
        if (cuda) one.printf(_T("NVIDIA driver: supports CUDA %d.%d\n"), cuda / 1000, (cuda % 1000) / 10);
        else one = _T("NVIDIA driver: none found\n");
        r += one;
        one.printf(_T("Interface version %d; GPUs used: %s\n\n"), GRC_API_VERSION, GrDevText(GrDevMask(), gDevCpu).data());
        r += one;
        r += gGpu.List(GrDevMask());
        TSTR bench = GrPluginDir() + _T("gpurender_bench.grs");
        GrsFile f;
        const char* e = grsLoad(GrNarrow(bench.data()).c_str(), f);
        if (e) one.printf(_T("\nBenchmark: %s: %hs\n"), bench.data(), e);
        else one.printf(_T("\nBenchmark (gpurender_bench.grs, %d x %d, AA %d), each GPU alone:\n"),
                        f.set.width, f.set.height, f.set.aa);
        r += one;
        for (int d = 0; !e && d < gGpu.DeviceCount(); d++)
            r += gGpu.Bench(d, f);
        TCHAR tmp[MAX_PATH];
        GetTempPath(MAX_PATH, tmp);
        TSTR out = TSTR(tmp) + _T("gpurender_report.txt");
        FILE* fp = _tfopen(out.data(), _T("w"));
        if (fp) { _fputts(r.data(), fp); fclose(fp); }
        return r;
    }

    // False if GPU Render isn't the current renderer or the name is unknown.
    BOOL SetOption(TCHAR* name, float value)
    {
        GPURenderer* r = CurrentGpuRenderer();
        const GrOption* o = FindOption(name);
        if (!r || !o) return FALSE;
        unsigned int bits;
        memcpy(&bits, &value, 4);
        if ((bits & 0x7fffffffu) > 0x7f800000u) return FALSE;          // not a number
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
    GPURenderFP::fn_listdev, _T("listDevices"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_setdev, _T("setDevices"), 0, TYPE_BOOL, 0, 1,
        _T("devices"), 0, TYPE_STRING,
    GPURenderFP::fn_getdev, _T("getDevices"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_savescene, _T("saveScene"), 0, TYPE_BOOL, 0, 1,
        _T("file"), 0, TYPE_STRING,
    GPURenderFP::fn_report, _T("deviceReport"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_mixnames, _T("lightMixNames"), 0, TYPE_TSTR_BV, 0, 0,
    GPURenderFP::fn_mixset, _T("setLightMix"), 0, TYPE_BOOL, 0, 2,
        _T("index"), 0, TYPE_INT,
        _T("brightness"), 0, TYPE_FLOAT,
    GPURenderFP::fn_mixget, _T("getLightMix"), 0, TYPE_FLOAT, 0, 1,
        _T("index"), 0, TYPE_INT,
    GPURenderFP::fn_remix, _T("remix"), 0, TYPE_BOOL, 0, 0,
    GPURenderFP::fn_tolights, _T("mixToLights"), 0, TYPE_INT, 0, 0,
    end);
