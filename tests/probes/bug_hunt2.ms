if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- The bug hunt's second round: saving, regions, elements, denoiser, maps in every slot,
-- skies, exposure controls, memory. Uses bug_hunt.ms's functions and folder output\bh;
-- global BH2Only = #("reg_*") picks cases. Then: python bug_hunt.py
global BH2Only
(
    local keep = BHOnly
    global BHOnly = #("none")
    fileIn (GR_TESTS + "probes\\bug_hunt.ms")
)
global BHOnly = BH2Only, BHCases = #()
global BH2Tex = GR_TESTS + @"data\cc0\"

-- One scene with a bit of everything, for "the same picture two ways".
fn b2Scene =
(
    bhScene(); bhSet "gi" 1; bhSet "antialiasing" 2; bhSet "giPaths" 4; bhSet "noiseThreshold" 0
    box length:4 width:60 height:60 pos:[0, -70, 0] material:(bhPbr (color 200 230 220) rough:0.0 trans:1.0)
    teapot radius:12 pos:[0, 60, 0] material:(bhPbr (color 220 180 90) metal:1.0 rough:0.3)
)
fn b2_full = ( b2Scene(); bhSet "dof" 1; bhSet "fStop" 1.4 )
fn b2_buckets = ( b2_full(); bhSet "bucketsAlways" 1 )
fn b2_wave = ( b2_full(); bhSet "wavefront" 1 )
fn b2_queue = ( b2_full(); bhSet "workQueue" 1 )
bhAdd "same_full" b2_full
bhAdd "same_buckets" b2_buckets cmp:"same_full"
bhAdd "same_queue" b2_queue cmp:"same_full"
bhAdd "same_wavefront" b2_wave cmp:"same_full"
-- Saved, reset, loaded; merged; held and fetched.
fn b2_saved =
(
    b2_full(); bhSet "bloom" 0.02; bhSet "outlines" 1
    local f = BHOut + "saved.max"
    saveMaxFile f quiet:true useNewFile:false; resetMaxFile #noPrompt; loadMaxFile f quiet:true
    BHCam = $BHCam
)
fn b2_savedref = ( b2_full(); bhSet "bloom" 0.02; bhSet "outlines" 1 )
fn b2_merge = ( local f = BHOut + "saved.max"; b2_savedref(); delete $BHBox; delete $BHBall; mergeMAXFile f #("BHBox", "BHBall") #select #useMergedMtlDups quiet:true )
fn b2_undo = ( b2_savedref(); undo "x" on ( $BHBall.material = bhPbr red; $BHBall.pos.z += 50; delete $BHBox ); max undo; BHCam = getNodeByName "BHCam" )
fn b2_hold = ( b2_savedref(); holdMaxFile(); resetMaxFile #noPrompt; fetchMaxFile quiet:true; BHCam = $BHCam )
bhAdd "save_ref" b2_savedref
bhAdd "save_loaded" b2_saved cmp:"save_ref"
bhAdd "save_merged" b2_merge cmp:"save_ref"
bhAdd "save_undone" b2_undo cmp:"save_ref"
bhAdd "save_held" b2_hold cmp:"save_ref"
-- Reflections.
fn b2_flat = ( bhScene(); $BHFloor.material.reflectionMap = flatMirror(); $BHFloor.material.reflectionMapAmount = 60; $BHFloor.material.reflectionMap.useEnviroment = true )
fn b2_rr = ( bhScene(); for o in #($BHBall, $BHBox) do ( o.material.reflectionMap = reflectRefract(); o.material.reflectionMapAmount = 50 ) )
fn b2_glassglass = ( bhScene(); $BHBall.material = bhPbr white rough:0.0 trans:1.0; sphere radius:15 segs:32 pos:[-45, 0, 25] material:(bhPbr (color 255 120 100) rough:0.0 trans:1.0); bhSet "gi" 1; bhSet "maxDepth" 12 )
bhAdd "refl_flatmirror" b2_flat cmp:"scan"
bhAdd "refl_reflectrefract" b2_rr cmp:"scan"
bhAdd "refl_glass_in_glass" b2_glassglass
-- Skies.
fn b2Hdr mapping u = ( environmentMap = bitmaptexture filename:(BH2Tex + "sky.hdr"); environmentMap.coordinates.mappingType = 1; environmentMap.coordinates.mapping = mapping; environmentMap.coordinates.u_offset = u )
fn b2_sky = ( bhScene(); b2Hdr 0 0.0; bhSet "gi" 1; bhSet "antialiasing" 3; bhSet "giPaths" 8 )
fn b2_skyturn = ( b2_sky(); environmentMap.coordinates.u_offset = 0.3 )
fn b2_skycpu = ( b2_sky(); bhSet "renderOnCPU" 1 )
fn b2_skyscreen = ( bhScene(); b2Hdr 3 0.0; bhSet "gi" 1 )
fn b2_skybad =
(
    for f in getFiles (sysInfo.tempdir + "gpurender_sky_*.bin") do ( local b = fopen f "r+b"; if b != undefined do ( for i = 1 to 200 do writeByte b 7; fclose b ) )
    b2_sky()
)
bhAdd "sky_hdr" b2_sky
bhAdd "sky_turned" b2_skyturn
bhAdd "sky_cpu" b2_skycpu cmp:"sky_hdr"
bhAdd "sky_screen" b2_skyscreen
bhAdd "sky_damaged_cache" b2_skybad cmp:"sky_hdr"
fn b2_skylight = ( bhScene(); delete $BHLight; skylight(); bhSet "gi" 1; bhSet "antialiasing" 3; bhSet "giPaths" 16 )
bhAdd "sky_skylight" b2_skylight
-- Denoiser.
fn b2_dn a = ( b2_sky(); bhSet "denoise" 1; bhSet "denoiseStrength" a )
fn b2_dn0 = b2_dn 0
fn b2_dn1 = b2_dn 1
fn b2_dnblack = ( bhScene(); for l in lights do l.enabled = false; backgroundColor = black; bhSet "denoise" 1; bhSet "gi" 1 )
bhAdd "denoise_0" b2_dn0 cmp:"sky_hdr"
bhAdd "denoise_1" b2_dn1 cmp:"sky_hdr"
bhAdd "denoise_black" b2_dnblack
-- Every map in the self-illumination, opacity, specular level and bump slot.
fn b2_maps slot =
(
    bhBase(); omniLight pos:[-120, -160, 200] castShadows:false
    plane length:600 width:600 material:(bhStd (color 180 175 165))
    BHCam.pos = [0, -230, 170]
    local mk = #(checker, noise, gradient, marble, wood, smoke, cellular, speckle, stucco, dent, Gradient_Ramp, falloff, bricks, planet, perlin_Marble)
    for i = 1 to mk.count do try
    (
        local t = mk[i](), m = StandardMaterial diffuse:(color 90 130 190) specularLevel:40 glossiness:30
        if slot == 1 do m.selfIllumMap = t
        if slot == 2 do m.opacityMap = t
        if slot == 3 do m.specularLevelMap = t
        if slot == 5 do ( m.specularMap = t; m.specularLevel = 90 )
        if slot == 6 do ( m.glossinessMap = t; m.specularLevel = 90 )
        if slot == 4 do ( m.bumpMap = t; m.bumpMapAmount = 60 )
        sphere radius:15 segs:32 pos:[-80 + 40 * (mod (i - 1) 5), 40 - 45 * ((i - 1) / 5), 15] mapcoords:true material:m
    ) catch (bhLog ("    map " + i as string + ": " + (getCurrentException())))
)
fn b2_m1 = b2_maps 1
fn b2_m2 = b2_maps 2
fn b2_m3 = b2_maps 3
fn b2_m4 = b2_maps 4
fn b2_m5 = b2_maps 5
fn b2_m6 = b2_maps 6
bhAdd "maps_selfillum" b2_m1 cmp:"scan" size:[480, 360]
bhAdd "maps_opacity" b2_m2 cmp:"scan" size:[480, 360]
bhAdd "maps_speclevel" b2_m3 cmp:"scan" size:[480, 360]
bhAdd "maps_speccolour" b2_m5 cmp:"scan" size:[480, 360]
bhAdd "maps_glossiness" b2_m6 cmp:"scan" size:[480, 360]
bhAdd "maps_bump" b2_m4 cmp:"scan" size:[480, 360]
-- Translucency.
fn b2_transl k = ( bhScene(); $BHLight.pos = [0, 200, 60]; local m = GPUPBRMaterial baseColor:(color 200 220 120); m.translucency = 0.6; plane length:80 width:80 pos:[0, -20, 40] dir:[0, -1, 0] material:m; if k == 2 do m.opacity = 0.5; if k == 3 do ( $BHBall.material = m ); if k > 0 do bhSet "gi" 1 )
fn b2_t0 = b2_transl 0
fn b2_t2 = b2_transl 2
fn b2_t3 = b2_transl 3
bhAdd "transl_behind" b2_t0
bhAdd "transl_opacity" b2_t2
bhAdd "transl_closed" b2_t3
-- Elements add up; with everything on.
fn b2_elem =
(
    b2_full(); bhSet "motionBlur" 1; animate on at time 10 $BHBall.pos.x += 60; sliderTime = 5f
    $BHLight.multiplier = 0.6; backgroundColor = color 30 40 55
    local re = maxOps.GetCurRenderElementMgr(); re.removeAllRenderElements(); re.setElementsActive true
    for e in #(diffuseRenderElement, specularRenderElement, reflectionRenderElement, refractionRenderElement, emissionRenderElement, backgroundRenderElement, alphaRenderElement, ZRenderElement, shadowRenderElement) do
    ( local x = e(); re.addRenderElement x; re.setRenderElementFilename (re.numRenderElements() - 1) (BHOut + "sum_" + (classOf x) as string + ".png") )
)
bhAdd "elements_sum" b2_elem
-- Textures.
fn b2_tex c = ( bhScene(); local b = bitmaptexture filename:(BH2Tex + "brick01.jpg"); b.coords.U_Tiling = 4; b.coords.V_Tiling = 4; $BHFloor.material.diffuseMap = b; bhSet "compressTextures" c )
fn b2_tex0 = b2_tex 0
fn b2_tex1 = b2_tex 1
fn b2_tex2 = ( b2_tex 0; bhSet "maxTextureSize" 1 )
bhAdd "tex_plain" b2_tex0 cmp:"scan"
bhAdd "tex_compressed" b2_tex1 cmp:"tex_plain"
bhAdd "tex_limit1" b2_tex2
-- Clay, ambient occlusion.
fn b2_clay = ( b2Scene(); $BHBox.material = bhPbr white; $BHBox.material.emissionColor = color 255 160 60; $BHBox.material.emissionStrength = 5; bhSet "clay" 1 )
bhAdd "clay_glass_glow" b2_clay
-- Exposure controls.
fn b2_expo c = ( bhScene(); SceneExposureControl.exposureControl = c )
fn b2_e1 = b2_expo (Logarithmic_Exposure_Control())
fn b2_e2 = b2_expo (Linear_Exposure_Control())
fn b2_e3 = b2_expo (Automatic_Exposure_Control())
fn b2_e4 = ( b2_e1(); SceneExposureControl.exposureControl.active = false )
bhAdd "expo_log" b2_e1 cmp:"scan"
bhAdd "expo_linear" b2_e2 cmp:"scan"
bhAdd "expo_auto" b2_e3 cmp:"scan"
bhAdd "expo_off" b2_e4 cmp:"scan"
fn b2_iesmissing = ( bhScene(); delete $BHLight; local l = Target_Light pos:[-80, -100, 150] target:(targetObject pos:[0, 0, 0]); l.distribution = 2; try (l.webFile = @"C:\not_there.ies") catch (); SceneExposureControl.exposureControl = Logarithmic_Exposure_Control() )
bhAdd "photometric_ies_missing" b2_iesmissing
-- Sampling: the same brightness.
fn b2_same o v = ( b2_sky(); bhSet "giPaths" 32; bhSet o v )
fn b2_s0 = b2_same "giPaths" 32
fn b2_s1 = b2_same "lowNoiseSampling" 1
fn b2_s2 = b2_same "clampBounceOnly" 1
fn b2_s3 = b2_same "noiseThreshold" 1
fn b2_s4 = b2_same "timeLimit" 0.1
fn b2_s5 = b2_same "giMaxBounces" 32
bhAdd "avg_ref" b2_s0
bhAdd "avg_lownoise" b2_s1 cmp:"avg_ref"
bhAdd "avg_clampbounce" b2_s2 cmp:"avg_ref"
bhAdd "avg_threshold1" b2_s3 cmp:"avg_ref"
bhAdd "avg_timelimit" b2_s4 cmp:"avg_ref"
bhAdd "avg_maxbounces" b2_s5 cmp:"avg_ref"
-- Temporal denoising: a light switched on, and a camera cut, between two frames.
fn b2_temporal cut hist =
(
    b2_sky(); bhSet "denoise" 1; bhSet "giPaths" 2; bhSet "antialiasing" 2
    if cut then animate on ( at time 0 BHCam.pos = [200, 100, 200]; at time 1 BHCam.pos = [0, -260, 120] )
    else animate on ( at time 0 $BHLight.multiplier = 4.0; at time 1 $BHLight.multiplier = 0.2 )
    if hist do ( render camera:BHCam fromframe:0 toframe:1 outputSize:[320, 240] vfb:false quiet:true outputfile:(BHOut + "temp_" + cut as string + "_.png") )
    sliderTime = 1
)
fn b2_tc = b2_temporal true true
fn b2_tl = b2_temporal false true
bhAdd "temporal_cut" b2_tc          -- the picture itself is one frame alone; compare temp_true_0001.png
bhAdd "temporal_light" b2_tl
-- mr Sun and Sky.
fn b2_mr sun sky z = ( bhScene(); delete $BHLight; if sun do (execute "mr_Sun") pos:[-200, -200, z] target:(targetObject pos:[0, 0, 0]); if sky do (execute "mr_Sky") pos:[0, 0, 0]; bhSet "gi" 1; bhSet "exposure" -4 )
fn b2_mr1 = b2_mr true true 200
fn b2_mr2 = b2_mr true false 200
fn b2_mr3 = b2_mr false true 200
fn b2_mr4 = b2_mr true true -100
fn b2_mr5 = ( b2_mr true true 200; (execute "mr_Sun") pos:[200, -200, 100] target:(targetObject pos:[0, 0, 0]) )
bhAdd "mr_both" b2_mr1
bhAdd "mr_sun_only" b2_mr2
bhAdd "mr_sky_only" b2_mr3
bhAdd "mr_sun_below" b2_mr4
bhAdd "mr_two_suns" b2_mr5
-- Tiles.
fn b2_tiles r = ( bhScene(); local t = bricks(); t.Horizontal_Count = r; t.Vertical_Count = r; $BHFloor.material.diffuseMap = t; $BHBox.material.bumpMap = bricks() )
fn b2_ti0 = b2_tiles 0
fn b2_ti1 = b2_tiles 1000
bhAdd "tiles_0" b2_ti0 cmp:"scan"
bhAdd "tiles_1000" b2_ti1 cmp:"scan"
-- Displacement, caustics.
fn b2_disp = ( bhScene(); $BHBall.material.displacementMap = noise(); $BHBall.material.displacementMapAmount = 100; $BHBall.material.displacementMap.size = 10; addModifier $BHBall (Disp_Approx()) )
bhAdd "displace_strong" b2_disp cmp:"scan"
fn b2_caus n = ( b2Scene(); bhSet "caustics" 1; bhSet "causticPhotons" n; $BHLight.multiplier = 1.5 )
fn b2_c0 = b2_caus 10000
fn b2_c1 = b2_caus 5000000
bhAdd "caustics_few" b2_c0
bhAdd "caustics_many" b2_c1 cmp:"caustics_few"
fn b2_lightinglass = ( bhScene(); $BHBall.material = bhPbr (color 255 200 160) rough:0.0 trans:1.0; $BHLight.pos = $BHBall.pos; bhSet "caustics" 1; bhSet "gi" 1 )
bhAdd "caustics_light_in_glass" b2_lightinglass
fn b2_hazeortho = ( b2_sky(); BHCam.orthoProjection = true; bhSet "mediumDensity" 0.002; bhSet "aerialDistance" 800 )
bhAdd "haze_ortho" b2_hazeortho
bhRun()

fn b2Pick p = ( local ok2 = BH2Only == undefined; if not ok2 do for q in BH2Only where matchPattern p pattern:q do ok2 = true; ok2 )
-- Region, crop, blowup against the full picture: the largest difference (0..255).
fn b2Diff a b ox oy sx sy = ( local m = 0; for y = 0 to b.height - 1 by 3 do ( local p = getPixels a [ox + sx * 0, oy + y] b.width, q = getPixels b [0, y] b.width; if p.count == q.count do for x = 1 to p.count do m = amax m (abs (p[x].r - q[x].r)) (abs (p[x].g - q[x].g)) (abs (p[x].b - q[x].b)) ); m )
if b2Pick "reg_" do for mode in #("plain", "denoised") do try
(
    b2_full(); bhSet "denoise" (if mode == "denoised" then 1 else 0)
    viewport.setCamera BHCam
    local full = render camera:BHCam outputSize:[320, 240] vfb:false quiet:true
    local crop = render outputSize:[320, 240] vfb:false quiet:true renderType:#regionCrop region:#(80, 60, 239, 179)
    bhLog ("REGION " + mode + ": crop " + crop.width as string + " x " + crop.height as string + ", largest difference " + (b2Diff full crop 80 60 1 1) as string)
    local reg = render outputSize:[320, 240] vfb:false quiet:true renderType:#region region:#(80, 60, 239, 179)
    local part = bitmap 160 120; for y = 0 to 119 do setPixels part [0, y] (getPixels reg [80, 60 + y] 160)
    bhLog ("REGION " + mode + ": region " + reg.width as string + " x " + reg.height as string + ", largest difference " + (b2Diff full part 80 60 1 1) as string)
    local blow = render outputSize:[320, 240] vfb:false quiet:true renderType:#blowup region:#(80, 60, 239, 179)
    crop.filename = BHOut + "reg_crop_" + mode + ".png"; save crop
    part.filename = BHOut + "reg_part_" + mode + ".png"; save part
    blow.filename = BHOut + "reg_blowup_" + mode + ".png"; save blow
    full.filename = BHOut + "reg_full_" + mode + ".png"; save full
    close full; close crop; close reg; close blow; close part
) catch (bhLog ("REGION " + mode + ": " + (getCurrentException())))
-- Every option saved with the scene and loaded again.
if b2Pick "options_saved" do try
(
    bhBase()
    local want = #()
    for n in (filterString (GPURender.optionNames()) " ") where findItem #("wavefront", "workQueue") n == 0 do
    (
        local v = GPURender.getOption n
        GPURender.setOption n (if v == 0 then 1 else v * 1.37); append want #(n, GPURender.getOption n, v)
    )
    saveMaxFile (BHOut + "options.max") quiet:true useNewFile:false; resetMaxFile #noPrompt
    renderers.current = GPU_Render(); loadMaxFile (BHOut + "options.max") quiet:true
    local bad = 0
    for w in want where abs ((GPURender.getOption w[1]) - w[2]) > 1e-4 * (1 + abs w[2]) do ( bad += 1; bhLog ("OPTION " + w[1] + ": saved " + w[2] as string + ", loaded " + (GPURender.getOption w[1]) as string) )
    bhLog ("OPTIONS saved and loaded: " + want.count as string + ", wrong " + bad as string)
) catch (bhLog ("OPTIONS saved: " + (getCurrentException())))
-- Max's memory over 120 renders.
if b2Pick "memory" do try
(
    local m0 = 0, t0 = timeStamp()
    for i = 1 to 120 do
    (
        if mod i 20 == 1 do ( b2_sky(); $BHFloor.material.diffuseMap = bitmaptexture filename:(BH2Tex + "brick01.jpg"); bhSet "giPaths" 1; bhSet "antialiasing" 1; bhSet "denoise" 1 )
        $BHBall.pos.x += 1
        close (render camera:BHCam outputSize:[320, 240] vfb:false quiet:true)
        if i == 20 do ( gc light:true; m0 = (sysinfo.getMAXMemoryInfo())[3] )
        if mod i 20 == 0 do ( gc light:true; bhLog ("MEMORY after " + i as string + " renders: " + ((sysinfo.getMAXMemoryInfo())[3] / 1048576) as string + " MB") )
    )
) catch (bhLog ("MEMORY: " + (getCurrentException())))
resetMaxFile #noPrompt
global BHOnly = undefined
bhLog "round 2 done"
