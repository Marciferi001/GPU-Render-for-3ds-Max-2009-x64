-- Volume Fog average density against Uniformity, Scanline and GPU Render:
-- run atmosphere_test first with ATOnly = #("volgiz") and ATKeep = true.
-- Prints the mean fog share (red channel, sky 110 -> fog 190) over a grid
-- of sky pixels inside the gizmo, soften 0, density 1.
(
    local cam = $ATTestCam, a = getAtmospheric 1, gpu = GPU_Render()
    a.Soften_Gizmo_Edges = 0.0; a.Density = 1.0
    for nt in #(0, 1, 2) do
    (
        a.Noise_Type = nt
        for u in #(-0.3, -0.15, 0.0, 0.15, 0.3, 0.5, 0.75, 1.0) do
        (
            a.Uniformity = u
            local res = #()
            for r in #(Default_Scanline_Renderer(), gpu) do
            (
                renderers.current = r
                local bm = render camera:cam outputSize:[640, 360] vfb:false
                local s = 0.0, n = 0
                for y = 10 to 100 by 10 do for x = 150 to 500 by 10 do ( s += ((getPixels bm [x, y] 1)[1].r - 110) / 80.0; n += 1 )
                append res (s / n)
                close bm
            )
            format "type % uniformity % scan % gpu %\n" nt u res[1] res[2]
        )
    )
    a.Noise_Type = 0; a.Uniformity = 0.3; a.Density = 3.0; a.Soften_Gizmo_Edges = 0.2
)
