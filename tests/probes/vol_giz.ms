-- Volume Fog in a sphere gizmo, Scanline against GPU Render: run
-- atmosphere_test first with ATOnly = #("volgiz") and ATKeep = true.
-- Prints the fog share (red channel, sky 110 -> fog 190) at sky points.
(
    local cam = $ATTestCam, a = getAtmospheric 1, gpu = GPU_Render()
    fn px tag gpu =
    (
        local res = #()
        for r in #(Default_Scanline_Renderer(), gpu) do
        (
            renderers.current = r
            local bm = render camera:cam outputSize:[640, 360] vfb:false
            local s = ""
            for p in #([320, 20], [320, 60], [250, 100], [400, 100], [200, 40]) do
                s += formattedPrint (((getPixels bm p 1)[1].r - 110) / 80.0) format:"6.3f"
            append res s
            close bm
        )
        format "% scan% | gpu%\n" tag res[1] res[2]
    )
    a.Soften_Gizmo_Edges = 0.0
    for d in #(0.25, 0.5, 1.0, 2.0, 3.0) do ( a.Density = d; px ("soften 0, density " + d as string) gpu )
    a.Density = 3.0; a.Soften_Gizmo_Edges = 0.2
)
