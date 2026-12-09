-- Volume Fog and lighting in Scanline: renders the atmosphere_test "vol"
-- scene (run it first with ATOnly = #("vol") and ATKeep = true) with
-- variations and prints two hill pixels.
(
    local cam = $ATTestCam, sun = $ATTestSun, a = getAtmospheric 1
    renderers.current = Default_Scanline_Renderer()
    fn px tag =
    (
        local bm = render camera:cam outputSize:[640, 360] vfb:false
        format "% % % %\n" tag (getPixels bm [173, 150] 1)[1] (getPixels bm [420, 170] 1)[1] (getPixels bm [320, 300] 1)[1]
        close bm
    )
    format "atmosShadows % opacity % colorAmt %\n" sun.atmosShadows sun.atmosOpacity sun.atmosColorAmt
    px "as is"
    sun.atmosShadows = not sun.atmosShadows; px "atmos toggled"; sun.atmosShadows = not sun.atmosShadows
    sun.on = false; a.Density = 0.0; px "dens0 sun off"; a.Density = 0.5; sun.on = true
    a.Fog_Background = 0; px "no fog bg"; a.Fog_Background = 1
    a.Uniformity = 1.0; px "uniform 1"; a.Uniformity = 0.2
    local fc = a.fog_color
    a.fog_color = white; px "white fog"; a.fog_color = fc
    local hm = $ATTestHill1.material, si = hm.selfIllumAmount
    hm.selfIllumAmount = 100; px "hill selfillum"; hm.selfIllumAmount = si
    a.Exponential = 1; px "expo"; a.Exponential = 0
)
