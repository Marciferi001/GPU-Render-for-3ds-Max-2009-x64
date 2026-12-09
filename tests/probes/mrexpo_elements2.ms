-- Render elements under the mr Photographic Exposure Control with a
-- photometric light (Free_Light, MRECandela cd, default 5000), grey box on a
-- grey floor: mental ray against GPU Render (GI off). Elements are saved by
-- Max as output\mre2_<renderer>_<element>.hdr (8-bit, clipped at 1: pick a
-- candela value that keeps them below 1); compare their means.
(
    resetMaxFile #noPrompt
    local outDir = GR_TESTS + @"output\"
    local bx = box width:100 length:100 height:100 pos:[0, 0, 0]
    bx.material = StandardMaterial name:"MRE Grey" diffuse:(color 180 180 180) specularLevel:0
    local gr = plane length:2000 width:2000 pos:[0, 0, 0]
    gr.material = StandardMaterial name:"MRE Ground" diffuse:(color 120 120 120) specularLevel:0
    local lt = Free_Light pos:[150, -150, 300]
    lt.intensity = if MRECandela != undefined then MRECandela else 5000.0
    lt.castShadows = true
    local cam = Targetcamera fov:40 pos:[260, -300, 220] target:(targetObject pos:[0, 0, 40])
    SceneExposureControl.exposureControl = mr_Photographic_Exposure_Control exposure_value:15.0
    local re = maxOps.GetCurRenderElementMgr()
    re.RemoveAllRenderElements()
    local kinds = #("Diffuse", "Specular")
    re.AddRenderElement (Diffuse elementName:"Diffuse")
    re.AddRenderElement (Specular elementName:"Specular")
    re.SetElementsActive true
    for r in #(#mr, #gpu) do
    (
        if r == #gpu then ( renderers.current = GPU_Render(); GPURender.setOption "gi" 0 )
        else ( renderers.current = mental_ray_renderer(); renderers.current.FinalGatherEnable2 = false )
        for i = 1 to kinds.count do
            re.SetRenderElementFilename (i - 1) (outDir + "mre2_" + r as string + "_" + kinds[i] + ".hdr")
        local ebm = #()
        local bm = render camera:cam outputSize:[320, 240] vfb:false outputHDRbitmap:true quiet:true renderElements:true renderElementBitmaps:&ebm \
                   outputfile:(outDir + "mre2_" + r as string + "_beauty.hdr")
        close bm
    )
    re.RemoveAllRenderElements()
    format "mrexpo_elements2: done (% cd, system unit %)\n" lt.intensity (units.SystemType)
)
