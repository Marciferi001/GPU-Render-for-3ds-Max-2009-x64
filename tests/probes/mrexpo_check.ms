-- mr Photographic Exposure Control (EV 15) with Scanline, mental ray and GPU
-- Render on tests\scenes\daylight_mr.max (noon, grey box): prints the
-- brightest pixel of each render, to see which renderers apply it.
(
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    $Daylight01.controller.Solar_Time = 12.0
    local bx = box width:100 length:100 height:100 pos:[0, 0, 0]
    bx.material = StandardMaterial diffuse:(color 180 180 180) specularLevel:0
    local cam = Targetcamera fov:40 pos:[260, -300, 220] target:(targetObject pos:[0, 0, 40])
    for e in #(false, true) do for r in #(#scan, #mr, #gpu) do
    (
        SceneExposureControl.exposureControl = if e then (mr_Photographic_Exposure_Control exposure_value:15.0) else undefined
        renderers.current = case r of ( #scan: Default_Scanline_Renderer(); #mr: mental_ray_renderer(); #gpu: GPU_Render() )
        local bm = render camera:cam outputSize:[160, 120] vfb:false outputHDRbitmap:true quiet:true
        local mx = 0.0
        for y = 0 to 119 do for p in (getPixels bm [0, y] 160) do mx = amax #(mx, p.g / 255.0)
        format "mrexpo_check: exposure % % brightest green %\n" e r mx
        close bm
    )
)
