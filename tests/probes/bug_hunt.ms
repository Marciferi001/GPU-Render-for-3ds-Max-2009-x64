if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- The long bug hunt (3.0): awkward cases for every feature. Each case builds its own
-- small scene and renders output\bh\<case>.png (<case>_scan.png with Scanline where
-- the two should match). output\bh\bug_hunt.txt gets a line before and after each
-- case, so a crash shows which one it was. Then: python bug_hunt.py
--   global BHOnly = #("smoke*", "geo_nan")   only these cases
global BHOnly, BHCases = #(), BHOut = GR_TESTS + @"output\bh\", BHCam
makeDir BHOut
fn bhLog s = ( local f = openFile (BHOut + "bug_hunt.txt") mode:"a"; format "%\n" s to:f; close f )
fn bhSet n v = ( if not (GPURender.setOption n v) do bhLog ("    option " + n + " not set") )
fn bhStd c = StandardMaterial diffuse:c specularLevel:0
fn bhPbr c metal:0.0 rough:0.5 trans:0.0 = GPUPBRMaterial baseColor:c metallic:metal roughness:rough transmission:trans
fn bhBase =
(
    resetMaxFile #noPrompt
    renderers.current = GPU_Render()
    bhSet "gi" 0; bhSet "antialiasing" 2; bhSet "denoise" 0; bhSet "giBounces" 2; bhSet "giPaths" 4
    backgroundColor = color 60 80 110
    BHCam = targetCamera name:"BHCam" pos:[0, -260, 120] fov:45 target:(targetObject pos:[0, 0, 25])
)
fn bhScene =
(
    bhBase()
    plane name:"BHFloor" length:600 width:600 material:(bhStd (color 180 175 165))
    sphere name:"BHBall" radius:25 segs:32 pos:[-45, 0, 25] material:(bhStd (color 190 60 50))
    box name:"BHBox" length:40 width:40 height:50 pos:[45, 0, 0] material:(bhStd (color 60 110 190))
    omniLight name:"BHLight" pos:[-120, -160, 200] castShadows:true
)
fn bhGi = ( bhSet "gi" 1; bhSet "giPaths" 8; bhSet "antialiasing" 3 )
fn bhGlassBox p = box name:"BHGlass" length:3 width:70 height:80 pos:p material:(bhPbr white rough:0.0 trans:1.0)
fn bhSmoke file: pos:[0, 0, 0] k:1.0 =
(
    local v = box name:(uniqueName "BHSmoke") length:35 width:43 height:90 pos:pos
    v.renderable = false; v.boxMode = true; v.scale = [k, k, k]
    if file == unsupplied do file = GR_TESTS + @"data\smoke_test_0003.grv"
    setUserProp v "gr_volume" ("\"" + file + "\"")
    v
)
fn bhRender nm size cam frame:unsupplied =
(
    local path = BHOut + nm + ".png"
    if doesFileExist path do deleteFile path
    local t0 = timeStamp()
    local b = if cam == undefined then render outputSize:size vfb:false quiet:true outputfile:path
              else render camera:cam outputSize:size vfb:false quiet:true outputfile:path
    if b != undefined do close b
    (timeStamp() - t0) / 1000.0
)
fn bhWarnings =
(
    local f = openFile (sysInfo.tempdir + "gpurender_log.txt")
    if f == undefined do return ok
    while not eof f do
    (
        local l = readLine f, u = toUpper l
        for p in #("*ERROR*", "*FAILED (*", "*NOT SUPPORTED*", "*SKIPPED*", "*IGNORED*", "*USED CPU*", "*MISSING*", "*TOO LARGE*", "*CONTINUING*") \
            where matchPattern u pattern:p do ( bhLog ("    log: " + l); exit )
    )
    close f
)
-- cmp: "scan" also with Scanline; anything else: python compares with that case.
fn bhAdd nm f cmp:"" size:[320, 240] cam:true = append BHCases #(nm, f, cmp, size, cam)
fn bhRun =
(
    local f = createFile (BHOut + "bug_hunt.txt"); close f
    for c in BHCases do
    (
        local ok2 = BHOnly == undefined
        if not ok2 do for p in BHOnly where matchPattern c[1] pattern:p do ok2 = true
        if ok2 do
        (
            bhLog ("> " + c[1] + " | " + c[3])
            try
            (
                BHCam = undefined
                c[2]()
                local t = bhRender c[1] c[4] (if c[5] then BHCam else undefined)
                bhWarnings()
                bhLog ("  " + t as string + " s, Max " + ((sysinfo.getMAXMemoryInfo())[3] / 1048576) as string + " MB")
                if c[3] == "scan" do
                (
                    renderers.current = Default_Scanline_Renderer()
                    bhRender (c[1] + "_scan") c[4] (if c[5] then BHCam else undefined)
                )
            )
            catch (bhLog ("  SCRIPT " + (getCurrentException()) as string))
        )
    )
    resetMaxFile #noPrompt
    bhLog "done"
)

