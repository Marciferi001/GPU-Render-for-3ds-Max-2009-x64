-- mr Physical Sky as seen by the camera (tests\scenes\daylight_mr.max: a
-- Daylight system with mr Sun and mr Sky, mr Physical Sky as the
-- environment). For each solar time in MSTimes and haze in MSHaze, renders a
-- narrow view (fov 3, 8 x 8) of the background in 40 directions (compass
-- 0, 45, ... 315 degrees from north; heights 4, 15, 30, 50, 80 degrees) with
-- mental ray, or GPU Render when MSUseGPU = true, and writes the average
-- colour of each to output\mrsky_<renderer><MSTag>.txt, plus the sun's
-- direction. No exposure control; values are HDR x 255.
-- Options: MSEls (heights, e.g. #(-30, -10, 4, 15, 30, 50, 80)), MSRed
-- (Red/Blue Tint), MSSat (Saturation), MSMult (mr Sky Multiplier).
(
    local outDir = GR_TESTS + @"output\"
    local d = $Daylight01
    local useGpu = MSUseGPU == true
    local times = if MSTimes == undefined then #(7.0, 9.0, 12.0) else MSTimes
    local hazes = if MSHaze == undefined then #(0.0, 5.0) else MSHaze
    local tag = if MSTag == undefined then "" else MSTag
    local els = if MSEls == undefined then #(4, 15, 30, 50, 80) else MSEls
    if MSRed != undefined do d.sky.Redness = MSRed
    if MSSat != undefined do d.sky.Saturation = MSSat
    if MSMult != undefined do d.sky.Multiplier = MSMult
    local f = createFile (outDir + (if useGpu then "mrsky_gpu" else "mrsky_mr") + tag + ".txt")
    format "settings redness % saturation % multiplier % horizonheight % horizonblur % ground % night %\n" d.sky.Redness d.sky.Saturation d.sky.Multiplier d.sky.HorizonHeight d.sky.HorizonBlur d.sky.GroundColor d.sky.NightColor to:f
    local oldR = renderers.current, oldExp = SceneExposureControl.exposureControl
    try
    (
        SceneExposureControl.exposureControl = undefined
        renderers.current = if useGpu then GPU_Render() else mental_ray_renderer()
        for tm in times do for hz in hazes do
        (
            d.controller.Solar_Time = tm
            d.sky.Haze = hz
            local sd = -d.transform.row3   -- light travels along this
            format "time % haze % sundir % altitude %\n" tm hz sd (asin (-sd.z)) to:f
            for el in els do
            (
                format "  el %:" el to:f
                for az in #(0, 45, 90, 135, 180, 225, 270, 315) do
                (
                    -- compass: 0 = north (+y), 90 = east (+x)
                    local dir = [sin az * cos el, cos az * cos el, sin el]
                    local cam = Targetcamera fov:3 pos:[0, 0, 0] target:(targetObject pos:(dir * 100))
                    local bm = render camera:cam outputSize:[8, 8] vfb:false outputHDRbitmap:true quiet:true
                    local s = [0, 0, 0]
                    for y = 0 to 7 do for c in (getPixels bm [0, y] 8) do s += [c.r, c.g, c.b]
                    s /= 64.0
                    format " %/%/%" s.x s.y s.z to:f
                    close bm
                    delete cam
                )
                format "\n" to:f
            )
        )
    )
    catch ( format "mrsky_fit: %\n" (getCurrentException()) to:f; format "mrsky_fit: %\n" (getCurrentException()) )
    close f
    renderers.current = oldR; SceneExposureControl.exposureControl = oldExp
)
