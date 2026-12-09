-- Photometric light over a grey Standard floor, GPU Render against Scanline,
-- for each distribution (0 uniform spherical, 1 spotlight, 2 uniform
-- diffuse, 3 web with tests\data\spot60.ies), light 160 units up aiming down.
-- Prints the floor value right under the light and the image mean for both.
(
    resetMaxFile #noPrompt
    SceneExposureControl.exposureControl = undefined
    local fl = plane length:800 width:800
    fl.material = StandardMaterial diffuse:(color 128 128 128) specularLevel:0
    local tg = targetObject pos:[0, 0, 0]
    local lt = Target_Light pos:[0, 0, 160] target:tg castShadows:false
    local cam = Targetcamera fov:60 pos:[0, -300, 300] target:(targetObject pos:[0, 0, 0])
    local cases = if IESCases != undefined then IESCases else #(0, 1, 2, 3)
    for d in cases do
    (
        try (lt.distribution = d) catch (format "distribution %: %\n" d (getCurrentException()))
        if d == 3 do try (lt.webFile = GR_TESTS + @"data\spot60.ies") catch (format "webFile: %\n" (getCurrentException()))
        for r in #(#gpu, #scan) do
        (
            renderers.current = if r == #gpu then GPU_Render() else Default_Scanline_Renderer()
            local bm = render camera:cam outputSize:[200, 150] vfb:false quiet:true
            local mean = 0.0
            for y = 0 to 149 do for p in (getPixels bm [0, y] 200) do mean += p.r
            local c = (getPixels bm [100, 75] 1)[1]
            format "ies_check: distribution % % centre % mean %\n" d r c.r (mean / 30000)
            close bm
        )
    )
)