-- 1.0: scenes and geometry ------------------------------------------------
fn c_empty = bhBase()
bhAdd "scene_empty" c_empty
fn c_nolight = ( bhScene(); delete $BHLight )
bhAdd "scene_default_light" c_nolight cmp:"scan"
fn c_onepx = bhScene()
bhAdd "scene_1x1" c_onepx size:[1, 1]
bhAdd "scene_1000x1" c_onepx size:[1000, 1]
bhAdd "scene_ref" c_onepx cmp:"scan"
fn c_scaled k d =
(
    bhScene()
    for o in objects where superClassOf o != undefined and (isKindOf o GeometryClass) do ( scale o [k, k, k]; o.pos = o.pos * k )
    $BHLight.pos *= k; BHCam.pos *= k; BHCam.target.pos *= k
    move (for o in objects where not (isKindOf o targetObject) collect o) d
    move BHCam.target d
)
fn c_tiny = c_scaled 0.001 [0, 0, 0]
fn c_huge = c_scaled 1000.0 [0, 0, 0]
fn c_far = c_scaled 1.0 [100000, 100000, 0]
bhAdd "scene_tiny" c_tiny cmp:"scan"
bhAdd "scene_huge" c_huge cmp:"scan"
bhAdd "scene_far" c_far cmp:"scan"
fn c_degenerate =
(
    bhScene()
    local m = mesh vertices:#([0,0,60], [0,0,60], [0,0,60], [-20,0,60], [20,0,60], [0,0,90], [0,0,60]) \
                   faces:#([1,2,3], [4,5,6], [4,4,5], [1,4,7]) name:"BHBad" material:(bhStd green)
    box name:"BHFlat" length:40 width:40 height:0 pos:[0, -60, 20] material:(bhStd yellow)
    local e = editable_mesh name:"BHNoFaces"
    local z = teapot radius:20 pos:[0, 60, 0]; z.scale = [0, 1, 1]
)
bhAdd "geo_degenerate" c_degenerate cmp:"scan"
fn c_gi_degenerate = ( c_degenerate(); bhGi() )
bhAdd "geo_degenerate_gi" c_gi_degenerate
fn c_normals = ( bhScene(); addModifier $BHBox (NormalModifier flip:true); $BHBall.scale = [-1, 1, 1]; $BHBox.material.twoSided = false )
bhAdd "geo_flipped" c_normals cmp:"scan"
fn c_nouv = ( bhScene(); $BHBox.mapcoords = false; $BHBox.material.diffuseMap = Checker(); $BHBall.material.bumpMap = Bitmaptexture filename:(GR_TESTS + @"data\cc0\brick01.jpg"); $BHBall.mapcoords = false )
bhAdd "geo_no_uv" c_nouv

-- Standard material -------------------------------------------------------
fn c_shaders =
(
    bhBase(); BHCam.pos = [0, -330, 150]
    plane length:600 width:600 material:(bhStd (color 180 175 165))
    omniLight pos:[-120, -160, 200] castShadows:true
    for i = 0 to 7 do
    (
        local m = StandardMaterial diffuse:(color 190 90 60) shaderType:(i) glossiness:40
        try (m.specularLevel = 80) catch ()
        teapot radius:18 segs:8 pos:[-90 + (mod i 4) * 60, 40 - (i / 4) * 80, 0] material:m
    )
)
bhAdd "std_shaders" c_shaders cmp:"scan"
fn c_stdopts =
(
    bhBase()
    plane length:600 width:600 material:(bhStd (color 180 175 165))
    omniLight pos:[-120, -160, 200] castShadows:true
    local k = 0
    for p in #(#("wire", true), #("faceted", true), #("opacity", 40), #("opacityFallOff", 100), #("twoSided", true), #("selfIllumAmount", 60)) do
    (
        local m = StandardMaterial diffuse:(color 60 130 190) specularLevel:40
        setProperty m p[1] p[2]
        sphere radius:20 segs:16 pos:[-60 + (mod k 3) * 60, 40 - (k / 3) * 80, 20] material:m; k += 1
    )
)
bhAdd "std_options" c_stdopts cmp:"scan"
fn c_multi =
(
    bhScene()
    local mm = MultiMaterial numsubs:3
    mm.materialList[1] = bhStd red; mm.materialList[2] = undefined
    local inner = MultiMaterial numsubs:2; inner.materialList[1] = bhStd green; inner.materialList[2] = bhStd blue
    mm.materialList[3] = inner
    $BHBox.material = mm
    local m2 = MultiMaterial numsubs:2; m2.materialList[1] = bhStd yellow; m2.mapEnabled[1] = false
    $BHBall.material = m2
)
bhAdd "multi_odd" c_multi cmp:"scan"

