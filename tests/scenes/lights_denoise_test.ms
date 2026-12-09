-- GPU Render: photometric units, Daylight sun and sky, temporal denoising.
-- Self-contained (LDTest*). Into tests\output:
--   ld_point_gpu.hdr / ld_point_scan.hdr   100 cd point light 1 m above a white floor
--   ld_area_gpu.hdr / ld_area_scan.hdr     1 x 1 m Uniform Diffuse panel 0.5 m above it
--   ld_sun_gpu.hdr / ld_sun_scan.hdr       IES Sun on the floor; ld_sky_gpu.hdr: IES Sky only
--   ld_anim_0000.png ... 0005              camera move (temporal denoising), ld_anim_log.txt
--   ld_out.txt                             class and property names, centre values
(
    local outDir = GR_TESTS + @"output\"
    local out = createFile (outDir + "ld_out.txt")
    fn clean = delete (for o in objects where matchPattern o.name pattern:"LDTest*" collect o)
    fn copyLog outDir name =
    (
        local dst = outDir + name + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )
    fn both cam outDir name gpu doScan:true =
    (
        local bm = render camera:cam outputSize:[200, 200] vfb:false
        bm.filename = outDir + name + "_gpu.hdr"; save bm; close bm
        copyLog outDir name
        if doScan do
        (
            renderers.current = Default_Scanline_Renderer()
            bm = render camera:cam outputSize:[200, 200] vfb:false
            bm.filename = outDir + name + "_scan.hdr"; save bm; close bm
            renderers.current = gpu
        )
    )
    local m1 = units.decodeValue "1m"
    format "1 m = % system units\n" m1 to:out
    clean()
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local gpu = renderers.current
    local oldExpo = SceneExposureControl.exposureControl
    SceneExposureControl.exposureControl = undefined
    try
    (
        local fl = plane name:"LDTestFloor" length:(4 * m1) width:(4 * m1) pos:[0, 0, 0]
        fl.material = StandardMaterial name:"LD White" diffuse:white specularLevel:0 glossiness:0
        local cam = Freecamera name:"LDTestCam" pos:[0, 0, 3 * m1] fov:60
        -------------------------------------------------- point light, 100 cd
        local pl = Free_Light name:"LDTestPoint" pos:[0, 0, m1]
        format "Free_Light props: %\n" (getPropNames pl) to:out
        try (pl.distribution = 0) catch ()
        try (pl.intensityType = 1) catch ()       -- candela
        try (pl.intensity = 100.0) catch (format "intensity: %\n" (getCurrentException()) to:out)
        try (pl.castShadows = false) catch ()
        format "point: distribution % intensityType % intensity %\n" pl.distribution pl.intensityType pl.intensity to:out
        both cam outDir "ld_point" gpu
        delete pl
        -------------------------------------------------- area panel, Uniform Diffuse
        local al = Free_Light name:"LDTestPanel" pos:[0, 0, 0.5 * m1]
        try (al.type = #Free_Area) catch ()
        for pn in #(#light_length, #length) do try (setProperty al pn m1) catch ()
        for pn in #(#light_width, #width) do try (setProperty al pn m1) catch ()
        try (al.distribution = 2) catch ()
        try (al.intensity = 100.0) catch ()
        try (al.castShadows = false) catch ()
        both cam outDir "ld_area" gpu
        delete al
        -------------------------------------------------- IES Sun and IES Sky
        local sunCls = undefined, skyCls = undefined
        for c in light.classes do
        (
            local s = c as string
            if matchPattern s pattern:"*IES*Sun*" do sunCls = c
            if matchPattern s pattern:"*IES*Sky*" do skyCls = c
        )
        format "sun class % sky class %\n" sunCls skyCls to:out
        if sunCls != undefined do
        (
            local sun = sunCls name:"LDTestSun" pos:[0, -2 * m1, 3 * m1]
            try (sun.target = targetObject name:"LDTestSun.Target" pos:[0, 0, 0]) catch ()
            format "IES Sun props: %\n" (getPropNames sun) to:out
            try (sun.castShadows = false) catch ()
            try (sun.multiplier = 0.01) catch ()   -- keep the floor below 1.0
            both cam outDir "ld_sun" gpu
            delete sun
        )
        if skyCls != undefined do
        (
            local sky = skyCls name:"LDTestSky" pos:[0, 0, 2 * m1]
            format "IES Sky props: %\n" (getPropNames sky) to:out
            both cam outDir "ld_sky" gpu doScan:false
            delete sky
        )
        delete cam
        -------------------------------------------------- animation, temporal denoising
        -- A box room lit by a soft area light; the camera pans over 6 frames.
        local room = box name:"LDTestRoom" length:(4 * m1) width:(5 * m1) height:(2.5 * m1) pos:[0, 0, 0]
        addModifier room (Normalmodifier flip:true)
        room.material = StandardMaterial name:"LD Wall" diffuse:(color 200 190 170)
        local tb = box name:"LDTestTable" length:(0.8 * m1) width:(1.2 * m1) height:(0.75 * m1) pos:[0, 0.5 * m1, 0]
        tb.material = GPUPBRMaterial name:"LD Wood" baseColor:(color 140 90 50) roughness:0.4
        local lamp = Free_Light name:"LDTestLamp" pos:[0, 0, 2.4 * m1]
        try (lamp.type = #Free_Area) catch ()
        for pn in #(#light_length, #length) do try (setProperty lamp pn (0.6 * m1)) catch ()
        for pn in #(#light_width, #width) do try (setProperty lamp pn (0.6 * m1)) catch ()
        try (lamp.distribution = 2) catch ()
        try (lamp.intensity = 800.0) catch ()
        try (lamp.castShadows = true) catch ()
        local acam = Targetcamera name:"LDTestAnimCam" fov:70 \
                         target:(targetObject name:"LDTestAnimCam.Target" pos:[0, 1.5 * m1, 0.6 * m1])
        with animate on
        (
            at time 0 acam.pos = [-1.5 * m1, -1.8 * m1, 1.4 * m1]
            at time 5 acam.pos = [1.5 * m1, -1.8 * m1, 1.4 * m1]
        )
        render camera:acam fromframe:0 toframe:5 outputSize:[320, 240] vfb:false outputfile:(outDir + "ld_anim_.png")
        copyLog outDir "ld_anim"
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    try (renderers.current = gpu) catch ()
    try (SceneExposureControl.exposureControl = oldExpo) catch ()
    clean()
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
