-- Bump from 2D maps (Gradient Ramp, Gradient, Checker, Tiles) on a flat plane, Scanline
-- against GPU Render: brightness across the middle row and column. output\bump2d.txt
(
    local out = createFile (GR_TESTS + @"output\bump2d.txt")
    fn prof b horiz = ( local r = #(); for i = 0 to 199 by 10 do ( local p = if horiz then (getPixels b [i, 100] 1)[1] else (getPixels b [100, i] 1)[1]; append r (p.r as integer) ); r )
    fn band b horiz base = ( local n = 0; for i = 2 to 197 do ( local p = if horiz then (getPixels b [i, 70] 1)[1] else (getPixels b [70, i] 1)[1]; if abs (p.r - base) > 12 do n += 1 ); n )
    for c in #(#("ramp", 60, 1.0, 100), #("ramp", 60, 2.0, 100), #("ramp", 60, 1.0, 20), #("ramp", 20, 1.0, 100), #("gradient", 60, 1.0, 100), #("checker", 60, 1.0, 100), #("checker", 60, 4.0, 100), #("checker", 20, 1.0, 100), #("checker", 60, 1.0, 20), #("tiles", 60, 1.0, 100), #("noise2d", 60, 1.0, 100)) do
    for r in #("scan", "gpu") do try
    (
        resetMaxFile #noPrompt
        backgroundColor = black
        local t = if c[1] == "ramp" then Gradient_Ramp() else if c[1] == "gradient" then gradient() else if c[1] == "checker" then checker() else if c[1] == "tiles" then bricks() else noise()
        if c[1] == "noise2d" do ( t.coords.coordType = 2; t.size = 0.2 )
        try ( t.coords.U_Tiling = c[3]; t.coords.V_Tiling = c[3] ) catch ()
        local m = StandardMaterial diffuse:(color 160 160 160) specularLevel:0 bumpMap:t bumpMapAmount:c[2]
        plane length:c[4] width:c[4] lengthsegs:1 widthsegs:1 mapcoords:true material:m
        targetDirectionalLight pos:[-100, -60, 120] target:(targetObject pos:[0, 0, 0]) castShadows:false hotspot:1000 falloff:1100
        local cam = targetCamera pos:[0, 0, c[4] * 1.0] fov:(2 * atan 0.5) target:(targetObject pos:[0, 0, 0])
        rotate cam (angleaxis 0 [0, 0, 1])
        renderers.current = if r == "scan" then Default_Scanline_Renderer() else GPU_Render()
        if r == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0 )
        local b = render camera:cam outputSize:[200, 200] vfb:false quiet:true
        local base = 0
        format "% % row % col % band % %\n" (c as string) r (prof b true) (prof b false) (band b true ((getPixels b [70, 70] 1)[1].r)) (band b false ((getPixels b [70, 70] 1)[1].r)) to:out
        b.filename = GR_TESTS + @"output\bh\b2d_" + c[1] + "_" + c[2] as string + "_" + c[3] as string + "_" + c[4] as string + "_" + r + ".png"; save b
        close b
    ) catch (format "% %: %\n" (c as string) r (getCurrentException()) to:out)
    resetMaxFile #noPrompt
    format "done\n" to:out
    close out
)
