-- Render elements under the mr Photographic Exposure Control (EV 15), mr
-- Sun and mr Sky (tests\scenes\daylight_mr.max, grey box on a grey ground): mental ray (final gather off) against GPU Render (GI off). Saves
-- output\mre_<renderer>_<element>.hdr and the beauty, and lists them
-- in output\mre_out.txt (compare the .hdr means). Max saves these elements 8-bit and the
-- sun saturates them: use mrexpo_elements2.ms (a dim photometric light) to compare.
(
    local outDir = GR_TESTS + @"output\"
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    local d = $Daylight01
    d.controller.Solar_Time = 12.0
    d.sky.Haze = 0.0
    d.sun.on = true
    -- MRESunMult: sun and sky multiplier (the element images are 8-bit:
    -- keep them below 1)
    local mlt = if MRESunMult != undefined then MRESunMult else 1.0
    try (d.sun.multiplier = mlt) catch (format "no sun multiplier\n")
    try (d.sky.multiplier = mlt) catch (format "no sky multiplier\n")
    local bx = box width:100 length:100 height:100 pos:[0, 0, 0]
    bx.material = StandardMaterial name:"MRE Grey" diffuse:(color 180 180 180) specularLevel:0
    local gr = plane length:4000 width:4000 pos:[0, 0, 0]
    gr.material = StandardMaterial name:"MRE Ground" diffuse:(color 90 90 90) specularLevel:0
    local cam = Targetcamera fov:40 pos:[260, -300, 220] target:(targetObject pos:[0, 0, 40])
    SceneExposureControl.exposureControl = mr_Photographic_Exposure_Control exposure_value:15.0
    local re = maxOps.GetCurRenderElementMgr()
    re.RemoveAllRenderElements()
    local kinds = #("Diffuse", "Specular")
    re.AddRenderElement (Diffuse elementName:"Diffuse")
    re.AddRenderElement (Specular elementName:"Specular")
    re.SetElementsActive true
    local f = createFile (outDir + "mre_out.txt")
    for r in #(#mr, #gpu) do
    (
        if r == #gpu then ( renderers.current = GPU_Render(); GPURender.setOption "gi" 0 )
        else ( renderers.current = mental_ray_renderer(); renderers.current.FinalGatherEnable2 = false )
        -- Elements saved by Max itself to float files (the element bitmaps
        -- that render() hands back are 8-bit, clipped at 1).
        for i = 1 to kinds.count do
            re.SetRenderElementFilename (i - 1) (outDir + "mref_" + r as string + "_" + kinds[i] + ".hdr")
        local ebm = #()
        local bm = render camera:cam outputSize:[320, 240] vfb:false outputHDRbitmap:true quiet:true renderElements:true renderElementBitmaps:&ebm \
                   outputfile:(outDir + "mref_" + r as string + "_beauty.hdr")
        bm.filename = outDir + "mre_" + r as string + "_beauty.hdr"; save bm
        close bm
        for i = 1 to ebm.count do
        (
            local b = ebm[i]
            if b == undefined do continue
            b.filename = outDir + "mre_" + r as string + "_" + kinds[i] + ".hdr"
            save b
            format "% %\n" r kinds[i] to:f
        )
    )
    close f
    re.RemoveAllRenderElements()
    format "mrexpo_elements: done, see output\\mre_out.txt\n"
)
