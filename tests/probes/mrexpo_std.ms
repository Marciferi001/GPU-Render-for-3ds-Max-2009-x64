-- mr Photographic Exposure Control (EV 15) with standard lights only: a
-- white plane lit straight on by a direct light (multipliers 1 .. 1000),
-- mental ray vs GPU Render. Prints the centre pixel of each.
-- MSPhotometric = true: a photometric point light (Free_Light) 100 units
-- above instead, intensity x the multiplier; MSEV: exposure value (15).
(
    resetMaxFile #noPrompt
    local pl = plane length:200 width:200 pos:[0, 0, 0]
    pl.material = StandardMaterial diffuse:white specularLevel:0
    local lt = if MSPhotometric == true then Free_Light pos:[0, 0, 100] castShadows:false else directionalLight pos:[0, 0, 500] castShadows:false
    local i0 = if MSPhotometric == true then lt.intensity else 1.0
    local cam = Targetcamera fov:20 pos:[0, 0, 300] target:(targetObject pos:[0, 0, 0])
    SceneExposureControl.exposureControl = mr_Photographic_Exposure_Control exposure_value:(if MSEV != undefined then MSEV else 15.0)
    for m in #(1.0, 10.0, 100.0, 1000.0) do
    (
        if MSPhotometric == true then lt.intensity = i0 * m else lt.multiplier = m
        local v = #()
        for r in #(#mr, #gpu) do
        (
            renderers.current = if r == #mr then mental_ray_renderer() else GPU_Render()
            if r == #mr do renderers.current.FinalGatherEnable2 = false
            local bm = render camera:cam outputSize:[16, 16] vfb:false outputHDRbitmap:true quiet:true
            local p = (getPixels bm [8, 8] 1)[1]
            append v ((p.g / 255.0) as string)
            close bm
        )
        format "mrexpo_std: multiplier % mental ray % GPU %\n" m v[1] v[2]
    )
)