-- Bitmaps -----------------------------------------------------------------
fn c_bitmaps =
(
    bhBase(); BHCam.pos = [0, -20, 330]; BHCam.target.pos = [0, 0, 0]
    local d = BHOut, k = 0
    local one = bitmap 1 1 color:(color 250 120 20) filename:(d + "in_1x1.png"); save one; close one
    local lng = bitmap 700 3 filename:(d + "in_long.png")
    for y = 0 to 2 do setPixels lng [0, y] (for x = 0 to 699 collect (color (x * 255 / 700) (y * 100) 128))
    save lng; close lng
    local file = GR_TESTS + @"data\cc0\brick01.jpg"
    for q in #("missing", "one", "long", "tile", "crop", "ch2", "rot", "mono") do
    (
        local path = file
        if q == "missing" do path = d + "not_there.png"
        if q == "one" do path = d + "in_1x1.png"
        if q == "long" do path = d + "in_long.png"
        local b = Bitmaptexture filename:path
        if q == "tile" do ( b.coords.U_Tiling = 3.0; b.coords.V_Mirror = true; b.coords.V_Tiling = 2.0; b.coords.U_Offset = 0.3 )
        if q == "crop" do ( b.clipu = 0.25; b.clipv = 0.25; b.clipw = 0.3; b.cliph = 0.3; b.apply = true )
        if q == "ch2" do b.coords.mapChannel = 2
        if q == "rot" do ( b.coords.W_Angle = 30; b.coords.U_Tile = false; b.coords.V_Tile = false; b.coords.U_Tiling = 1.5; b.coords.V_Tiling = 1.5 )
        if q == "mono" do b.monoOutput = 1
        local m = bhStd (color 90 90 90); m.diffuseMap = b; m.selfIllumAmount = 100
        plane length:60 width:60 pos:[-105 + (mod k 4) * 70, 35 - (k / 4) * 70, 0] material:m
        k += 1
    )
)
bhAdd "bitmaps" c_bitmaps cmp:"scan"

