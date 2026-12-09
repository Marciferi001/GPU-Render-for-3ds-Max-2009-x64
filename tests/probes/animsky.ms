-- Animated time of day across sunrise: $Daylight01 (tests\scenes\daylight_ies.max)
-- with Solar_Time keyed 3, 4, 5, 6, 7 on frames 0-4 (the sun crosses the
-- horizon between 4 and 5 at the scene's latitude). Renders frames 0-4 as one
-- animation (GPU Render with GI when ISUseGPU = true, else Scanline + Light
-- Tracer) and writes each frame's centre average of the box top and of a wall
-- to output\animsky_<renderer>.txt (ASSingle = true: each frame rendered on
-- its own, animsky_<renderer>1.txt). Sun colour 4,4,4 and sky x0.05 keep Scanline below 255.
(
    local outDir = GR_TESTS + @"output\"
    local existing = objects as array
    local d = $Daylight01
    local oldR = renderers.current, oldRad = SceneRadiosity.radiosity, oldExp = SceneExposureControl.exposureControl
    local useGpu = ISUseGPU == true
    local tag = (if useGpu then "gpu" else "scan") + (if ASSingle == true then "1" else "")
    local f = createFile (outDir + "animsky_" + tag + ".txt")
    try
    (
        SceneExposureControl.exposureControl = undefined
        d.sun.color = color 4 4 4; d.sky.multiplier = 0.05
        local bx = box name:"ASTestBox" width:100 length:100 height:100 pos:[0, 0, 0]
        bx.material = StandardMaterial name:"AS Grey" diffuse:(color 180 180 180) specularLevel:0
        local gr = plane name:"ASTestGround" length:4000 width:4000 pos:[0, 0, 0]
        gr.material = StandardMaterial name:"AS Black" diffuse:black specularLevel:0
        local cam = Targetcamera name:"ASTestCam" fov:30 pos:[300, -300, 300] target:(targetObject name:"ASTestCam.Target" pos:[0, 0, 50])
        with animate on ( for i = 0 to 4 do at time i d.controller.Solar_Time = 3.0 + i )
        if useGpu then ( renderers.current = GPU_Render(); GPURender.setOption "gi" 1; SceneRadiosity.radiosity = undefined )
        else
        (
            renderers.current = Default_Scanline_Renderer()
            local lt = Light_Tracer()
            lt.rays = 500; lt.bounces = 0; lt.sky_lights_on = true; lt.sky_lights = 1.0
            SceneRadiosity.radiosity = lt
        )
        local base = outDir + "animsky_" + tag + "_.tga"
        -- ASSingle = true: each frame as its own render (no animation features)
        if ASSingle == true then
            for i = 0 to 4 do render camera:cam frame:i outputSize:[128, 128] outputFile:(outDir + "animsky_" + tag + "_" + ("000" + i as string) + ".tga") vfb:false quiet:true
        else
            render camera:cam fromframe:0 toframe:4 outputSize:[128, 128] outputFile:base vfb:false quiet:true
        for i = 0 to 4 do
        (
            local fname = outDir + "animsky_" + tag + "_" + ("000" + i as string) + ".tga"
            local bm = openBitmap fname
            if bm == undefined then format "frame % missing %\n" i fname to:f
            else
            (
                at time i ( format "frame % time % altitude % " i d.controller.Solar_Time (asin ((d.transform.row3).z)) to:f )
                -- top of the box, its south (left) and east (right) walls
                for p in #(#("top", [64, 44]), #("south", [46, 76]), #("east", [82, 76])) do
                (
                    local s = 0.0, n = 0
                    for y = p[2].y - 3 to p[2].y + 3 do for x = p[2].x - 3 to p[2].x + 3 do ( local c = (getPixels bm [x, y] 1)[1]; s += c.g; n += 1 )
                    format "% % " p[1] (s / n) to:f
                )
                format "\n" to:f
                close bm
            )
        )
    )
    catch ( format "animsky: %\n" (getCurrentException()) to:f; format "animsky: %\n" (getCurrentException()) )
    close f
    deleteKeys d.controller #allKeys
    delete (for o in objects where findItem existing o == 0 collect o)
    renderers.current = oldR; SceneRadiosity.radiosity = oldRad; SceneExposureControl.exposureControl = oldExp
)
