-- mr Sky lighting, pictures: tests\scenes\daylight_mr.max with the grey box
-- on a black ground (as mrsun_fit.ms), sun off, solar time 12, haze 0.
-- Renders a perspective view with mental ray (final gather off, then on)
-- and GPU Render (GI on) to output\mrfg_<name>.tga (tone mapped by
-- MFScale: value x MFScale) and .hdr. Option MFExposure = true adds an mr
-- Photographic Exposure Control (EV 15) to the mental ray renders.
(
    local outDir = GR_TESTS + @"output\"
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    local d = $Daylight01
    -- MFTime / MFHaze: solar time and haze (default 12, 0); MFTag names the
    -- outputs mrfg_<name>_<tag>.hdr.
    d.controller.Solar_Time = if MFTime != undefined then MFTime else 12.0
    d.sky.Haze = if MFHaze != undefined then MFHaze else 0.0
    d.sun.on = (MFSunOn == true) -- MFSunOn: keep the mr Sun light on
    local bx = box width:100 length:100 height:100 pos:[0, 0, 0]
    bx.material = StandardMaterial name:"MF Grey" diffuse:(color 180 180 180) specularLevel:0
    local gr = plane length:4000 width:4000 pos:[0, 0, 0]
    gr.material = StandardMaterial name:"MF Black" diffuse:black specularLevel:0
    local cam = Targetcamera fov:40 pos:[260, -300, 220] target:(targetObject pos:[0, 0, 40])
    SceneExposureControl.exposureControl = if MFExposure == true then (mr_Photographic_Exposure_Control exposure_value:15.0) else undefined
    local runs = #(#("mr_nofg", 0), #("mr_fg", 1), #("gpu", 2))
    -- MFVariant: "skyoff" = mr Sky light off (the environment still lights
    -- through final gather); "envoff" = no environment map (the mr Sky light
    -- alone). Renders only the final gather run, as mrfg_mr_fg_<variant>.
    if MFVariant == "skyoff" do d.sky.on = false
    if MFVariant == "envoff" do environmentMap = undefined
    if MFVariant != undefined do runs = #(#("mr_fg_" + MFVariant, 1))
    for r in runs do
    (
        if r[2] == 2 then ( renderers.current = GPU_Render(); GPURender.setOption "gi" 1; if MFExposure != true do SceneExposureControl.exposureControl = undefined )
        else ( renderers.current = mental_ray_renderer(); renderers.current.FinalGatherEnable2 = (r[2] == 1) )
        local bm = render camera:cam outputSize:[320, 240] vfb:false outputHDRbitmap:true quiet:true
        bm.filename = outDir + "mrfg_" + r[1] + (if MFTag != undefined then "_" + MFTag else "") + ".hdr"; save bm; close bm
    )
)
