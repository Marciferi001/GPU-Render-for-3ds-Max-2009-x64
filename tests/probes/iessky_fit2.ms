-- IES Sky inside a Daylight system ($Daylight01, with IES Sun and IES Sky;
-- make it in the UI: Create > Systems > Daylight System, then set
-- $Daylight01.sun = IES_Sun() and .sky = IES_Sky() and delete the old nodes;
-- or open tests\scenes\daylight_ies.max, which has it),
-- Scanline + Light Tracer (no bounces) or GPU Render (ISUseGPU = true): a
-- grey box (diffuse 180) on a black ground. For solar times 7, 9, 12 and
-- sky covers 0, 0.5, 1, prints the sun's altitude and the centres of the
-- box's top (sun + sky), north face (sky only at these times) and west
-- face, to output\iessky2_<renderer><ISTag>.txt. Multipliers 0.01 (lux).
-- Each face: green, then red and blue. Options: ISCovers (array of sky
-- covers), ISSunMult (sun multiplier, e.g. 0.0008 keeps Scanline below 255),
-- ISTag (file name suffix), ISTimes (array of solar times).
(
    local outDir = GR_TESTS + @"output\"
    local existing = objects as array
    local d = $Daylight01
    local oldR = renderers.current, oldRad = SceneRadiosity.radiosity, oldExp = SceneExposureControl.exposureControl
    local useGpu = ISUseGPU == true
    local tag = if ISTag == undefined then "" else ISTag
    local f = createFile (outDir + (if useGpu then "iessky2_gpu" else "iessky2_scan") + tag + ".txt")
    local covers = if ISCovers == undefined then #(0.0, 0.5, 1.0) else ISCovers
    local times = if ISTimes == undefined then #(7.0, 9.0, 12.0) else ISTimes
    try
    (
        SceneExposureControl.exposureControl = undefined
        d.sun.multiplier = (if ISSunMult == undefined then 0.01 else ISSunMult); d.sky.multiplier = 0.01
        local bx = box name:"ISTestBox" width:100 length:100 height:100 pos:[0, 0, 0]
        bx.material = StandardMaterial name:"IS Grey" diffuse:(color 180 180 180) specularLevel:0
        local gr = plane name:"ISTestGround" length:4000 width:4000 pos:[0, 0, 0]
        gr.material = StandardMaterial name:"IS Black" diffuse:black specularLevel:0
        local cams = #(#("top", [0, 0, 600], [0, 0, 100]), #("north", [0, 600, 50], [0, 50, 50]), #("west", [-600, 0, 50], [-50, 0, 50]),
                       #("east", [600, 0, 50], [50, 0, 50]), #("south", [0, -600, 50], [0, -50, 50]))
        -- ISSunOff = true: the sun switched off (the sky still follows its position)
        if ISSunOff == true do d.sun.on = false
        if useGpu then ( renderers.current = GPU_Render(); GPURender.setOption "gi" 1; SceneRadiosity.radiosity = undefined )
        else
        (
            renderers.current = Default_Scanline_Renderer()
            local lt = Light_Tracer()
            lt.rays = 500; lt.bounces = 0; lt.sky_lights_on = true; lt.sky_lights = 1.0
            SceneRadiosity.radiosity = lt
        )
        for tm in times do for cover in covers do
        (
            d.controller.Solar_Time = tm
            d.controller.Sky_Cover = cover
            local dir = -d.transform.row3
            format "time % cover % altitude % dir % " tm cover (asin (-dir.z)) dir to:f
            for c in cams do
            (
                local cam = Targetcamera name:"ISTestCam" fov:10 pos:c[2] target:(targetObject name:"ISTestCam.Target" pos:c[3])
                local bm = render camera:cam outputSize:[64, 64] vfb:false outputHDRbitmap:true
                local s = 0.0, sr = 0.0, sb = 0.0, n = 0
                for y = 24 to 40 do for x = 24 to 40 do ( local p = (getPixels bm [x, y] 1)[1]; s += p.g; sr += p.r; sb += p.b; n += 1 )
                format "% % % % " c[1] (s / n) (sr / n) (sb / n) to:f
                close bm
                delete cam
            )
            format "\n" to:f
        )
    )
    catch ( format "iessky_fit2: %\n" (getCurrentException()) to:f; format "iessky_fit2: %\n" (getCurrentException()) )
    close f
    try (d.sun.on = true) catch ()
    delete (for o in objects where findItem existing o == 0 collect o)
    renderers.current = oldR; SceneRadiosity.radiosity = oldRad; SceneExposureControl.exposureControl = oldExp
)
