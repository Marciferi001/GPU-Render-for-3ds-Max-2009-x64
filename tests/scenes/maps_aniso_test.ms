-- GPU Render: more procedural maps, and anisotropy. Self-contained (MATest*).
-- Renders, into tests\output:
--   ma_maps_gpu.png / ma_maps_scan.png  12 planes, one map each, GPU Render and Scanline
--   ma_aniso.png   brushed metal (GPU PBR anisotropy 0, 0.9, 0.9 turned 90 deg)
--   ma_out.txt (class and property names), ma_maps_log.txt, ma_aniso_log.txt
-- The log says for each map whether it runs on the GPU and matches Max.
(
    local outDir = GR_TESTS + @"output\"
    local out = createFile (outDir + "ma_out.txt")
    fn clean = delete (for o in objects where matchPattern o.name pattern:"MATest*" collect o)
    fn copyLog outDir name =
    (
        local dst = outDir + name + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )
    fn chk c1 c2 tile =
    (
        local c = Checker color1:c1 color2:c2
        c.coords.U_Tiling = tile; c.coords.V_Tiling = tile
        c
    )
    fn tryProp obj nm val out = try (setProperty obj nm val; true) catch (format "  no property % on %\n" nm (classOf obj) to:out; false)

    clean()
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local gpu = renderers.current
    try
    (
        -------------------------------------------------- the maps
        local maps = #()
        local names = #()
        -- 1 Output: invert + RGB level/offset over a checker
        local o1 = Output()
        o1.map1 = chk (color 200 40 40) (color 40 40 200) 3
        format "Output.output props: %\n" (getPropNames o1.output) to:out
        tryProp o1.output #invert true out
        tryProp o1.output #rgb_level 1.3 out
        tryProp o1.output #rgb_offset 0.05 out
        append maps o1; append names "Output"
        -- 2 Output: output amount + clamp
        local o2 = Output()
        o2.map1 = Gradient()
        tryProp o2.output #output_amount 0.6 out
        tryProp o2.output #clamp true out
        tryProp o2.output #rgb_level 2.0 out
        append maps o2; append names "Output 2"
        -- 3 RGB Tint
        local t1 = RGB_Tint red:(color 255 128 0) green:(color 0 200 255) blue:(color 60 0 120)
        t1.map1 = chk (color 255 0 0) (color 0 255 255) 4
        append maps t1; append names "RGB Tint"
        -- 4 Color Correction: hue shift, saturation, tint, brightness/contrast
        local cc = ColorCorrection()
        format "ColorCorrection props: %\n" (getPropNames cc) to:out
        cc.map = Gradient()
        tryProp cc #hueShift 120.0 out
        tryProp cc #saturation 30.0 out
        tryProp cc #tint (color 255 200 0) out
        tryProp cc #tintStrength 25.0 out
        tryProp cc #brightness 10.0 out
        tryProp cc #contrast 20.0 out
        append maps cc; append names "Color Correction"
        -- 5 Color Correction: monochrome
        local cc2 = ColorCorrection()
        cc2.map = chk (color 255 60 0) (color 0 120 255) 4
        tryProp cc2 #rewireMode 1 out
        append maps cc2; append names "Color Corr. mono"
        -- 6 Composite: checker, multiply noise-free gradient at 60%, masked screen
        local cm = CompositeTexturemap()
        format "Composite props: %\n" (getPropNames cm) to:out
        try
        (
            cm.mapList = #(chk (color 230 230 230) (color 30 90 160) 5, Gradient(), chk (color 255 200 0) (color 255 0 120) 2)
            cm.blendMode = #(0, 5, 9)
            cm.opacity = #(100.0, 60.0, 80.0)
            cm.mask = #(undefined, undefined, Gradient gradientType:1)
        )
        catch (format "Composite setup: %\n" (getCurrentException()) to:out)
        append maps cm; append names "Composite"
        -- 7 Waves (3D, exact)
        local wv = Waves()
        format "Waves props: %\n" (getPropNames wv) to:out
        tryProp wv #numWaveSets 6 out
        tryProp wv #waveRadius 300.0 out
        tryProp wv #waveLenMax 30.0 out
        tryProp wv #waveLenMin 8.0 out
        wv.color1 = (color 20 60 140); wv.color2 = (color 200 230 255)
        append maps wv; append names "Waves"
        -- 8 Waves, 2D distribution
        local wv2 = Waves()
        tryProp wv2 #distribution 1 out
        tryProp wv2 #numWaveSets 3 out
        tryProp wv2 #waveRadius 100.0 out
        append maps wv2; append names "Waves 2D"
        -- 9 Speckle
        local sp = Speckle()
        tryProp sp #size 15.0 out
        sp.color1 = (color 40 40 40); sp.color2 = (color 230 220 180)
        append maps sp; append names "Speckle"
        -- 10 Stucco
        local st = Stucco()
        tryProp st #size 12.0 out
        st.color1 = (color 230 225 210); st.color2 = (color 120 100 80)
        append maps st; append names "Stucco"
        -- 11 Output around a 3D map (was not possible on the GPU before)
        local o3 = Output()
        o3.map1 = Noise size:8.0
        tryProp o3.output #invert true out
        append maps o3; append names "Output(Noise)"
        -- 12 ambient occlusion map (mental ray's), if installed
        local ao = undefined
        for c in textureMap.classes where ao == undefined and matchPattern (c as string) pattern:"*cclusion*" do
        (
            format "AO candidate: %\n" c to:out
            ao = try (c()) catch (undefined)
        )
        format "AO map: %\n" (classOf ao) to:out
        if ao != undefined then
        (
            format "AO props: %\n" (getPropNames ao) to:out
            tryProp ao #max_distance 25.0 out
            append maps ao; append names "AO map"
        )

        -- Planes in a 4 x 3 grid; AO plane gets a box on it.
        for i = 1 to maps.count do
        (
            local col = mod (i - 1) 4, row = (i - 1) / 4
            local p = plane name:("MATest_" + names[i]) length:50 width:50 lengthsegs:1 widthsegs:1 \
                          pos:[col * 60 - 90, 60 - row * 60, 0]
            local m = StandardMaterial name:("MA " + names[i]) diffuseMap:maps[i]
            m.diffuseMapAmount = 100
            p.material = m
            if names[i] == "AO map" do
            (
                local b = box name:"MATestAOBox" length:15 width:15 height:15 pos:(p.pos)
                b.material = m
            )
        )
        local sun = TargetDirectionallight name:"MATestSun" pos:[0, 0, 400] castShadows:false hotspot:600 falloff:700 \
                        target:(targetObject name:"MATestSun.Target" pos:[0, 0, 0])
        local cam = Freecamera name:"MATestCam" pos:[0, 0, 330] fov:50
        local bm = render camera:cam outputSize:[800, 600] vfb:false
        bm.filename = outDir + "ma_maps_gpu.png"; save bm; close bm
        copyLog outDir "ma_maps"
        renderers.current = Default_Scanline_Renderer()
        bm = render camera:cam outputSize:[800, 600] vfb:false
        bm.filename = outDir + "ma_maps_scan.png"; save bm; close bm
        renderers.current = gpu
        clean()

        -------------------------------------------------- anisotropy
        for i = 1 to 3 do
        (
            local p = plane name:("MATestMetal" + i as string) length:80 width:80 pos:[(i - 2) * 90, 0, 0]
            local m = GPUPBRMaterial name:("MA Brushed " + i as string) baseColor:(color 220 220 225) metallic:1.0 roughness:0.35
            if i > 1 do ( tryProp m #anisotropy 0.9 out )
            if i == 3 do ( tryProp m #anisotropyRotation 90.0 out )
            p.material = m
        )
        local s2 = sphere name:"MATestBall" radius:20 pos:[0, 90, 20] segs:48 mapcoords:true
        s2.material = GPUPBRMaterial name:"MA Brushed ball" baseColor:(color 230 200 150) metallic:1.0 roughness:0.3 anisotropy:0.8
        for i = 1 to 3 do omniLight name:("MATestKey" + i as string) pos:[(i - 2) * 90, 25, 30] multiplier:1.0
        local cam2 = targetCamera name:"MATestCam2" pos:[0, -170, 110] fov:55 target:(targetObject name:"MATestCam2.Target" pos:[0, 20, 0])
        bm = render camera:cam2 outputSize:[900, 500] vfb:false
        bm.filename = outDir + "ma_aniso.png"; save bm; close bm
        copyLog outDir "ma_aniso"
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    try (renderers.current = gpu) catch ()
    clean()
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
