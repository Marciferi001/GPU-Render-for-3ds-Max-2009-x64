/**********************************************************************
    pbrmtl.cpp - GPU PBR Material (metal/roughness)

    A ParamBlock2 material with the usual PBR slots. GPU Render reads its
    parameters directly (export.cpp) and shades it with GGX microfacets.
    Shade() below is a preview for the Scanline renderer and the Material
    Editor sample slots, using the same model with Max's lights.
 **********************************************************************/
#include "pbrmtl.h"
#include "resource.h"

extern HINSTANCE hInstance;
TCHAR* GrGetString(int id);

#define PBLOCK_REF 0

//---------------------------------------------------------------------
class PbrMtl : public Mtl
{
public:
    IParamBlock2* pblock;
    Interval ivalid;

    // Cached values (Update)
    Color baseColor, emissionColor;
    float metallic, roughness, emissionStrength, opacity, transmission, ior;
    float sheen, coat, coatRough, sssRadius;   // for the Scanline preview
    Texmap* maps[PBR_NUM_MAPS];

    PbrMtl(BOOL loading);

    // MtlBase / Mtl
    ParamDlg* CreateParamDlg(HWND hwMtlEdit, IMtlParams* imp);
    void Update(TimeValue t, Interval& valid);
    Interval Validity(TimeValue t);
    void Reset();
    void NotifyChanged() { NotifyDependents(FOREVER, PART_ALL, REFMSG_CHANGE); }

    void SetAmbient(Color c, TimeValue t) {}
    void SetDiffuse(Color c, TimeValue t) { pblock->SetValue(pbr_base_color, t, c); }
    void SetSpecular(Color c, TimeValue t) {}
    void SetShininess(float v, TimeValue t) {}
    Color GetAmbient(int mtlNum = 0, BOOL backFace = FALSE) { return baseColor * 0.2f; }
    Color GetDiffuse(int mtlNum = 0, BOOL backFace = FALSE) { return baseColor; }
    Color GetSpecular(int mtlNum = 0, BOOL backFace = FALSE)
    {
        Color f0 = Color(0.04f, 0.04f, 0.04f) * (1.0f - metallic) + baseColor * metallic;
        return f0;
    }
    float GetXParency(int mtlNum = 0, BOOL backFace = FALSE) { return 1.0f - opacity; }
    float GetShininess(int mtlNum = 0, BOOL backFace = FALSE) { return 1.0f - roughness; }
    float GetShinStr(int mtlNum = 0, BOOL backFace = FALSE) { return 1.0f; }
    float WireSize(int mtlNum = 0, BOOL backFace = FALSE) { return 1.0f; }
    Color GetSelfIllumColor(int mtlNum = 0, BOOL backFace = FALSE) { return emissionColor * emissionStrength; }

    void Shade(ShadeContext& sc);

    // Sub-texmaps live in the parameter block.
    int NumSubTexmaps() { return PBR_NUM_MAPS; }
    Texmap* GetSubTexmap(int i);
    void SetSubTexmap(int i, Texmap* m);
    TSTR GetSubTexmapSlotName(int i);
    TSTR GetSubTexmapTVName(int i) { return GetSubTexmapSlotName(i); }

    // Animatable / references
    Class_ID ClassID() { return GPUPBR_CLASS_ID; }
    SClass_ID SuperClassID() { return MATERIAL_CLASS_ID; }
    void GetClassName(TSTR& s) { s = GrGetString(IDS_PBR_CLASS_NAME); }
    void DeleteThis() { delete this; }
    int NumSubs() { return 1; }
    Animatable* SubAnim(int i) { return i == 0 ? pblock : NULL; }
    TSTR SubAnimName(int i) { return TSTR(GrGetString(IDS_PBR_PARAMS)); }
    int NumRefs() { return 1; }
    RefTargetHandle GetReference(int i) { return i == PBLOCK_REF ? pblock : NULL; }
    void SetReference(int i, RefTargetHandle r) { if (i == PBLOCK_REF) pblock = (IParamBlock2*)r; }
    int NumParamBlocks() { return 1; }
    IParamBlock2* GetParamBlock(int i) { return pblock; }
    IParamBlock2* GetParamBlockByID(BlockID id) { return (pblock && pblock->ID() == id) ? pblock : NULL; }
    RefTargetHandle Clone(RemapDir& remap);
    RefResult NotifyRefChanged(Interval changeInt, RefTargetHandle hTarget, PartID& partID, RefMessage message);
    IOResult Save(ISave* isave);
    IOResult Load(ILoad* iload);
};

