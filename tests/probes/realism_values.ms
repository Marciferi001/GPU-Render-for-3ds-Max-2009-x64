if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: the typical values given in the documentation's Realism table,
-- low and high end, on two small scenes (a sunny yard and a room with sun
-- through a window). Look at output\rv_*.png: each effect should be visible
-- at the high end and never spoil the image. Times in output\rv_out.txt.
filein (GR_TESTS + "gr_options.ms")
(
    local dir = GR_TESTS + @"output\"
    local out = createFile (dir + "rv_out.txt")
    fn pbr nm base metal rough trans:0.0 =
    (
        local m = GPUPBRMaterial name:("RV " + nm)
        m.baseColor = base; m.metallic = metal; m.roughness = rough; m.transmission = trans
        m
    )
    fn shot nm cam opts out =
    (
        local path = (GR_TESTS + @"output\rv_") + nm + ".png"
        if doesFileExist path do deleteFile path
        for o in opts do grSet o[1] o[2]
        local t0 = timeStamp()
        local bm = render camera:cam outputSize:[640, 360] vfb:false quiet:true outputfile:path
        close bm
        format "% %s\n" nm ((timeStamp() - t0) / 1000.0) to:out
        for i = 1 to opts.count do
        (
            local s = grSaved[grSaved.count]
            GPURender.setOption s[1] s[2]
            deleteItem grSaved grSaved.count
        )
        gc light:true
    )
    fn sun pos mult =
    (
        TargetDirectionallight name:"RVSun" pos:pos target:(targetObject name:"RVSun.Target" pos:[0, 0, 0]) \
            multiplier:mult rgb:(color 255 244 225) castShadows:true hotspot:9000 falloff:9100
    )
    try
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render()
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 4; grSet "antialiasing" 3

        -- Yard: chrome and paint in the sun, a lamp, rows of posts to the distance
        backgroundColor = color 90 140 215
        local g = plane length:20000 width:20000 pos:[0, 9000, 0]
        g.material = StandardMaterial diffuseMap:(checker color1:(color 120 115 105) color2:(color 90 95 80)) specularLevel:0
        g.material.diffuseMap.coords.U_Tiling = 100; g.material.diffuseMap.coords.V_Tiling = 100
        for i = 0 to 9 do for sx in #(-1, 1) do
        (
            local b = box length:40 width:40 height:260 pos:[sx * 260, i * 400, 0]
            b.material = pbr "post" (color 200 190 170) 0.0 0.7
        )
        local ball = sphere radius:60 segs:64 pos:[-90, 60, 60]
        ball.material = pbr "chrome" (color 235 235 235) 1.0 0.03
        local pot = teapot radius:50 segs:12 pos:[80, 20, 0]
        pot.material = pbr "paint" (color 170 20 20) 0.0 0.15
        local lamp = sphere radius:9 segs:24 pos:[0, -40, 110]
        lamp.material = pbr "lamp" (color 255 255 255) 0.0 1.0
        lamp.material.emissionColor = color 255 220 170; lamp.material.emissionStrength = 30.0
        sun [-1800, -900, 1700] 1.6
        Skylight pos:[0, 0, 900] multiplier:0.5
        local cam = targetCamera pos:[0, -420, 110] fov:60 target:(targetObject pos:[0, 200, 110])
        shot "yard_plain" cam #() out
        shot "filmic" cam #(#("filmic", 1)) out
        shot "filmic_e05" cam #(#("filmic", 1), #("exposure", 0.5)) out
        shot "filmic_e10" cam #(#("filmic", 1), #("exposure", 1.0)) out
        shot "bloom_03" cam #(#("bloom", 0.03)) out
        shot "bloom_10" cam #(#("bloom", 0.10)) out
        shot "glare_05" cam #(#("glare", 0.05), #("clampBounceOnly", 1)) out
        shot "glare_10" cam #(#("glare", 0.10), #("clampBounceOnly", 1)) out
        shot "grain_05" cam #(#("filmGrain", 0.05)) out
        shot "grain_15" cam #(#("filmGrain", 0.15)) out
        shot "fringe_03" cam #(#("chromaticAberration", 0.003)) out
        shot "fringe_06" cam #(#("chromaticAberration", 0.006)) out
        shot "distort_m5" cam #(#("lensDistortion", -0.05)) out
        shot "distort_p5" cam #(#("lensDistortion", 0.05)) out
        shot "clouds_10" cam #(#("cloudCover", 0.1)) out
        shot "clouds_25" cam #(#("cloudCover", 0.25)) out
        shot "fade_4000" cam #(#("aerialDistance", 4000)) out
        shot "glare_a00" cam #(#("glare", 0.10), #("clampBounceOnly", 1), #("glareAngle", 0)) out
        shot "glare_a15" cam #(#("glare", 0.10), #("clampBounceOnly", 1), #("glareAngle", 15)) out
        -- outdoor haze: 4000 units deep
        for d in #(0.05, 0.1, 0.3) do
            shot ("outhaze_" + d as string) cam #(#("mediumDensity", d / 1000.0), #("mediumDistance", 4000)) out
        -- noise: same low sample count, no denoiser; reference with many samples
        local raw = #(#("denoise", 0), #("noiseThreshold", 0), #("antialiasing", 2), #("giPaths", 2))
        shot "noise_off" cam raw out
        shot "noise_low" cam (raw + #(#("lowNoiseSampling", 1))) out
        shot "noise_ref" cam #(#("denoise", 0), #("noiseThreshold", 0), #("antialiasing", 8), #("giPaths", 16)) out
        shot "clamp_all" cam #(#("bloom", 0.1), #("glare", 0.05)) out
        shot "clamp_bounce" cam #(#("bloom", 0.1), #("glare", 0.05), #("clampBounceOnly", 1)) out

        -- Room, 600 units wide, sun through a window
        delete objects
        backgroundColor = color 150 190 240
        local wm = pbr "walls" (color 210 205 195) 0.0 0.8
        for b in #(#(600, 600, 10, [0, 0, -10]), #(600, 600, 10, [0, 0, 300]), #(10, 600, 300, [0, 300, 0]), \
                   #(10, 600, 300, [0, -300, 0]), #(600, 10, 300, [-300, 0, 0]), #(600, 10, 100, [300, 0, 0]), \
                   #(600, 10, 80, [300, 0, 220]), #(220, 10, 120, [300, -190, 100]), #(220, 10, 120, [300, 190, 100])) do
        (
            local w = box length:b[1] width:b[2] height:b[3] pos:b[4]
            w.material = wm
        )
        local sofa = box length:90 width:220 height:60 pos:[-150, 150, 0]
        sofa.material = pbr "sofa" (color 40 70 110) 0.0 0.9
        sun [900, -300, 700] 3.0
        Skylight pos:[0, 0, 900] multiplier:0.6
        cam = targetCamera pos:[-250, -200, 150] fov:70 target:(targetObject pos:[300, 0, 130])
        shot "room_plain" cam #() out
        shot "bounces_08" cam #(#("giMaxBounces", 8)) out
        shot "bounces_12" cam #(#("giMaxBounces", 12)) out
        shot "haze_4" cam #(#("giMaxBounces", 12), #("mediumDensity", 0.004)) out
        shot "haze_1" cam #(#("giMaxBounces", 12), #("mediumDensity", 0.001)) out
        shot "haze_2" cam #(#("giMaxBounces", 12), #("mediumDensity", 0.002)) out
        for a in #(0.5, 0.9, 1.0) do
            shot ("bright_" + a as string) cam #(#("giMaxBounces", 12), #("mediumDensity", 0.002), #("mediumAlbedo", a)) out
        for a in #(0.0, 0.6, 0.85) do
            shot ("forward_" + a as string) cam #(#("giMaxBounces", 12), #("mediumDensity", 0.002), #("mediumAnisotropy", a)) out
        -- The same room ten times larger with a tenth of the haze: same picture as haze_2
        for o in objects where classof o == Box do o.scale = [10, 10, 10]
        for o in objects do o.pos = o.pos * 10
        for o in lights where isProperty o #hotspot do (o.falloff = 91000; o.hotspot = 90000)
        shot "big_haze_0.2" cam #(#("giMaxBounces", 12), #("mediumDensity", 0.0002)) out

        -- Caustics: glass ball and gold ring in a spotlight
        delete objects
        backgroundColor = color 10 10 12
        local fl = plane length:800 width:800
        fl.material = pbr "floor" (color 190 185 175) 0.0 0.8
        local gl = sphere radius:40 segs:64 pos:[-60, 0, 60]
        gl.material = pbr "glass" (color 255 255 255) 0.0 0.0 trans:1.0
        local ring = tube radius1:45 radius2:42 height:30 sides:96 pos:[80, 0, 0]
        ring.material = pbr "gold" (color 255 195 90) 1.0 0.1
        targetSpot pos:[-250, 200, 350] multiplier:2.0 castShadows:true hotspot:40 falloff:50 target:(targetObject pos:[0, 0, 0])
        cam = targetCamera pos:[0, -330, 230] fov:50 target:(targetObject pos:[0, 0, 20])
        shot "caustics_off" cam #() out
        shot "caustics_on" cam #(#("caustics", 1)) out
    )
    catch (format "ERROR: %\n" (getCurrentException()) to:out)
    grRestore()
    format "done\n" to:out
    close out
)
