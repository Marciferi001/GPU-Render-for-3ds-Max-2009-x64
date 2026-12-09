-- mr Sun brightness and colour (tests\scenes\daylight_mr.max): a grey box
-- (diffuse 180) on a black ground, rendered with mental ray (final gather
-- off, so the mr Sky adds nothing) or GPU Render (MRUseGPU = true, GI off).
-- For each solar time in MRTimes and haze in MRHaze, writes the average
-- colour (HDR x 255) of the box's top and its four walls to
-- output\mrsun_<renderer><MRTag>.txt, with the sun's direction.
-- Options: MRSky = true: final gather on in mental ray and GI on in GPU
-- Render, so the mr Sky lights the box; MRSunOff = true: the mr Sun off.
(
    local outDir = GR_TESTS + @"output\"
    local existing = objects as array
    local d = $Daylight01
    local useGpu = MRUseGPU == true
    local times = if MRTimes == undefined then #(5.0, 6.0, 7.0, 9.0, 12.0) else MRTimes
    local hazes = if MRHaze == undefined then #(0.0, 2.0, 5.0, 10.0) else MRHaze
    local tag = if MRTag == undefined then "" else MRTag
    local f = createFile (outDir + (if useGpu then "mrsun_gpu" else "mrsun_mr") + tag + ".txt")
    local oldR = renderers.current, oldExp = SceneExposureControl.exposureControl
    try
    (
        SceneExposureControl.exposureControl = undefined
        local bx = box name:"MRTestBox" width:100 length:100 height:100 pos:[0, 0, 0]
        bx.material = StandardMaterial name:"MR Grey" diffuse:(color 180 180 180) specularLevel:0
        local gr = plane name:"MRTestGround" length:4000 width:4000 pos:[0, 0, 0]
        gr.material = StandardMaterial name:"MR Black" diffuse:black specularLevel:0
        local cams = #(#("top", [0, 0, 600], [0, 0, 100]), #("north", [0, 600, 50], [0, 50, 50]), #("west", [-600, 0, 50], [-50, 0, 50]),
                       #("east", [600, 0, 50], [50, 0, 50]), #("south", [0, -600, 50], [0, -50, 50]))
        local sky = MRSky == true
        if MRSunOff == true do d.sun.on = false
        if useGpu then ( renderers.current = GPU_Render(); GPURender.setOption "gi" (if sky then 1 else 0) )
        else
        (
            renderers.current = mental_ray_renderer()
            try (renderers.current.FinalGatherEnable2 = sky) catch (format "mrsun_fit: could not set final gather\n" to:f)
        )
        for tm in times do for hz in hazes do
        (
            d.controller.Solar_Time = tm
            d.sky.Haze = hz
            local sd = -d.transform.row3
            format "time % haze % sundir % altitude %\n" tm hz sd (asin (-sd.z)) to:f
            for c in cams do
            (
                local cam = Targetcamera name:"MRTestCam" fov:10 pos:c[2] target:(targetObject name:"MRTestCam.Target" pos:c[3])
                local bm = render camera:cam outputSize:[32, 32] vfb:false outputHDRbitmap:true quiet:true
                local s = [0, 0, 0], n = 0
                for y = 12 to 20 do for p in (getPixels bm [12, y] 9) do ( s += [p.r, p.g, p.b]; n += 1 )
                s /= n
                format "  % %/%/%\n" c[1] s.x s.y s.z to:f
                close bm
                delete cam
            )
        )
    )
    catch ( format "mrsun_fit: %\n" (getCurrentException()) to:f; format "mrsun_fit: %\n" (getCurrentException()) )
    close f
    try (d.sun.on = true) catch ()
    delete (for o in objects where findItem existing o == 0 collect o)
    renderers.current = oldR; SceneExposureControl.exposureControl = oldExp
)
