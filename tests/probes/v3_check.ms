if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render 3.0: the new features, one small scene each. Images output\v3_*.png,
-- times and errors output\v3_out.txt, the last log lines with each.
--   v3_smoke      a voxel file (tests\data\smoke_test_0003.grv) with fire
--   v3_particles  Super Spray as smoke
--   v3_glass      glass ball, glass pane and a box: shadows with caustics off
--   v3_clouds     clouds with their shadows on the ground, from above
--   v3_curve_*    Output colour map curve, Color Correction Advanced: GPU / Scanline
--   v3_lights_*   3,000 lights: the light tree / every light
--   v3_cont_*     stopped by the time limit and continued / in one go
filein (GR_TESTS + "gr_options.ms")
(
    local dir = GR_TESTS + @"output\"
    local out = createFile (dir + "v3_out.txt")
    global V3Only                       -- e.g. #("curve"): only these parts
    fn want n = (V3Only == undefined or findItem V3Only n != 0)
    fn pbr nm base metal rough trans:0.0 =
    (
        local m = GPUPBRMaterial name:("V3 " + nm)
        m.baseColor = base; m.metallic = metal; m.roughness = rough; m.transmission = trans
        m
    )
    fn logLines pats out =
    (
        local f = openFile (sysInfo.tempdir + "gpurender_log.txt")
        if f != undefined do
        (
            while not eof f do
            (
                local l = readLine f
                for p in pats where matchPattern l pattern:("*" + p + "*") do format "    %\n" l to:out
            )
            close f
        )
    )
    fn shot nm cam out pats:#("GPU program", "Volume", "Smoke", "Many lights", "failed", "ERROR") =
    (
        local path = (GR_TESTS + @"output\v3_") + nm + ".png"
        if doesFileExist path do deleteFile path
        local t0 = timeStamp()
        local bm = render camera:cam outputSize:[640, 360] vfb:false quiet:true outputfile:path
        close bm
        format "% %s\n" nm ((timeStamp() - t0) / 1000.0) to:out
        logLines pats out
    )
    fn start =
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render()
        GPURender.setOption "gi" 1; GPURender.setOption "giBounces" 3; GPURender.setOption "giPaths" 4
        GPURender.setOption "antialiasing" 4
        backgroundColor = color 60 80 110
    )
    fn floor2 c = (local p = plane length:4000 width:4000; p.material = pbr "floor" c 0.0 0.8; p)
    fn sunny mult =
    (
        TargetDirectionallight pos:[-600, -500, 800] target:(targetObject pos:[0, 0, 0]) multiplier:mult castShadows:true \
            hotspot:3000 falloff:3100 overShoot:true
    )
    local m1 = units.decodeValue "1m"

    if want "smoke" do try
    (
        start(); floor2 (color 170 165 160); sunny 1.2
        local b = box width:(2 * m1) length:(2 * m1) height:(4 * m1)
        b.renderable = false; b.boxMode = true
        setUserProp b "gr_volume" ("\"" + GR_TESTS + "data\\smoke_test_####.grv\"")
        setUserProp b "gr_frame_offset" 3
        local cam = targetCamera pos:[0, -6.5 * m1, 2 * m1] fov:50 target:(targetObject pos:[0, 0, 1.9 * m1])
        sliderTime = 0f
        shot "smoke" cam out
        b.transform = scaleMatrix [0.5, 0.5, 0.5] * rotateYMatrix 25 * transMatrix [m1, 0, 0]
        shot "smoke_moved" cam out
    )
    catch (format "smoke ERROR: %\n" (getCurrentException()) to:out)

    if want "particles" do try
    (
        start(); floor2 (color 170 165 160); sunny 1.2
        local p = SuperSpray pos:[0, 0, 0] speed:8 Off_Axis_Spread:12 Off_Plane_Spread:180 Birth_Rate:30 \
                      Emitter_Start:0 Emitter_Stop:100 Display_Until:100 life:60
        setUserProp p "gr_smoke" 1; setUserProp p "gr_radius" 12; setUserProp p "gr_grow" 2
        setUserProp p "gr_fire_time" 12
        local cam = targetCamera pos:[0, -900, 300] fov:45 target:(targetObject pos:[0, 0, 230])
        sliderTime = 50f
        shot "particles" cam out
        sliderTime = 0f
    )
    catch (format "particles ERROR: %\n" (getCurrentException()) to:out)

    if want "glass" do try
    (
        start(); floor2 (color 190 185 175); sunny 1.3
        local gm = pbr "glass" (color 255 255 255) 0.0 0.0 trans:1.0
        sphere radius:60 segs:64 pos:[-160, 0, 70] material:gm
        box width:120 length:6 height:150 pos:[20, 0, 0] material:gm
        box width:80 length:80 height:80 pos:[190, 0, 0] material:(pbr "box" (color 160 60 40) 0.0 0.6)
        local cam = targetCamera pos:[0, -560, 330] fov:50 target:(targetObject pos:[20, 30, 40])
        shot "glass" cam out
    )
    catch (format "glass ERROR: %\n" (getCurrentException()) to:out)

    if want "clouds" do try
    (
        start(); sunny 1.3
        local g = plane length:(12000 * m1) width:(12000 * m1)
        g.material = pbr "land" (color 110 125 75) 0.0 0.9
        GPURender.setOption "cloudCover" 0.25
        local cam = targetCamera pos:[0, -5000 * m1, 900 * m1] fov:70 target:(targetObject pos:[0, 0, 500 * m1])
        shot "clouds" cam out pats:#("Clouds", "GPU program")
    )
    catch (format "clouds ERROR: %\n" (getCurrentException()) to:out)

    if want "curve" do try
    (
        start(); GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0
        local grad = Gradient_Ramp()
        local om = output map1:grad
        showProperties om.output to:out
        try (om.output.Color_Map_Enabled = true) catch ()
        try (om.output.enableColorMap = true) catch ()
        try (showProperties om.output.Color_Map to:out) catch (format "    no Color_Map: %\n" (getCurrentException()) to:out)
        local cc = ColorCorrection map:grad
        cc.lightnessMode = 1
        try (cc.gainRGB = 140) catch (); try (cc.gammaRGB = 0.6) catch (); try (cc.liftRGB = 0.1) catch ()
        plane length:200 width:200 pos:[-110, 0, 0] material:(StandardMaterial diffuse:black specularLevel:0 selfIllumAmount:100 diffuseMap:om)
        plane length:200 width:200 pos:[110, 0, 0] material:(StandardMaterial diffuse:black specularLevel:0 selfIllumAmount:100 diffuseMap:cc)
        local cam = targetCamera pos:[0, -1, 400] fov:60 target:(targetObject pos:[0, 0, 0])
        shot "curve_gpu" cam out pats:#("Output", "Color Correction", "not on the GPU", "map \"", "differ")
        format "    curve: %, cc: %\n" "" (getPropNames cc) to:out
        renderers.current = Default_Scanline_Renderer()
        shot "curve_scan" cam out pats:#()
    )
    catch (format "curve ERROR: %\n" (getCurrentException()) to:out)

    if want "lights" do try
    (
        start(); GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0; backgroundColor = black
        floor2 (color 190 190 190); teapot radius:60 segs:8 material:(pbr "pot" (color 200 200 200) 0.0 0.4)
        seed 11
        for i = 1 to 3000 do
            omniLight pos:[random -900 900, random -900 900, random 8 60] multiplier:0.5 castShadows:true \
                rgb:(color (random 60 255) (random 60 255) (random 60 255)) attenDecay:3 decayRadius:10
        local cam = targetCamera pos:[0, -700, 420] fov:60 target:(targetObject pos:[0, 0, 0])
        shot "lights_tree" cam out
        GPURender.setOption "manyLightPicks" 0
        -- (0 picks = the tree with 8; every light needs fewer than 512 of them: a third of the scene)
        local all = for o in lights collect o
        delete (for i = 501 to all.count collect all[i])
        shot "lights_500_all" cam out
    )
    catch (format "lights ERROR: %\n" (getCurrentException()) to:out)

    if want "cont" do try
    (
        start(); floor2 (color 170 165 160); sunny 1.2
        for i = 0 to 24 do teapot radius:35 segs:8 pos:[-240 + (mod i 5) * 120, -240 + (i / 5) * 120, 0] \
            material:(pbr ("p" + i as string) (color (60 + i * 7) 120 (220 - i * 7)) (mod i 2) 0.2)
        GPURender.setOption "noiseThreshold" 0; GPURender.setOption "antialiasing" 6; GPURender.setOption "giPaths" 8
        GPURender.setOption "denoise" 0
        local cam = targetCamera pos:[0, -700, 420] fov:50 target:(targetObject pos:[0, 0, 0])
        shot "cont_whole" cam out
        GPURender.setOption "continueRender" 1; GPURender.setOption "timeLimit" 3
        for k = 1 to 12 do
        (
            shot "cont_parts" cam out pats:#("Continuing", "Time limit at", "Stopped")
            local f = openFile (sysInfo.tempdir + "gpurender_log.txt")
            local more = (skipToString f "Time limit at") != undefined
            close f
            if not more do exit
        )
    )
    catch (format "continue ERROR: %\n" (getCurrentException()) to:out)

    resetMaxFile #noPrompt
    format "done\n" to:out
    close out
)