-- Lights ------------------------------------------------------------------
fn c_lightopt prop val = ( bhScene(); setProperty $BHLight prop val )
fn c_l1 = c_lightopt #on false
fn c_l2 = ( c_lightopt #multiplier -0.5; omniLight pos:[150, -150, 150] )
fn c_l3 = c_lightopt #affectDiffuse false
fn c_l4 = c_lightopt #ambientOnly true
fn c_l5 = ( c_lightopt #shadowColor (color 200 0 0); $BHLight.shadowMultiplier = 0.6 )
fn c_l6 = ( bhScene(); $BHLight.excludeList = #($BHBall) )
fn c_l7 = ( bhScene(); $BHLight.includeList = #($BHBox) )
fn c_l8 = ( bhScene(); delete $BHLight; local s = targetSpot pos:[0, -100, 250] target:(targetObject pos:[0, 0, 0]) hotspot:30 falloff:40 castShadows:true; s.projector = true; s.projectorMap = Checker() )
fn c_l9 = ( bhScene(); $BHLight.pos = [-45, 0, 25] )                          -- inside the ball
fn c_l10 = ( bhScene(); $BHLight.useFarAtten = true; $BHLight.farAttenStart = 100; $BHLight.farAttenEnd = 100 )
bhAdd "light_off" c_l1 cmp:"scan"
bhAdd "light_negative" c_l2 cmp:"scan"
bhAdd "light_no_diffuse" c_l3 cmp:"scan"
bhAdd "light_ambient_only" c_l4 cmp:"scan"
bhAdd "light_shadow_colour" c_l5 cmp:"scan"
bhAdd "light_exclude" c_l6 cmp:"scan"
bhAdd "light_include" c_l7 cmp:"scan"
bhAdd "light_projector" c_l8 cmp:"scan"
bhAdd "light_inside" c_l9 cmp:"scan"
bhAdd "light_atten_equal" c_l10 cmp:"scan"

-- Cameras -----------------------------------------------------------------
fn c_ortho = ( bhScene(); BHCam.orthoProjection = true; bhLog ("    target distance " + BHCam.targetDistance as string + ", fov " + BHCam.fov as string + ", real " + (distance BHCam BHCam.target) as string) )
fn c_ortho2 = ( bhScene(); BHCam.orthoProjection = true; BHCam.targetDistance = 400 )
fn c_ortho3 = ( bhScene(); delete $BHCam; BHCam = freeCamera pos:[0, -260, 60] fov:45 targetDistance:300 rotation:(eulerAngles 90 0 0); BHCam.orthoProjection = true )
fn c_clip = ( bhScene(); BHCam.clipManually = true; BHCam.nearclip = 265; BHCam.farclip = 330 )
fn c_wide = ( bhScene(); BHCam.fov = 170 )
fn c_narrow = ( bhScene(); BHCam.fov = 0.5 )
fn c_inside = ( bhScene(); BHCam.pos = [-45, -1, 25] )
fn c_view = ( bhScene(); viewport.activeViewport = 4; viewport.setType #view_iso_user )
fn c_topview = ( bhScene(); viewport.activeViewport = 1; viewport.setType #view_top )
bhAdd "cam_ortho" c_ortho cmp:"scan"
bhAdd "cam_ortho_400" c_ortho2 cmp:"scan"
bhAdd "cam_ortho_free" c_ortho3 cmp:"scan"
bhAdd "cam_clip" c_clip cmp:"scan"
bhAdd "cam_wide" c_wide cmp:"scan"
bhAdd "cam_narrow" c_narrow cmp:"scan"
bhAdd "cam_inside" c_inside cmp:"scan"
bhAdd "cam_isoview" c_view cam:false cmp:"scan"
bhAdd "cam_topview" c_topview cam:false cmp:"scan"

-- Reflection, GI, sky -----------------------------------------------------
fn c_mirrors d =
(
    bhScene(); bhSet "maxDepth" d
    local m = bhPbr (color 240 240 240) metal:1.0 rough:0.0
    box length:300 width:2 height:100 pos:[-90, 0, 0] material:m
    box length:300 width:2 height:100 pos:[90, 0, 0] material:m
)
fn c_m0 = c_mirrors 0
fn c_m50 = c_mirrors 50
bhAdd "mirrors_depth0" c_m0
bhAdd "mirrors_depth50" c_m50
fn c_furnace =
(
    -- White furnace: white things in an even white sky must disappear.
    bhBase(); bhGi(); bhSet "giBounces" 20; bhSet "giPaths" 32
    backgroundColor = color 128 128 128; ambientColor = black
    local e = VertexColor(); environmentMap = Output map1:undefined; environmentMap = Gradient color1:(color 128 128 128) color2:(color 128 128 128) color3:(color 128 128 128)
    environmentMap.coordinates.mappingType = 1; environmentMap.coordinates.mapping = 0
    omniLight enabled:false pos:[0, 0, 500]                               -- no default light
    sphere radius:35 segs:48 pos:[-50, 0, 35] material:(bhPbr white rough:1.0)
    sphere radius:35 segs:48 pos:[50, 0, 35] material:(bhPbr white metal:1.0 rough:0.5)
)
bhAdd "gi_furnace" c_furnace
fn c_closed = ( bhBase(); bhGi(); backgroundColor = white; local b = box length:200 width:200 height:120 material:(bhStd white); addModifier b (NormalModifier flip:true); BHCam.pos = [0, -90, 60]; BHCam.target.pos = [0, 90, 40]; b.material.twoSided = true; Skylight pos:[0, 0, 300] )
bhAdd "gi_closed_room" c_closed
fn c_b0 = ( bhScene(); bhGi(); bhSet "giBounces" 0 )
fn c_b20 = ( bhScene(); bhGi(); bhSet "giBounces" 20 )
bhAdd "gi_bounces0" c_b0
bhAdd "gi_bounces20" c_b20

-- Settings: every option at both ends -------------------------------------
bhBase()
global BHOptNames = filterString (GPURender.optionNames() as string) " ,;#()\"\n"
global BHOpt, BHOptVal
fn c_opt = ( bhScene(); if BHOpt == "giPaths" or BHOpt == "giBounces" or BHOpt == "giMaxBounces" do bhSet "gi" 1; bhSet BHOpt BHOptVal; bhLog ("    " + BHOpt + " = " + (GPURender.getOption BHOpt) as string) )

-- 2.0 ---------------------------------------------------------------------
fn c_water = ( bhScene(); bhSet "gi" 1; local w = box length:300 width:300 height:200 pos:[0, -150, -10] material:(bhPbr (color 200 230 255) rough:0.0 trans:1.0); w.material.absorptionDistance = 100; w.material.absorptionColor = color 60 140 200 )
bhAdd "absorb_camera_inside" c_water
fn c_dof f d = ( bhScene(); bhSet "dof" 1; bhSet "fStop" f; BHCam.target.pos = BHCam.pos + d )
fn c_dof1 = c_dof 0.1 [0, 200, -80]
fn c_dof2 = c_dof 2.8 [0, 0.001, 0]
fn c_dof3 = ( c_dof 2.8 [0, 200, -80]; BHCam.orthoProjection = true )
bhAdd "dof_f01" c_dof1
bhAdd "dof_target0" c_dof2
bhAdd "dof_ortho" c_dof3
fn c_inst =
(
    bhScene()
    local s = teapot radius:6 segs:4 pos:[0, -60, 0] material:(bhStd green)
    for i = 1 to 200 do ( local o = instance s; o.pos = [-100 + 10 * (mod i 20), -80 + 8 * (i / 20), 0]; o.scale = [(if mod i 2 == 0 then -1 else 1), 1, 0.3 + (mod i 5) * 0.4]; if mod i 3 == 0 do o.material = bhStd red; if mod i 7 == 0 do hide o )
)
bhAdd "instances_mixed" c_inst cmp:"scan"
fn c_elements =
(
    bhScene(); bhGi(); bhSmoke pos:[0, 60, 0]; bhGlassBox [0, -60, 0]
    local re = maxOps.GetCurRenderElementMgr(); re.removeAllRenderElements()
    re.setElementsActive true
    for e in #(diffuseRenderElement, specularRenderElement, reflectionRenderElement, refractionRenderElement, emissionRenderElement, backgroundRenderElement, ZRenderElement, alphaRenderElement, objectIdRenderElement) do
    (
        local x = e(); re.addRenderElement x
        local i = re.numRenderElements() - 1
        re.setRenderElementFilename i (BHOut + "elem_" + (classOf x) as string + ".png")
    )
)
bhAdd "elements_smoke_glass" c_elements
fn c_mblur kind =
(
    bhScene(); bhSet "gi" 1; bhSet "motionBlur" 1
    with animate on
    (
        at time 10
        (
            if kind == "spin" do rotate $BHBox (angleaxis 3600 [0, 0, 1])
            if kind == "move" do move $BHBall [0, 0, 60]
            if kind == "topo" do $BHBall.segs = 60
        )
    )
    if kind == "smoke" do bhSmoke pos:[0, 40, 0]
    sliderTime = 5f
)
fn c_mb1 = c_mblur "spin"
fn c_mb2 = c_mblur "topo"
fn c_mb3 = ( c_mblur "move"; sliderTime = 0f )
fn c_mb4 = ( c_mblur "smoke"; with animate on at time 10 move $BHBall [0, 0, 60] )
bhAdd "mblur_spin" c_mb1
bhAdd "mblur_facecount" c_mb2
bhAdd "mblur_frame0" c_mb3
bhAdd "mblur_smoke" c_mb4
fn c_atmos =
(
    bhScene()
    addAtmospheric (Fog Fog_Type:0)
    local g = SphereGizmo radius:60 pos:[0, 0, 30], g2 = CylGizmo radius:15 height:60 pos:[80, 30, 0]
    local vf = Volume_Fog density:20; appendGizmo vf g; addAtmospheric vf
    local fe = Fire_Effect(); appendGizmo fe g2; addAtmospheric fe
    addAtmospheric (Volume_Fog density:5)
    BHCam.nearRange = 0; BHCam.farRange = 600
)
bhAdd "atmos_together" c_atmos cmp:"scan"
fn c_atmos2 = ( c_atmos(); BHCam.pos = [0, -20, 30]; BHCam.target.pos = [0, 100, 30] )
bhAdd "atmos_inside" c_atmos2 cmp:"scan"
fn c_atmos3 = ( c_atmos(); bhSmoke pos:[0, 20, 0]; bhGi() )
bhAdd "atmos_smoke" c_atmos3
fn c_lights n =
(
    bhScene(); delete $BHLight
    for i = 1 to n do
    (
        local a = 360.0 * i / n
        omniLight pos:[250 * cos a, 250 * sin a, 220] multiplier:(4.0 / n) castShadows:true
    )
)
fn c_n15 = c_lights 15
fn c_n17 = c_lights 17
fn c_n511 = c_lights 511
fn c_n513 = ( c_lights 513; bhSet "antialiasing" 6 )
bhAdd "lights_15" c_n15
bhAdd "lights_17" c_n17 cmp:"lights_15"
bhAdd "lights_511" c_n511 cmp:"lights_15"
bhAdd "lights_513" c_n513 cmp:"lights_15"
fn c_caus = ( bhScene(); bhSet "caustics" 1 )
bhAdd "caustics_no_glass" c_caus cmp:"scene_ref"
fn c_night =
(
    bhBase(); plane length:600 width:600 material:(bhStd white); sphere radius:25 segs:32 pos:[0, 0, 25] material:(bhStd white)
    for c in light.classes where matchPattern (c as string) pattern:"mr*" do bhLog ("    class " + c as string)
    local s = (execute "mr_Sun") pos:[0, 0, -300]; (execute "mr_Sky") pos:[0, 0, 0]
    environmentMap = mr_Physical_Sky(); bhGi()
)
bhAdd "mrsky_night" c_night

-- 2.1 ---------------------------------------------------------------------
fn c_fx = ( bhScene(); for o in #(#("bloom", 0.5), #("glare", 0.5), #("chromaticAberration", 0.05), #("lensDistortion", -0.5), #("filmGrain", 1.0), #("filmic", 1)) do bhSet o[1] o[2] )
bhAdd "fx_all" c_fx
bhAdd "fx_1x1" c_fx size:[1, 1]
bhAdd "fx_8x500" c_fx size:[8, 500]
fn c_pbrall k =
(
    bhScene(); bhGi(); bhSet "giMaxBounces" 12
    local m = bhPbr (color 220 160 120) rough:0.3 trans:0.3
    m.sheen = 1.0; m.clearcoat = 1.0; m.sssRadius = 5.0 * k; m.dispersion = 0.05; m.anisotropy = 0.9; m.translucency = 0.5
    $BHBall.material = m
    $BHBox.material = copy m
)
fn c_pbr1 = c_pbrall 1.0
fn c_pbr2 = c_pbrall 0.00001
fn c_pbr3 = c_pbrall 100000.0
bhAdd "pbr_everything" c_pbr1
bhAdd "pbr_sss_tiny" c_pbr2
bhAdd "pbr_sss_huge" c_pbr3
fn c_clouds a b c = ( bhScene(); bhSet "cloudCover" a; bhSet "cloudBase" b; bhSet "cloudTop" c; BHCam.target.pos = [0, 0, 160] )
fn c_cl1 = c_clouds 1.0 1200 3000
fn c_cl2 = c_clouds 0.4 3000 1200
fn c_cl3 = ( c_clouds 0.4 1200 3000; delete $BHLight )
fn c_cl4 = ( c_clouds 0.4 1200 3000; directionalLight pos:[-100, -100, 200] rotation:(eulerAngles 35 -30 0) castShadows:true; local m1 = units.decodeValue "1m"; BHCam.pos = [0, 0, 2000 * m1]; BHCam.target.pos = [0, 100 * m1, 1990 * m1] )
fn c_cl5 = ( c_clouds 0.4 1200 3000; BHCam.orthoProjection = true )
bhAdd "clouds_full" c_cl1
bhAdd "clouds_upside_down" c_cl2
bhAdd "clouds_no_sun" c_cl3
bhAdd "clouds_inside" c_cl4
bhAdd "clouds_ortho" c_cl5
fn c_haze = ( bhScene(); bhGi(); bhSet "mediumDensity" 0.003; bhSmoke pos:[0, 30, 0]; bhGlassBox [0, -50, 0] )
bhAdd "haze_smoke_glass" c_haze

-- 3.0 ---------------------------------------------------------------------
fn c_sm = ( bhScene(); bhGi(); bhSmoke pos:[0, 20, 0] )
bhAdd "smoke_ref" c_sm
fn c_smcpu = ( c_sm(); bhSet "renderOnCPU" 1 )
bhAdd "smoke_cpu" c_smcpu cmp:"smoke_ref"
fn c_smglass = ( c_sm(); bhGlassBox [0, -40, 0] )
fn c_smglasscpu = ( c_smglass(); bhSet "renderOnCPU" 1 )
bhAdd "smoke_behind_glass" c_smglass
bhAdd "smoke_behind_glass_cpu" c_smglasscpu cmp:"smoke_behind_glass"
fn c_smmirror = ( c_sm(); box length:2 width:200 height:120 pos:[0, 80, 0] material:(bhPbr white metal:1.0 rough:0.0) )
bhAdd "smoke_mirror" c_smmirror
fn c_smdof = ( c_sm(); bhSet "dof" 1; bhSet "fStop" 0.3 )
bhAdd "smoke_dof" c_smdof
fn c_smin = ( c_sm(); BHCam.pos = [0, 20, 40]; BHCam.target.pos = [0, 100, 40] )
bhAdd "smoke_camera_inside" c_smin
fn c_smtwo = ( c_sm(); bhSmoke pos:[8, 24, 0]; bhSmoke pos:[-8, 14, 10] k:0.7 )
bhAdd "smoke_overlap" c_smtwo
fn c_smdn = ( c_sm(); bhSet "denoise" 1 )
bhAdd "smoke_denoised" c_smdn cmp:"smoke_ref"
fn c_smnogi = ( bhScene(); bhSmoke pos:[0, 20, 0] )
bhAdd "smoke_no_gi" c_smnogi
fn c_smortho = ( c_sm(); BHCam.orthoProjection = true )
bhAdd "smoke_ortho" c_smortho
fn c_smbad f = ( bhScene(); bhSmoke file:(BHOut + f) )
fn c_bad1 = c_smbad "bad_cut.grv"
fn c_bad2 = c_smbad "bad_huge.grv"
fn c_bad3 = c_smbad "bad_empty.grv"
fn c_bad4 = c_smbad "bad_nan.grv"
fn c_bad5 = c_smbad "not_there_####.grv"
fn c_bad6 = c_smbad "bad_text.grv"
fn c_bad7 = c_smbad "bad_zero.grv"
bhAdd "smokefile_cut" c_bad1 cmp:"scene_ref"
bhAdd "smokefile_huge" c_bad2 cmp:"scene_ref"
bhAdd "smokefile_empty" c_bad3 cmp:"scene_ref"
bhAdd "smokefile_nan" c_bad4 cmp:"scene_ref"
bhAdd "smokefile_missing" c_bad5 cmp:"scene_ref"
bhAdd "smokefile_text" c_bad6 cmp:"scene_ref"
bhAdd "smokefile_zero" c_bad7 cmp:"scene_ref"
fn c_smflat = ( bhScene(); bhGi(); local v = bhSmoke pos:[0, 20, 0]; v.scale = [1, 1, 0] )
bhAdd "smoke_scale0" c_smflat
fn c_nopart = ( bhScene(); local p = SuperSpray Emitter_Start:50 Emitter_Stop:60; setUserProp p "gr_smoke" 1 )
bhAdd "smoke_no_particles" c_nopart cmp:"scene_ref"
fn c_partzero = ( bhScene(); local p = SuperSpray Emitter_Start:0 Emitter_Stop:60; setUserProp p "gr_smoke" 1; setUserProp p "gr_radius" 0; setUserProp p "gr_voxel" 0.0001; sliderTime = 20f )
bhAdd "smoke_radius0" c_partzero
fn c_glass k = ( bhScene(); $BHBall.material = bhPbr white rough:0.0 trans:1.0; local g = bhPbr white rough:0.0 trans:1.0; g.absorptionColor = color 220 40 40; g.absorptionDistance = 20; $BHBox.material = g; bhSet "caustics" k )
fn c_gl1 = c_glass 0
fn c_gl2 = c_glass 1
fn c_gl3 = ( c_glass 0; bhSet "renderOnCPU" 1 )
bhAdd "glass_shadow" c_gl1
bhAdd "glass_caustics" c_gl2
bhAdd "glass_shadow_cpu" c_gl3 cmp:"glass_shadow"
fn c_cloudcpu = ( c_cl2(); bhSet "cloudBase" 1200; bhSet "cloudTop" 3000 )
fn c_cloudcpu2 = ( c_cloudcpu(); bhSet "renderOnCPU" 1 )
bhAdd "clouds_gpu" c_cloudcpu
bhAdd "clouds_cpu" c_cloudcpu2 cmp:"clouds_gpu"
fn c_treecpu = ( c_lights 600; bhSet "antialiasing" 4 )
fn c_treecpu2 = ( c_treecpu(); bhSet "renderOnCPU" 1 )
bhAdd "lighttree_gpu" c_treecpu
bhAdd "lighttree_cpu" c_treecpu2 cmp:"lighttree_gpu"

-- 3.0's second half: outlines, fire as light, elements, light mixer, moving lights.
fn c_ink = ( bhScene(); bhSet "outlines" 1; bhSet "outlineWidth" 2 )
fn c_inksil = ( c_ink(); bhSet "outlineAngle" 180; bhSet "outlineColor" 0x802000; bhSet "gi" 1 )
bhAdd "new_ink" c_ink
bhAdd "new_ink_silhouette" c_inksil
fn c_fire k = ( bhScene(); bhSet "antialiasing" 3; delete $BHLight; omniLight pos:[0, 0, 900] multiplier:0.05; local v = bhSmoke pos:[0, 0, 0]; setUserProp v "gr_fire" 3.0; bhSet "fireLight" k )
fn c_fire0 = c_fire 0
fn c_fire1 = c_fire 1
fn c_firegi = ( c_fire 1; bhGi() )
fn c_firegi0 = ( c_fire 0; bhGi(); bhSet "giPaths" 32 )
bhAdd "new_fire_off" c_fire0
bhAdd "new_fire_on" c_fire1
bhAdd "new_fire_gi" c_firegi cmp:"new_fire_gi_unlit"
bhAdd "new_fire_gi_unlit" c_firegi0          -- found by chance only: same light, more noise
fn c_movelight = ( bhScene(); bhSet "motionBlur" 1; bhSet "shutter" 1.0; bhSet "giPaths" 16; animate on ( at time 0 $BHLight.pos = [-160, -160, 120]; at time 10 $BHLight.pos = [560, -160, 120] ); sliderTime = 1 )
bhAdd "new_moving_light" c_movelight
fn c_shvel =
(
    bhScene(); bhSet "gi" 1
    animate on ( at time 10 $BHBall.pos = [-45, 0, 125] ); sliderTime = 5
    local re = maxOps.GetCurRenderElementMgr(); re.removeAllRenderElements(); re.setElementsActive true
    for e in #(ShadowRenderElement, MotionRenderElement) do
    (
        local x = e(); re.addRenderElement x
        if e == MotionRenderElement do try (x.velocityOn = true) catch ()
        re.setRenderElementFilename (re.numRenderElements() - 1) (BHOut + "elem3_" + (classOf x) as string + ".png")
    )
)
bhAdd "new_elements" c_shvel
fn c_mix =
(
    bhScene(); local re = maxOps.GetCurRenderElementMgr(); re.removeAllRenderElements()
    omniLight name:"BHRed" pos:[160, -120, 90] rgb:(color 255 80 40) multiplier:0.8 castShadows:true
    bhSet "gi" 1; bhSet "lightMixer" 1; bhSet "antialiasing" 4; bhSet "giPaths" 16
)
fn c_mixoff = ( c_mix(); bhSet "lightMixer" 0; $BHLight.multiplier = 0.25; $BHRed.multiplier = 1.6 )
bhAdd "new_mix_ref" c_mixoff
bhAdd "new_mix" c_mix
fn bhMixTest =
(
    -- The kept images, mixed to the brightnesses of new_mix_ref.
    c_mix(); render camera:BHCam outputSize:[320, 240] vfb:false quiet:true
    bhLog ("    mixer: " + (substituteString (GPURender.lightMixNames()) "\n" ", "))
    GPURender.setLightMix 1 0.25; GPURender.setLightMix 2 2.0
    local v = getViewTM()
    viewport.setCamera BHCam
    local f = BHOut + "new_mix_again.png"
    if doesFileExist f do deleteFile f
    bhLog ("    remix " + (GPURender.remix()) as string)
    local b = getLastRenderedImage()
    if b != undefined do ( local c = bitmap b.width b.height; copy b c; c.filename = f; save c; close c )
    bhLog ("    into the lights: " + (GPURender.mixToLights()) as string + ", now " + $BHLight.multiplier as string + ", " + $BHRed.multiplier as string)
)
fn c_inclempty = ( bhScene(); $BHLight.includeList = #(); $BHLight.inclExclType = 3 )
bhAdd "light_include_empty" c_inclempty cmp:"scan"
fn c_wire2 = ( bhScene(); for o in #($BHBall, $BHBox) do ( o.material.wire = true; o.material.wireSize = 2 ); $BHBox.material.twoSided = true )
fn c_wire3 = ( c_wire2(); for o in #($BHBall, $BHBox) do ( o.material.wireUnits = 1; o.material.wireSize = 3 ) )
bhAdd "mtl_wire" c_wire2 cmp:"scan"
bhAdd "mtl_wire_units" c_wire3 cmp:"scan"
fn c_fall t = ( bhScene(); for o in #($BHBall, $BHBox) do ( o.material.opacityFallOffType = t; o.material.opacityFallOff = 80 ) )
fn c_fall0 = c_fall 0
fn c_fall1 = c_fall 1
bhAdd "mtl_falloff_in" c_fall0 cmp:"scan"
bhAdd "mtl_falloff_out" c_fall1 cmp:"scan"
fn c_facet = ( bhScene(); $BHBall.material.faceted = true; $BHBox.material.faceMap = true; local c = checker(); $BHBox.material.diffuseMap = c )
bhAdd "mtl_faceted_facemap" c_facet cmp:"scan"
fn c_oneside = ( bhScene(); delete $BHBall; local h = sphere name:"BHBall" radius:30 hemisphere:0.5 pos:[-45, 0, 30] material:(bhStd (color 190 60 50)); convertToMesh h; meshop.deleteFaces h (for i = 1 to h.numfaces where (getFaceNormal h i).z < -0.99 collect i); rotate h (eulerangles 150 0 0) )
fn c_twoside = ( c_oneside(); $BHBall.material.twoSided = true )
bhAdd "mtl_oneside" c_oneside cmp:"scan"
bhAdd "mtl_twoside" c_twoside cmp:"scan"
fn c_crop m = ( bhScene(); local b = bitmaptexture filename:(GR_TESTS + @"data\cc0\" + (filenameFromPath (getFiles (GR_TESTS + @"data\cc0\*.jpg"))[1])); b.apply = true; b.clipu = 0.2; b.clipv = 0.1; b.clipw = 0.5; b.cliph = 0.3; b.cropPlace = m; $BHFloor.material.diffuseMap = b; $BHBox.material.diffuseMap = b )
fn c_crop0 = c_crop 0
fn c_crop1 = c_crop 1
bhAdd "map_crop" c_crop0 cmp:"scan"
bhAdd "map_place" c_crop1 cmp:"scan"

-- Files for the broken-smoke cases.
(
    local src = GR_TESTS + @"data\smoke_test_0003.grv"
    fn wr nm f = ( local b = fopen (BHOut + nm) "wb"; f b; fclose b )
    fn head b nx ny nz hi = ( for c in #(71, 82, 86, 49) do writeByte b c; writeLong b nx; writeLong b ny; writeLong b nz; for v in #(-0.2, -0.2, 0.0) do writeFloat b v; for v in #(hi, 0.2, 1.0) do writeFloat b v )
    fn f1 b = ( head b 40 40 80 0.2; for i = 1 to 500 do writeByte b 200 )
    fn f2 b = ( head b 2000000 2000000 2000000 0.2; for i = 1 to 500 do writeByte b 200 )
    fn f3 b = ()
    fn f4 b = ( head b 4 4 4 (sqrt -1.0); for i = 1 to 128 do writeByte b 200 )
    fn f6 b = ( writeString b "this is not a voxel file, only some text that is long enough to have a header" )
    fn f7 b = ( head b 0 0 0 0.2 )
    wr "bad_cut.grv" f1; wr "bad_huge.grv" f2; wr "bad_empty.grv" f3; wr "bad_nan.grv" f4; wr "bad_text.grv" f6; wr "bad_zero.grv" f7
)
bhRun()
if BHOnly == undefined or findItem BHOnly "new_mix*" > 0 or findItem BHOnly "new_*" > 0 do
    try (bhMixTest()) catch (bhLog ("    mixer test: " + getCurrentException()))
-- Every option at its lowest and highest value, on the normal scene.
if BHOnly == undefined or findItem BHOnly "options" > 0 do
(
    bhLog "OPTIONS"
    for n in BHOptNames where findItem #("wavefront", "workQueue", "renderOnCPU", "timeLimit") n == 0 do for v in #(-1e30, 1e30) do
    (
        BHOpt = n; BHOptVal = v
        bhLog ("> opt_" + n + (if v < 0 then "_lo" else "_hi") + " | ")
        try
        (
            c_opt()
            for big in #(#("antialiasing", 2), #("giPaths", 4), #("areaLightSamples", 4), #("causticPhotons", 1000000)) where v > 0 and big[1] == n do bhLog "    (not rendered: only long)"
            if not (v > 0 and findItem #("antialiasing", "giPaths", "areaLightSamples", "causticPhotons") n > 0) do
                bhLog ("  " + (bhRender ("opt_" + n + (if v < 0 then "_lo" else "_hi")) [160, 120] BHCam) as string + " s")
            bhWarnings()
        )
        catch (bhLog ("  SCRIPT " + (getCurrentException()) as string))
    )
    resetMaxFile #noPrompt
    bhLog "options done"
)
