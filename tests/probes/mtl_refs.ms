-- Reference pictures for the materials GPU Render learns in 3.0. Each case: a ball,
-- a box and a teapot of the material on a checker floor. global MRWhich = #("scan",
-- "mr", "gpu"), global MROnly = #("blend*"). output\mtl\<case>_<renderer>.png
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
global MRWhich, MROnly, MRCases = #(), MROut = GR_TESTS + @"output\mtl\"
if MRWhich == undefined do MRWhich = #("scan", "mr", "gpu")
makeDir MROut
fn mrAdd n f mr:false = append MRCases #(n, f, mr)
fn std c = StandardMaterial diffuse:c specularLevel:0
fn ad = (local m = Arch___Design__mi(); m)
-- Standard sub-materials
fn m_blend = Blend map1:(std (color 200 60 40)) map2:(std (color 40 90 200)) mixAmount:30
fn m_blendmask = Blend map1:(std (color 200 60 40)) map2:(StandardMaterial diffuse:(color 40 90 200) specularLevel:80 glossiness:40) mask:(local c = checker(); c.coords.U_Tiling = 6; c.coords.V_Tiling = 4; c)
fn m_blendcurve = Blend map1:(std (color 200 60 40)) map2:(std (color 40 90 200)) mask:(Gradient()) useCurve:true lower:0.4 upper:0.6
fn m_double = DoubleSided material1:(std (color 200 60 40)) material2:(std (color 40 190 60)) translucency:0
fn m_double50 = DoubleSided material1:(std (color 200 60 40)) material2:(std (color 40 190 60)) translucency:40
fn m_top = TopBottom topMaterial:(std (color 230 230 235)) bottomMaterial:(std (color 120 80 50)) position:60 blend:20
fn m_toplocal = TopBottom topMaterial:(std (color 230 230 235)) bottomMaterial:(std (color 120 80 50)) position:50 blend:0 coordinates:1
fn m_comp = (local m = compositematerial(); m.materialList[1] = std (color 200 60 40); m.materialList[2] = std (color 40 90 200); m.amount[1] = 50; m)
fn m_shellac = Shellac shellacMtl1:(std (color 90 40 30)) shellacMtl2:(StandardMaterial diffuse:black specularLevel:100 glossiness:60) shellacColorBlend:60
fn m_matte = MatteShadow()
fn m_matteobj = MatteShadow receiveShadows:false
fn m_arch = Architectural diffuse:(color 190 120 60)
fn m_archglass = (local m = Architectural diffuse:(color 220 240 230); m.transparency = 90; m.shininess = 100; m.ior = 1.5; m)
fn m_archmetal = (local m = Architectural diffuse:(color 200 170 90); m.shininess = 80; m.ior = 25; m)
fn m_ray = (local m = RaytraceMaterial(); m.diffuse = color 60 120 190; m)
fn m_raymirror = (local m = RaytraceMaterial(); m.diffuse = color 20 20 20; m.reflect = color 180 180 180; m)
fn m_rayglass = (local m = RaytraceMaterial(); m.diffuse = black; m.transparecy = color 230 240 235; m.index_of_refraction = 1.5; m)
fn m_ad = (local m = ad(); m)
fn m_adgloss = (local m = ad(); m.diff_color = color 190 50 40; m.refl_weight = 0.6; m.refl_gloss = 0.5; m)
fn m_admetal = (local m = ad(); m.diff_color = color 220 170 80; m.refl_weight = 0.9; m.refl_gloss = 0.8; m.refl_metal = true; m)
fn m_adglass = (local m = ad(); m.diff_weight = 0.0; m.refl_weight = 1.0; m.refr_weight = 1.0; m.refr_ior = 1.5; m)
fn m_adfrost = (local m = ad(); m.diff_weight = 0.0; m.refl_weight = 1.0; m.refr_weight = 1.0; m.refr_ior = 1.5; m.refr_gloss = 0.4; m.refl_gloss = 0.4; m)
fn m_adtrans = (local m = ad(); m.diff_color = color 200 190 120; m.refl_weight = 0.0; m.refr_weight = 0.7; m.refr_trans_on = true; m.refr_transc = color 180 200 80; m.refr_transw = 0.8; m)
fn m_adglow = (local m = ad(); m.self_illum_on = true; m.self_illum_int_mode = false; m)
fn m_matte2 = MatteShadow opaqueAlpha:false
fn m_am d w g = (local m = ad(); m.diff_color = d; m.refl_weight = w; m.refl_gloss = g; m.refl_metal = true; m)
fn m_admetal2 = m_am (color 128 128 128) 0.9 1.0
fn m_admetal3 = m_am (color 220 170 80) 0.4 1.0
fn m_admetal4 = m_am (color 255 255 255) 0.9 1.0
fn m_ar s i = (local m = Architectural diffuse:(color 200 170 90); m.shininess = s; m.ior = i; m)
fn m_ar100 = m_ar 100 25
fn m_ar50 = m_ar 50 25
fn m_ar0 = m_ar 0 25
fn m_ar100b = m_ar 100 1.5
fn m_ar50b = m_ar 50 1.5
-- the last 3.0 features: round corners, ambient occlusion, distance falloff, maps, ink, skin, car paint
fn m_adround = (local m = ad(); m.refl_weight = 0.6; m.refl_gloss = 0.5; m.opts_round_corners_on = true; m.opts_round_corners_radius = 5.0; m)
fn m_adround2 = (local m = m_adround(); m.opts_round_corners_radius = 2.0; m.opts_round_corners_any_mtl = true; m)
fn m_adsharp = (local m = ad(); m.refl_weight = 0.6; m.refl_gloss = 0.5; m)
fn m_adao = (local m = ad(); m.refl_weight = 0.0; m.opts_ao_on = true; m.opts_ao_distance = 30.0; m.opts_ao_samples = 64; m.opts_ao_dark = black; m)
fn m_adnoao = (local m = ad(); m.refl_weight = 0.0; m)
fn m_adaoamb = (local m = m_adao(); m.opts_ao_ambient = color 60 60 60; m)
fn m_adaocol = (local m = m_adao(); m.opts_ao_dark = color 200 60 0; m)
fn m_adrefall = (local m = ad(); m.diff_color = color 40 40 40; m.refl_weight = 1.0; m.refl_func_low = 0.8; m.refl_falloff_on = true; m.refl_falloff_dist = 40.0; m)
fn m_adrefallc = (local m = m_adrefall(); m.refl_falloff_color_on = true; m.refl_falloff_color = color 220 60 40; m)
fn m_adrffall = (local m = m_adglass(); m.refr_falloff_on = true; m.refr_falloff_dist = 40.0; m)
fn m_adrffallc = (local m = m_adrffall(); m.refr_falloff_color_on = true; m.refr_falloff_color = color 40 160 90; m)
fn m_adrough = (local m = ad(); m.refl_weight = 0.0; m.diff_rough = 1.0; m)
fn m_adaniso = (local m = ad(); m.diff_color = color 128 128 128; m.refl_weight = 0.9; m.refl_gloss = 0.5; m.refl_metal = true; m.anisotropy = 0.2; m)
fn mapck = (local c = checker(); c.coords.U_Tiling = 6; c.coords.V_Tiling = 4; c)
fn m_admaprough = (local m = m_adsharp(); m.refl_gloss_map = mapck(); m)
fn m_admaprefl = (local m = m_adsharp(); m.refl_color_map = mapck(); m)
fn m_admaptrans = (local m = m_adtrans(); m.refr_transc_map = mapck(); m)
fn m_admapadd = (local m = ad(); m.add_color_map = mapck(); m)
fn m_adself = (local m = m_adglow(); m.self_illum_map = mapck(); m)
fn m_ink = InkNPaint()
fn m_ink4 = (local m = InkNPaint(); m.paint_levels = 4; m.spec_on = true; m)
fn m_inkpaint = (local m = InkNPaint(); m.ink_on = false; m)
fn m_inkvar = (local m = InkNPaint(); m.ink_width_clamp_on = false; m.min_ink_width = 1.0; m.max_ink_width = 8.0; m.ink_auto_vary_on = true; m)
fn m_inkshade = (local m = InkNPaint(); m.shade_amt_on = false; m)
fn m_car = Car_Paint_Material__mi()
fn m_carplain = (local m = m_car(); m.flake_weight = 0.0; m.spec_glazing = false; m)
fn m_cardiff = (local m = m_carplain(); m.reflection_base_weight = 0.0; m.reflection_edge_weight = 0.0; m.spec_weight = 0.0; m.spec_sec_weight = 0.0; m)
fn m_carflake = (local m = m_cardiff(); m.flake_weight = 1.0; m.flake_scale = 1.0; m)
fn m_skin = SSS_Fast_Skin_Material__mi()
fn m_sss = SSS_Fast_Material__mi()
fn m_skinmap = (local m = m_skin(); m.overall_color_shader = mapck(); local n = noise(); n.size = 8.0; m.bump.map = n; m)
fn m_carmap = (local m = m_carplain(); m.base_color_shader = mapck(); m)
fn m_ssspos = SSS_Physical_Material__mi()
for c in #(#("ad_round", m_adround), #("ad_round_any", m_adround2), #("ad_sharp", m_adsharp), #("ad_ao", m_adao), #("ad_noao", m_adnoao), #("ad_ao_amb", m_adaoamb), #("ad_ao_col", m_adaocol),
    #("ad_reflfall", m_adrefall), #("ad_reflfallc", m_adrefallc), #("ad_refrfall", m_adrffall), #("ad_refrfallc", m_adrffallc), #("ad_rough", m_adrough), #("ad_aniso", m_adaniso),
    #("ad_mapgloss", m_admaprough), #("ad_maprefl", m_admaprefl), #("ad_maptransc", m_admaptrans), #("ad_mapadd", m_admapadd), #("ad_mapself", m_adself),
    #("car", m_car), #("car_plain", m_carplain), #("car_diff", m_cardiff), #("car_flake", m_carflake), #("skin", m_skin), #("skin_map", m_skinmap), #("car_map", m_carmap), #("sss_fast", m_sss), #("sss_phys", m_ssspos)) do mrAdd c[1] c[2] mr:true
