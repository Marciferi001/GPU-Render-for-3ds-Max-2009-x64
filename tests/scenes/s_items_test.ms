-- GPU Render: the small roadmap items. Self-contained (SITest* objects).
-- Turns on Global illumination and sets Aperture blades to 6 in the GPU
-- Render panel for the test. Renders, into tests\output:
--   si_transl.png  translucency maps: GPU PBR (left), Translucent Shader (right), lit from behind
--   si_glossy.png  rough metal floor lit only by a glowing bar (glossy light sampling)
--   si_area.png    photometric rectangle light, Uniform Diffuse, close to the floor
--   si_expo_log.png / si_expo_auto.png  the glossy scene with Logarithmic / Automatic exposure control
--   si_bokeh.png   out-of-focus lights through a camera's "Depth of Field (mental ray)" effect
-- and si_out.txt with the class/property names it used, plus a log per render.
-- Loaded before the block: its functions must exist when the block compiles.
filein (GR_TESTS + "gr_options.ms")
(
    grSet "gi" 1; grSet "apertureBlades" 6
    local outDir = GR_TESTS + @"output\"
    local out = createFile (outDir + "si_out.txt")
    fn clean = delete (for o in objects where matchPattern o.name pattern:"SITest*" collect o)
    fn copyLog outDir name =
    (
        local dst = outDir + name + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )
    fn shot cam outDir name =
    (
        local bm = render camera:cam outputSize:[640, 360] vfb:false
        bm.filename = outDir + name + ".png"; save bm; close bm
        copyLog outDir name
    )
    fn mkCam nm p t fov:45 =
        targetCamera name:nm pos:p fov:fov target:(targetObject name:(nm + ".Target") pos:t)
    fn floorP sz mtl = ( local f = plane name:"SITestFloor" length:sz width:sz pos:[0,0,0]; f.material = mtl; f )
    fn glossyScene =
    (
        floorP 600 (GPUPBRMaterial name:"SI Metal Floor" baseColor:(color 200 200 200) metallic:1.0 roughness:0.45)
        local bar = box name:"SITestNeon" length:6 width:120 height:8 pos:[0, 60, 30]
        bar.material = StandardMaterial name:"SI Neon" diffuse:(color 255 120 40) selfIllumAmount:100
        mkCam "SITestCamB" [0, -150, 45] [0, 40, 0]
    )

    clean()
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldExpo = SceneExposureControl.exposureControl
    try
    (
        -------------------------------------------------- A: translucency maps
        (
            local cam = mkCam "SITestCamA" [0, -200, 40] [0, 0, 40]
            local chk = Checker color1:(color 255 40 20) color2:(color 255 230 40)
            chk.coords.U_Tiling = 4; chk.coords.V_Tiling = 4
            local p1 = plane name:"SITestLeafPbr" length:70 width:70 pos:[-45, 0, 40]
            rotate p1 (angleaxis 90 [1, 0, 0])
            p1.material = GPUPBRMaterial name:"SI Pbr Leaf" baseColor:(color 60 150 50) roughness:0.8 \
                              translucency:1.0 translucencyColor:white
            try (p1.material.translucencyMap = chk) catch (format "PBR translucencyMap: %\n" (getCurrentException()) to:out)
            local p2 = plane name:"SITestLeafStd" length:70 width:70 pos:[45, 0, 40]
            rotate p2 (angleaxis 90 [1, 0, 0])
            local sm = StandardMaterial name:"SI Std Leaf" diffuse:(color 60 150 50)
            try (sm.shaderByName = "Translucent Shader") catch (format "shaderByName: %\n" (getCurrentException()) to:out)
            format "Translucent Shader props: %\n" (getPropNames sm) to:out
            try (sm.translucentColor = white) catch ()
            local done = false
            for pn in #(#translucentColorMap, #translucent_Color_map) where not done do
                try (setProperty sm pn (copy chk); done = true; format "map via %\n" pn to:out) catch ()
            for pn in #(#translucentColorMapEnable, #translucent_Color_mapEnable) do try (setProperty sm pn true) catch ()
            if not done do
                for i = 1 to sm.numsubs do try ( if matchPattern (getSubTexmapSlotName sm i) pattern:"*ranslucent*" do
                    ( setSubTexmap sm i (copy chk); done = true; format "map via subtexmap %\n" i to:out ) ) catch ()
            p2.material = sm
            -- Light from behind (the camera sees the unlit side).
            TargetDirectionallight name:"SITestBackSun" pos:[0, 300, 120] castShadows:true hotspot:300 falloff:400 \
                target:(targetObject name:"SITestBackSun.Target" pos:[0, 0, 40])
            shot cam outDir "si_transl"
            clean()
        )
        -------------------------------------------------- B: glowing bar on a rough metal floor
        (
            local cam = glossyScene()
            shot cam outDir "si_glossy"
            -------------------------------------------------- D: exposure controls
            local tried = #()
            for nm in #("Logarithmic_Exposure_Control", "Automatic_Exposure_Control") do
            (
                local cls = execute nm
                if cls != undefined then
                (
                    SceneExposureControl.exposureControl = cls()
                    format "exposure % props: %\n" nm (getPropNames SceneExposureControl.exposureControl) to:out
                    shot cam outDir (if nm[1] == "L" then "si_expo_log" else "si_expo_auto")
                )
                else format "no class %\n" nm to:out
            )
            SceneExposureControl.exposureControl = oldExpo
            clean()
        )
        -------------------------------------------------- C: photometric rectangle light
        (
            floorP 600 (StandardMaterial name:"SI Grey" diffuse:(color 180 180 180))
            local bx = box name:"SITestBox" length:30 width:30 height:30 pos:[60, 20, 0]
            bx.material = StandardMaterial name:"SI Box" diffuse:(color 180 120 80)
            local fl = Free_Light name:"SITestPanel" pos:[0, 0, 60]
            format "Free_Light props: %\n" (getPropNames fl) to:out
            local ok = false
            for ty in #(#Free_Area, #Free_Rectangle, #Free_rectangle) where not ok do
                try (fl.type = ty; ok = true; format "type %\n" ty to:out) catch ()
            for pn in #(#light_length, #length) do try (setProperty fl pn 120) catch ()
            for pn in #(#light_width, #width) do try (setProperty fl pn 120) catch ()
            try (format "distribution before: %\n" fl.distribution to:out) catch ()
            try (fl.distribution = 2) catch ()   -- 2 = Uniform Diffuse
            try (format "distribution now: %\n" fl.distribution to:out) catch ()
            try (fl.castShadows = true) catch ()
            local cam = mkCam "SITestCamC" [0, -260, 160] [0, 0, 0] fov:55
            shot cam outDir "si_area"
            clean()
        )
        -------------------------------------------------- E: bokeh, per-camera f-stop
        (
            floorP 2000 (StandardMaterial name:"SI Dark" diffuse:(color 40 40 45))
            local sub = teapot name:"SITestSubject" radius:12 pos:[0, 0, 0]
            sub.material = StandardMaterial name:"SI Subject" diffuse:(color 200 60 50)
            for i = 1 to 9 do
            (
                local s = sphere name:("SITestBulb" + i as string) radius:1.5 pos:[-160 + i * 32, 600, 30 + 25 * (mod i 3)]
                s.material = GPUPBRMaterial name:("SI Bulb" + i as string) baseColor:black \
                                 emissionColor:(color 255 (150 + i * 10) 80) emissionStrength:40
            )
            omniLight name:"SITestKey" pos:[-80, -120, 120] multiplier:1.0
            local cam = mkCam "SITestCamE" [0, -110, 15] [0, 0, 8] fov:30
            local fx = undefined
            for c in MPassCamEffect.classes where matchPattern (c as string) pattern:"*ental*" do fx = c
            format "mr DOF class: %\n" fx to:out
            if fx != undefined do
            (
                cam.mpassEffect = fx()
                format "mr DOF props: %\n" (getPropNames cam.mpassEffect) to:out
                try (cam.mpassEffect.f_Stop = 1.4) catch (format "fStop: %\n" (getCurrentException()) to:out)
                cam.mpassEnabled = true
            )
            shot cam outDir "si_bokeh"
            clean()
        )
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    try (SceneExposureControl.exposureControl = oldExpo) catch ()
    clean()
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    grRestore()
    close out
)
