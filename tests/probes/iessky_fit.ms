-- IES Sky with Scanline + Light Tracer (Max's own sky) against GPU Render:
-- a grey box (diffuse 180) on a black ground, an IES Sun low in the east
-- (20 degrees up) and an IES Sky; the box's top and four sides are each
-- seen by a camera straight on. Prints each face's centre (sky cover 0,
-- 0.5 and 1) to output\iessky_<renderer>.txt. Set ISUseGPU = true for
-- GPU Render (global illumination on).
(
    local outDir = GR_TESTS + @"output\"
    local existing = objects as array
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local oldR = renderers.current, oldRad = SceneRadiosity.radiosity, oldExp = SceneExposureControl.exposureControl
    local useGpu = ISUseGPU == true
    local f = createFile (outDir + (if useGpu then "iessky_gpu.txt" else "iessky_scan.txt"))
    try
    (
        SceneExposureControl.exposureControl = undefined
        local bx = box name:"ISTestBox" width:100 length:100 height:100 pos:[0, 0, 0]
        bx.material = StandardMaterial name:"IS Grey" diffuse:(color 180 180 180) specularLevel:0
        local gr = plane name:"ISTestGround" length:4000 width:4000 pos:[0, 0, 0]
        gr.material = StandardMaterial name:"IS Black" diffuse:black specularLevel:0
        -- sun 20 degrees up in the east (+x), shining towards -x
        local sun = IES_Sun name:"ISTestSun" pos:[1000 * cos 20, 0, 1000 * sin 20 + 50]
        sun.dir = [-cos 20, 0, -sin 20]
        local sky = IES_Sky name:"ISTestSky" pos:[0, 0, 400]
        -- daylight is in lux: scaled down so the image stays in range
        local sc = if ISScale != undefined then ISScale else 0.001
        sun.multiplier = sc; sky.multiplier = sc
        local cams = #(#("top", [0, 0, 600], [0, 0, 100]), #("east", [600, 0, 50], [50, 0, 50]), #("west", [-600, 0, 50], [-50, 0, 50]),
                       #("north", [0, 600, 50], [0, 50, 50]), #("south", [0, -600, 50], [0, -50, 50]))
        if useGpu then
        (
            renderers.current = GPU_Render()
            SceneRadiosity.radiosity = undefined
        )
        else
        (
            renderers.current = Default_Scanline_Renderer()
            local lt = Light_Tracer()
            lt.rays = 500; lt.bounces = 0; lt.sky_lights_on = true; lt.sky_lights = 1.0
            SceneRadiosity.radiosity = lt
        )
        for cover in #(0.0, 0.5, 1.0) do
        (
            sky.sky_cover = cover
            for c in cams do
            (
                local cam = Targetcamera name:"ISTestCam" fov:10 pos:c[2] target:(targetObject name:"ISTestCam.Target" pos:c[3])
                local bm = render camera:cam outputSize:[64, 64] vfb:false outputHDRbitmap:true
                local s = [0, 0, 0], n = 0
                for y = 24 to 40 do for x = 24 to 40 do ( local p = (getPixels bm [x, y] 1)[1]; s += [p.r, p.g, p.b]; n += 1 )
                format "cover % % % \n" cover c[1] (s / n) to:f
                close bm
                delete cam
            )
        )
    )
    catch ( format "iessky_fit: %\n" (getCurrentException()) to:f; format "iessky_fit: %\n" (getCurrentException()) )
    close f
    delete (for o in objects where findItem existing o == 0 collect o)
    unhide hideList
    renderers.current = oldR; SceneRadiosity.radiosity = oldRad; SceneExposureControl.exposureControl = oldExp
)