mrAdd "ink" m_ink; mrAdd "ink_4" m_ink4; mrAdd "ink_off" m_inkpaint; mrAdd "ink_vary" m_inkvar; mrAdd "ink_noshade" m_inkshade
mrAdd "arch_s100_i25" m_ar100; mrAdd "arch_s50_i25" m_ar50; mrAdd "arch_s0_i25" m_ar0; mrAdd "arch_s100" m_ar100b; mrAdd "arch_s50" m_ar50b
mrAdd "ad_metal2" m_admetal2 mr:true; mrAdd "ad_metal3" m_admetal3 mr:true; mrAdd "ad_metal4" m_admetal4 mr:true
mrAdd "blend" m_blend; mrAdd "blend_mask" m_blendmask; mrAdd "blend_curve" m_blendcurve
mrAdd "double" m_double; mrAdd "double_40" m_double50; mrAdd "top" m_top; mrAdd "top_local" m_toplocal
mrAdd "composite" m_comp; mrAdd "shellac" m_shellac; mrAdd "matte" m_matte; mrAdd "matte_noshadow" m_matteobj
mrAdd "arch" m_arch; mrAdd "arch_glass" m_archglass; mrAdd "arch_metal" m_archmetal
mrAdd "ray" m_ray; mrAdd "ray_mirror" m_raymirror; mrAdd "ray_glass" m_rayglass
mrAdd "ad" m_ad mr:true; mrAdd "ad_gloss" m_adgloss mr:true; mrAdd "ad_metal" m_admetal mr:true; mrAdd "ad_glass" m_adglass mr:true
mrAdd "ad_frost" m_adfrost mr:true; mrAdd "ad_translucent" m_adtrans mr:true; mrAdd "ad_glow" m_adglow mr:true
(
    local out = createFile (MROut + "refs.txt")
    for c in MRCases do
    (
        local go = MROnly == undefined
        if not go do for p in MROnly where matchPattern c[1] pattern:p do go = true
        if go do for w in MRWhich do if not (c[3] and w == "scan") and not (not c[3] and w == "mr") do
        try
        (
            resetMaxFile #noPrompt
            local m = c[2]()
            backgroundColor = color 90 120 160; ambientColor = black
            local fl = plane length:600 width:600 lengthsegs:1 widthsegs:1
            local ck = checker(); ck.coords.U_Tiling = 12; ck.coords.V_Tiling = 12; ck.color1 = color 90 90 90; ck.color2 = color 200 200 200
            fl.material = StandardMaterial diffuseMap:ck specularLevel:0
            sphere radius:30 segs:48 pos:[-75, 0, 30] mapcoords:true material:m
            box length:45 width:45 height:55 pos:[0, 0, 0] mapcoords:true material:m
            -- an open half ball: shows the inside
            local o = sphere radius:30 segs:48 hemisphere:0.5 pos:[75, 0, 30] mapcoords:true material:m; addModifier o (edit_mesh()); rotate o (eulerangles 200 0 0)
            if matchPattern c[1] pattern:"ad_round*" or matchPattern c[1] pattern:"ad_sharp" or matchPattern c[1] pattern:"ad_ao*" or matchPattern c[1] pattern:"ad_noao" do box length:30 width:30 height:25 pos:[20, -30, 0] material:m
            if matchPattern c[1] pattern:"matte*" do teapot radius:18 pos:[-20, 80, 0] material:(std (color 200 80 60))
            local li = targetDirectionalLight pos:[-150, -200, 260] target:(targetObject pos:[0, 0, 0]) castShadows:true hotspot:800 falloff:900
            li.shadowGenerator = raytraceShadow()
            local cam = targetCamera pos:[0, -260, 130] fov:45 target:(targetObject pos:[0, 0, 22])
            renderers.current = if w == "scan" then Default_Scanline_Renderer() else if w == "mr" then mental_ray_renderer() else GPU_Render()
            if w == "gpu" do ( GPURender.setOption "antialiasing" 4; GPURender.setOption "denoise" 0; GPURender.setOption "gi" 0; GPURender.setOption "giPaths" 4 )
            if w == "mr" do try ( renderers.current.FinalGatherEnable2 = false ) catch ()
            local f = MROut + c[1] + "_" + w + ".png"
            if doesFileExist f do deleteFile f
            close (render camera:cam outputSize:[400, 240] vfb:false quiet:true outputfile:f)
            format "% % ok\n" c[1] w to:out
        )
        catch ( format "% %: %\n" c[1] w (getCurrentException()) to:out )
    )
    resetMaxFile #noPrompt
    format "done\n" to:out
    close out
)
