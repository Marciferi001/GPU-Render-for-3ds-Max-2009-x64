-- mr Photographic Exposure Control curve, in mr Sun units: a plane facing
-- the mr Sun of tests\scenes\daylight_mr.max (noon, sky off, final gather
-- off), rendered by mental ray with and without the control, over a range
-- of sun multipliers and plane colours. Writes output\mrexpo_curve<MXTag>.txt:
-- "colour multiplier  plain r g b  exposed r g b".
-- MXProps: #(#(#name, value), ...) settings of the control; MXWhiteOnly:
-- the white plane only;
-- MXMults: the sun multipliers (default 10^-3 .. 10^1).
(
    local outDir = GR_TESTS + @"output\"
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    local d = $Daylight01
    d.controller.Solar_Time = 12.0
    d.sky.on = false
    environmentMap = undefined
    backgroundColor = black
    local sdir = normalize (getNodeByName "Sun01").transform.row3
    local f = createFile (outDir + "mrexpo_curve" + (if MXTag != undefined then MXTag else "") + ".txt")
    local pl = plane length:200 width:200
    pl.dir = sdir
    local mtl = StandardMaterial diffuse:white specularLevel:0
    pl.material = mtl
    local cam = Targetcamera fov:20 pos:(sdir * 400) target:(targetObject pos:[0, 0, 0])
    renderers.current = mental_ray_renderer()
    renderers.current.FinalGatherEnable2 = false
    local ctrl = mr_Photographic_Exposure_Control exposure_value:15.0
    if MXProps != undefined do for p in MXProps do setProperty ctrl p[1] p[2]
    format "props %\n" (for p in getPropNames ctrl collect #(p, getProperty ctrl p)) to:f
    local cols = if MXWhiteOnly == true then #(white) else #(white, color 255 0 0, color 0 255 0, color 0 0 255, color 255 128 64)
    local mults = if MXMults != undefined then MXMults else (for i = 0 to 20 collect 10.0 ^ (-3.0 + i * 0.2))
    for c in cols do for m in mults do
    (
        mtl.diffuse = c
        d.sun.skymult = m
        local v = #()
        for e in #(false, true) do
        (
            SceneExposureControl.exposureControl = if e then ctrl else undefined
            local bm = render camera:cam outputSize:[16, 16] vfb:false outputHDRbitmap:true quiet:true
            local p = (getPixels bm [8, 8] 1)[1]
            append v ([p.r, p.g, p.b] / 255.0)
            close bm
        )
        format "% % %  % % %  % % %\n" c m "" v[1].x v[1].y v[1].z v[2].x v[2].y v[2].z to:f
    )
    close f
    format "mrexpo_curve done\n"
)
