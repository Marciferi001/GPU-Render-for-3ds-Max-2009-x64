-- mr Physical Sky around the sun: tests\scenes\daylight_mr.max, sun light
-- off, camera at the origin looking at the sun (fov 90). Renders mental ray
-- and GPU Render to output\mrsun_view_<mr|gpu>_<tag>.hdr. Options: MVTime,
-- MVHaze (default 12, 0), MVTag.
(
    local outDir = GR_TESTS + @"output\"
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    local d = $Daylight01
    d.controller.Solar_Time = if MVTime != undefined then MVTime else 12.0
    d.sky.Haze = if MVHaze != undefined then MVHaze else 0.0
    local sdir = normalize (getNodeByName "Sun01").transform.row3 -- towards the sun (lights shine down their -Z)
    d.sun.on = false
    local cam = Targetcamera fov:90 pos:[0, 0, 0] target:(targetObject pos:(sdir * 1000))
    SceneExposureControl.exposureControl = undefined
    local tag = if MVTag != undefined then "_" + MVTag else ""
    for k in #("mr", "gpu") do
    (
        if k == "gpu" then renderers.current = GPU_Render()
        else ( renderers.current = mental_ray_renderer(); renderers.current.FinalGatherEnable2 = false )
        local bm = render camera:cam outputSize:[200, 200] vfb:false outputHDRbitmap:true quiet:true
        bm.filename = outDir + "mrsun_view_" + k + tag + ".hdr"; save bm; close bm
    )
    format "sun dir %\n" sdir
)
