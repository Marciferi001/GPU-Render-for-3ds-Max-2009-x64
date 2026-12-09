-- Normal render of camera ASCam3 to output\as_case_<ASProd>.png (for
-- activeshade_cases.ms); ASScan = true: also Scanline, to ..._scan.png.
(
    local bm = render camera:$ASCam3 outputSize:[640, 480] vfb:false quiet:true
    bm.filename = GR_TESTS + @"output\as_case_" + ASProd + ".png"; save bm; close bm
    if ASScan == true do
    (
        local old = renderers.current
        renderers.current = Default_Scanline_Renderer()
        bm = render camera:$ASCam3 outputSize:[640, 480] vfb:false quiet:true
        bm.filename = GR_TESTS + @"output\as_case_" + ASProd + "_scan.png"; save bm; close bm
        renderers.current = old
    )
    format "as_prod: %\n" ASProd
)
