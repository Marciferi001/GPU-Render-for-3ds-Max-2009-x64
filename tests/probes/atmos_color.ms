-- Atmosphere Shadows' Color Amount in Scanline: run atmosphere_test first
-- with ATOnly = #("vol") and ATKeep = true. Prints two lit hill pixels.
(
    local cam = $ATTestCam, sun = $ATTestSun, a = getAtmospheric 1
    renderers.current = Default_Scanline_Renderer()
    a.Uniformity = 1.0; a.Density = 0.2
    fn px tag =
    (
        local bm = render camera:cam outputSize:[640, 360] vfb:false
        format "% % %\n" tag (getPixels bm [173, 150] 1)[1] (getPixels bm [420, 170] 1)[1]
        close bm
    )
    local fc = a.fog_color
    for c in #(fc, red, white) do
    (
        a.fog_color = c
        format "fog colour %\n" c
        sun.atmosShadows = false; px "  no atmos shadows"
        sun.atmosShadows = true
        for amt in #(0.0, 50.0, 100.0) do ( sun.atmosColorAmt = amt; px ("  colour amount " + amt as string) )
        sun.atmosColorAmt = 100.0; sun.atmosOpacity = 50.0; px "  opacity 50"; sun.atmosOpacity = 100.0
    )
    a.fog_color = fc
    sun.on = false; px "sun off"; sun.on = true
    a.Density = 0.0; px "density 0"
)