//---------------------------------------------------------------------
class PbrMtlClassDesc : public ClassDesc2
{
public:
    int IsPublic() { return TRUE; }
    void* Create(BOOL loading = FALSE) { return new PbrMtl(loading); }
    const TCHAR* ClassName() { return GrGetString(IDS_PBR_CLASS_NAME); }
    SClass_ID SuperClassID() { return MATERIAL_CLASS_ID; }
    Class_ID ClassID() { return GPUPBR_CLASS_ID; }
    const TCHAR* Category() { return _T(""); }
    const TCHAR* InternalName() { return _T("GPUPBRMaterial"); }
    HINSTANCE HInstance() { return hInstance; }
};

static PbrMtlClassDesc gPbrDesc;
ClassDesc2* GetPbrMtlDesc() { return &gPbrDesc; }

static ParamBlockDesc2 gPbrParamBlk(pbr_params, _T("params"), 0, &gPbrDesc,
    P_AUTO_CONSTRUCT + P_AUTO_UI, PBLOCK_REF,
    IDD_PBR_PANEL, IDS_PBR_PARAMS, 0, 0, NULL,

    pbr_base_color, _T("baseColor"), TYPE_RGBA, P_ANIMATABLE, IDS_PBR_P_BASE,
        p_default, Color(0.8f, 0.8f, 0.8f),
        p_ui, TYPE_COLORSWATCH, IDC_PBR_BASE_SWATCH,
        end,
    pbr_base_map, _T("baseColorMap"), TYPE_TEXMAP, 0, IDS_PBR_P_BASEMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_BASE_MAP,
        p_subtexno, PBR_MAP_BASE,
        end,

    pbr_metallic, _T("metallic"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_METAL,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_METAL_EDIT, IDC_PBR_METAL_SPIN, 0.01f,
        end,
    pbr_metallic_map, _T("metallicMap"), TYPE_TEXMAP, 0, IDS_PBR_P_METALMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_METAL_MAP,
        p_subtexno, PBR_MAP_METAL,
        end,

    pbr_roughness, _T("roughness"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_ROUGH,
        p_default, 0.5f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_ROUGH_EDIT, IDC_PBR_ROUGH_SPIN, 0.01f,
        end,
    pbr_roughness_map, _T("roughnessMap"), TYPE_TEXMAP, 0, IDS_PBR_P_ROUGHMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_ROUGH_MAP,
        p_subtexno, PBR_MAP_ROUGH,
        end,

    pbr_normal_map, _T("normalMap"), TYPE_TEXMAP, 0, IDS_PBR_P_NORMALMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_NORMAL_MAP,
        p_subtexno, PBR_MAP_NORMAL,
        end,
    pbr_normal_strength, _T("normalStrength"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_NORMALSTR,
        p_default, 1.0f,
        p_range, 0.0f, 10.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_NORMAL_EDIT, IDC_PBR_NORMAL_SPIN, 0.01f,
        end,
    pbr_normal_flipgreen, _T("normalFlipGreen"), TYPE_BOOL, 0, IDS_PBR_P_FLIPGREEN,
        p_default, FALSE,
        p_ui, TYPE_SINGLECHEKBOX, IDC_PBR_FLIPGREEN,
        end,

    pbr_emission_color, _T("emissionColor"), TYPE_RGBA, P_ANIMATABLE, IDS_PBR_P_EMIT,
        p_default, Color(0.0f, 0.0f, 0.0f),
        p_ui, TYPE_COLORSWATCH, IDC_PBR_EMIT_SWATCH,
        end,
    pbr_emission_strength, _T("emissionStrength"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_EMITSTR,
        p_default, 1.0f,
        p_range, 0.0f, 1000000.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_EMIT_EDIT, IDC_PBR_EMIT_SPIN, 0.1f,
        end,
    pbr_emission_map, _T("emissionMap"), TYPE_TEXMAP, 0, IDS_PBR_P_EMITMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_EMIT_MAP,
        p_subtexno, PBR_MAP_EMISSION,
        end,

    pbr_opacity, _T("opacity"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_OPACITY,
        p_default, 1.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_OPAC_EDIT, IDC_PBR_OPAC_SPIN, 0.01f,
        end,
    pbr_opacity_map, _T("opacityMap"), TYPE_TEXMAP, 0, IDS_PBR_P_OPACMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_OPAC_MAP,
        p_subtexno, PBR_MAP_OPACITY,
        end,

    pbr_transmission, _T("transmission"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_TRANS,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_TRANS_EDIT, IDC_PBR_TRANS_SPIN, 0.01f,
        end,
    pbr_ior, _T("ior"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_IOR,
        p_default, 1.5f,
        p_range, 1.0f, 5.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_IOR_EDIT, IDC_PBR_IOR_SPIN, 0.01f,
        end,
    // Light passing through (transmission) fades to this colour after this
    // distance, and keeps fading deeper in: white = clear.
    pbr_absorb_color, _T("absorptionColor"), TYPE_RGBA, P_ANIMATABLE, IDS_PBR_P_ABSCOL,
        p_default, Color(1.0f, 1.0f, 1.0f),
        p_ui, TYPE_COLORSWATCH, IDC_PBR_ABS_SWATCH,
        end,
    pbr_absorb_dist, _T("absorptionDistance"), TYPE_WORLD, P_ANIMATABLE, IDS_PBR_P_ABSDIST,
        p_default, 100.0f,
        p_range, 0.001f, 1000000.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_PBR_ABSD_EDIT, IDC_PBR_ABSD_SPIN, SPIN_AUTOSCALE,
        end,
    // Share of the diffuse light that passes through to the other side
    // (lit-through leaves), tinted by the base colour and this colour.
    pbr_transl, _T("translucency"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_TRL,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_TRL_EDIT, IDC_PBR_TRL_SPIN, 0.01f,
        end,
    pbr_transl_color, _T("translucencyColor"), TYPE_RGBA, P_ANIMATABLE, IDS_PBR_P_TRLCOL,
        p_default, Color(1.0f, 1.0f, 1.0f),
        p_ui, TYPE_COLORSWATCH, IDC_PBR_TRL_SWATCH,
        end,
    pbr_transl_map, _T("translucencyMap"), TYPE_TEXMAP, 0, IDS_PBR_P_TRLMAP,
        p_ui, TYPE_TEXMAPBUTTON, IDC_PBR_TRL_MAP,
        p_subtexno, PBR_MAP_TRANSL,
        end,
    // Stretched highlights (brushed metal): 0 = round, 1 = most stretched,
    // along the UVs' U direction turned by the rotation.
    pbr_aniso, _T("anisotropy"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_ANISO,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_ANISO_EDIT, IDC_PBR_ANISO_SPIN, 0.01f,
        end,
    pbr_aniso_rot, _T("anisotropyRotation"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_ANISOROT,
        p_default, 0.0f,
        p_range, -360.0f, 360.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_ANROT_EDIT, IDC_PBR_ANROT_SPIN, 1.0f,
        end,
    // GPU extras (0 = off).
    pbr_sheen, _T("sheen"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_SHEEN,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_SHEEN_EDIT, IDC_PBR_SHEEN_SPIN, 0.01f,
        end,
    pbr_coat, _T("coat"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_COAT,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_COAT_EDIT, IDC_PBR_COAT_SPIN, 0.01f,
        end,
    pbr_coat_rough, _T("coatRoughness"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_COATROUGH,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_COATROUGHNESS_EDIT, IDC_PBR_COATROUGHNESS_SPIN, 0.01f,
        end,
    pbr_sss_radius, _T("sssRadius"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_SSS,
        p_default, 0.0f,
        p_range, 0.0f, 100000.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_PBR_SSSRADIUS_EDIT, IDC_PBR_SSSRADIUS_SPIN, 0.1f,
        end,
    pbr_dispersion, _T("dispersion"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_DISP,
        p_default, 0.0f,
        p_range, 0.0f, 0.5f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_DISPERSION_EDIT, IDC_PBR_DISPERSION_SPIN, 0.001f,
        end,
    pbr_priority, _T("priority"), TYPE_INT, 0, IDS_PBR_P_PRIO,
        p_default, 0,
        p_range, 0, 100,
        p_ui, TYPE_SPINNER, EDITTYPE_INT, IDC_PBR_PRIO_EDIT, IDC_PBR_PRIO_SPIN, 1.0f,
        end,
    pbr_flakes, _T("flakes"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_FLAKES,
        p_default, 0.0f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_FLAKES_EDIT, IDC_PBR_FLAKES_SPIN, 0.01f,
        end,
    pbr_flake_size, _T("flakeSize"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_FLAKESIZE,
        p_default, 0.1f,
        p_range, 0.0001f, 100000.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_PBR_FLAKESIZE_EDIT, IDC_PBR_FLAKESIZE_SPIN, 0.01f,
        end,
    pbr_film, _T("filmThickness"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_FILM,
        p_default, 0.0f,
        p_range, 0.0f, 5000.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_FILM_EDIT, IDC_PBR_FILM_SPIN, 10.0f,
        end,
    pbr_film_vary, _T("filmVariation"), TYPE_FLOAT, P_ANIMATABLE, IDS_PBR_P_FILMVARY,
        p_default, 0.5f,
        p_range, 0.0f, 1.0f,
        p_ui, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_PBR_FILMVARY_EDIT, IDC_PBR_FILMVARY_SPIN, 0.01f,
        end,
    pbr_hair, _T("hairShading"), TYPE_INT, 0, IDS_PBR_P_HAIR,
        p_default, 0,
        p_range, 0, 2,
        p_ui, TYPE_SPINNER, EDITTYPE_INT, IDC_PBR_HAIR_EDIT, IDC_PBR_HAIR_SPIN, 1.0f,
        end,

    end
);

static const ParamID kMapParams[PBR_NUM_MAPS] =
{
    pbr_base_map, pbr_metallic_map, pbr_roughness_map, pbr_normal_map, pbr_emission_map, pbr_opacity_map, pbr_transl_map
};

//---------------------------------------------------------------------
PbrMtl::PbrMtl(BOOL loading) : pblock(NULL)
{
    baseColor = Color(0.8f, 0.8f, 0.8f);
    emissionColor = Color(0.0f, 0.0f, 0.0f);
    metallic = 0.0f; roughness = 0.5f; emissionStrength = 1.0f;
    opacity = 1.0f; transmission = 0.0f; ior = 1.5f;
    sheen = 0.0f; coat = 0.0f; coatRough = 0.0f; sssRadius = 0.0f;
    for (int i = 0; i < PBR_NUM_MAPS; i++) maps[i] = NULL;
    if (!loading)
        Reset();
}

void PbrMtl::Reset()
{
    // Reset Map/Mtl to Default Settings: put the existing block's values
    // back to their defaults and update the open rollup. Making a new block
    // instead (MakeAutoParamBlocks) left the open rollup on the deleted
    // block, and Max crashed (15 Dec, GTX 950M laptop).
    ivalid.SetEmpty();
    for (int i = 0; i < PBR_NUM_MAPS; i++) maps[i] = NULL;
    if (pblock) gPbrDesc.Reset(this, TRUE);
    else gPbrDesc.MakeAutoParamBlocks(this);
    NotifyChanged();
}

ParamDlg* PbrMtl::CreateParamDlg(HWND hwMtlEdit, IMtlParams* imp)
{
    return gPbrDesc.CreateParamDlgs(hwMtlEdit, imp, this);
}

Interval PbrMtl::Validity(TimeValue t)
{
    Interval valid = FOREVER;
    Update(t, valid);
    return ivalid;
}

void PbrMtl::Update(TimeValue t, Interval& valid)
{
    if (!ivalid.InInterval(t))
    {
        ivalid.SetInfinite();
        pblock->GetValue(pbr_base_color, t, baseColor, ivalid);
        pblock->GetValue(pbr_metallic, t, metallic, ivalid);
        pblock->GetValue(pbr_roughness, t, roughness, ivalid);
        pblock->GetValue(pbr_emission_color, t, emissionColor, ivalid);
        pblock->GetValue(pbr_emission_strength, t, emissionStrength, ivalid);
        pblock->GetValue(pbr_opacity, t, opacity, ivalid);
        pblock->GetValue(pbr_transmission, t, transmission, ivalid);
        pblock->GetValue(pbr_ior, t, ior, ivalid);
        pblock->GetValue(pbr_sheen, t, sheen, ivalid);
        pblock->GetValue(pbr_coat, t, coat, ivalid);
        pblock->GetValue(pbr_coat_rough, t, coatRough, ivalid);
        pblock->GetValue(pbr_sss_radius, t, sssRadius, ivalid);
        for (int i = 0; i < PBR_NUM_MAPS; i++)
        {
            maps[i] = pblock->GetTexmap(kMapParams[i], t);
            if (maps[i])
                maps[i]->Update(t, ivalid);
        }
    }
    valid &= ivalid;
}

Texmap* PbrMtl::GetSubTexmap(int i)
{
    return (i >= 0 && i < PBR_NUM_MAPS) ? pblock->GetTexmap(kMapParams[i]) : NULL;
}

void PbrMtl::SetSubTexmap(int i, Texmap* m)
{
    if (i < 0 || i >= PBR_NUM_MAPS) return;
    pblock->SetValue(kMapParams[i], 0, m);
    ParamID pid = kMapParams[i];
    gPbrParamBlk.InvalidateUI(pid);
    ivalid.SetEmpty();
}

TSTR PbrMtl::GetSubTexmapSlotName(int i)
{
    static const int ids[PBR_NUM_MAPS] =
    {
        IDS_PBR_P_BASEMAP, IDS_PBR_P_METALMAP, IDS_PBR_P_ROUGHMAP,
        IDS_PBR_P_NORMALMAP, IDS_PBR_P_EMITMAP, IDS_PBR_P_OPACMAP, IDS_PBR_P_TRLMAP
    };
    return (i >= 0 && i < PBR_NUM_MAPS) ? TSTR(GrGetString(ids[i])) : TSTR(_T(""));
}

RefTargetHandle PbrMtl::Clone(RemapDir& remap)
{
    PbrMtl* m = new PbrMtl(TRUE);
    *((MtlBase*)m) = *((MtlBase*)this);
    m->ReplaceReference(PBLOCK_REF, remap.CloneRef(pblock));
    m->ivalid.SetEmpty();
    BaseClone(this, m, remap);
    return m;
}

RefResult PbrMtl::NotifyRefChanged(Interval changeInt, RefTargetHandle hTarget, PartID& partID, RefMessage message)
{
    switch (message)
    {
    case REFMSG_CHANGE:
        ivalid.SetEmpty();
        if (hTarget == pblock)
            gPbrParamBlk.InvalidateUI(pblock->LastNotifyParamID());
        break;
    }
    return REF_SUCCEED;
}

#define MTL_HDR_CHUNK 0x4000

IOResult PbrMtl::Save(ISave* isave)
{
    isave->BeginChunk(MTL_HDR_CHUNK);
    IOResult res = MtlBase::Save(isave);
    if (res != IO_OK) return res;
    isave->EndChunk();
    return IO_OK;
}

IOResult PbrMtl::Load(ILoad* iload)
{
    IOResult res;
    while (IO_OK == (res = iload->OpenChunk()))
    {
        if (iload->CurChunkID() == MTL_HDR_CHUNK)
            res = MtlBase::Load(iload);
        iload->CloseChunk();
        if (res != IO_OK) return res;
    }
    return IO_OK;
}

//---------------------------------------------------------------------
// Preview shading (Scanline / Material Editor)
//---------------------------------------------------------------------
static float Lum(const Color& c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }
static float Clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

void PbrMtl::Shade(ShadeContext& sc)
{
    if (gbufID) sc.SetGBufferID(gbufID);
    if (sc.mode == SCMODE_SHADOW)
    {
        float op = opacity;
        if (maps[PBR_MAP_OPACITY] && sc.doMaps) op = Lum(maps[PBR_MAP_OPACITY]->EvalColor(sc));
        float t = (1.0f - op) + op * transmission * (1.0f - metallic);
        sc.out.t = Color(t, t, t);
        return;
    }

    Color base = baseColor;
    float metal = metallic, rough = roughness, op = opacity;
    if (sc.doMaps)
    {
        // Maps lie over their colour by their alpha, as in Max's materials.
        if (maps[PBR_MAP_BASE])  { AColor c = maps[PBR_MAP_BASE]->EvalColor(sc); base = Color(c.r, c.g, c.b) + base * (1.0f - Clamp01(c.a)); }
        if (maps[PBR_MAP_METAL]) metal = Lum(maps[PBR_MAP_METAL]->EvalColor(sc));
        if (maps[PBR_MAP_ROUGH]) rough = Lum(maps[PBR_MAP_ROUGH]->EvalColor(sc));
        if (maps[PBR_MAP_OPACITY]) op = Lum(maps[PBR_MAP_OPACITY]->EvalColor(sc));
    }
    metal = metal < 0.0f ? 0.0f : (metal > 1.0f ? 1.0f : metal);
    rough = rough < 0.0f ? 0.0f : (rough > 1.0f ? 1.0f : rough);

    Point3 N = sc.Normal();
    Point3 V = -sc.V();
    float ndv = DotProd(N, V);
    if (ndv < 1e-4f) ndv = 1e-4f;
    float alpha = rough * rough; if (alpha < 0.002f) alpha = 0.002f;
    float a2 = alpha * alpha;
    Color F0 = Color(0.04f, 0.04f, 0.04f) * (1.0f - metal) + base * metal;
    float trans = transmission * (1.0f - metal);
    if (sssRadius > 0.0f) trans = 0.0f;     // subsurface: light comes back out, not through
    Color kd = base * ((1.0f - metal) * (1.0f - trans));
    // Sheen, clear coat: the same formulas as GPU Render (rtMakeBsdf).
    float g5 = 1.0f - ndv; g5 = g5 * g5 * g5 * g5 * g5;
    if (sheen > 0.0f)
    {
        float g = 1.0f - ndv; g = g * g; g = g * g;
        kd += (base * 0.5f + Color(0.5f, 0.5f, 0.5f)) * (sheen * g * (1.0f - metal));
    }
    float coatF = coat * (0.04f + 0.96f * g5), baseK = 1.0f - coatF;
    float ca = coatRough * coatRough; if (ca < 0.002f) ca = 0.002f;
    float ca2 = ca * ca;
    // Subsurface stand-in: light wraps a little past the terminator.
    float wrap = sssRadius > 0.0f ? 0.4f : 0.0f;

    Color diff(0.0f, 0.0f, 0.0f), spec(0.0f, 0.0f, 0.0f);
    for (int i = 0; i < sc.nLights; i++)
    {
        LightDesc* l = sc.Light(i);
        Color lc; Point3 L; float ndl, dc;
        if (!l) continue;
        const float wn = 1.0f / ((1.0f + wrap) * (1.0f + wrap));
        if (!l->Illuminate(sc, N, lc, L, ndl, dc) || ndl <= 0.0f)
        {
            // Max's lights give nothing past the terminator: ask with the
            // normal turned round, or the wrapped light would stop in a hard line.
            Point3 B = -N;
            if (wrap > 0.0f && l->Illuminate(sc, B, lc, L, ndl, dc) && ndl > 0.0f && ndl < wrap)
                diff += lc * ((wrap - ndl) * wn);
            continue;
        }
        diff += lc * ((ndl + wrap) * wn);
        Point3 H = Normalize(L + V);
        float ndh = DotProd(N, H), vdh = DotProd(V, H);
        if (ndh <= 0.0f) continue;
        float d = ndh * ndh * (a2 - 1.0f) + 1.0f;
        float D = a2 / (3.14159265f * d * d);
        float k = alpha * 0.5f;
        float G = (ndv / (ndv * (1.0f - k) + k)) * (ndl / (ndl * (1.0f - k) + k));
        float f = 1.0f - (vdh < 0.0f ? 0.0f : vdh); f = f * f * f * f * f;
        Color F = F0 + (Color(1.0f, 1.0f, 1.0f) - F0) * f;
        spec += F * lc * (D * G / (4.0f * ndv * ndl) * ndl * 3.14159265f * baseK);
        if (coat > 0.0f)
        {
            float cd = ndh * ndh * (ca2 - 1.0f) + 1.0f, ck = ca * 0.5f;
            float cD = ca2 / (3.14159265f * cd * cd);
            float cG = (ndv / (ndv * (1.0f - ck) + ck)) * (ndl / (ndl * (1.0f - ck) + ck));
            spec += lc * (coat * (0.04f + 0.96f * f) * cD * cG / (4.0f * ndv) * 3.14159265f);
        }
    }

    // Stand-in for reflections in the preview: a soft grey environment,
    // dimmed by roughness (GPU Render traces the real reflections).
    float fv = 1.0f - ndv; fv = fv * fv * fv * fv * fv;
    Color Fv = F0 + (Color(1.0f, 1.0f, 1.0f) - F0) * fv;
    Color env = Fv * (0.35f * (1.0f - 0.7f * rough) * baseK);
    float cenv = coatF * 0.35f * (1.0f - 0.7f * coatRough);
    env += Color(cenv, cenv, cenv);

    Color emit = emissionColor * emissionStrength;
    if (sc.doMaps && maps[PBR_MAP_EMISSION])
    {
        AColor c = maps[PBR_MAP_EMISSION]->EvalColor(sc);
        emit = (Color(c.r, c.g, c.b) + emissionColor * (1.0f - Clamp01(c.a))) * emissionStrength;
    }

    Color c = kd * (diff + sc.ambientLight) * baseK + spec + env + emit;
    float t = (1.0f - op) + op * trans;
    sc.out.c = c * op;
    sc.out.t = Color(t, t, t);
    sc.out.ior = ior;
}
