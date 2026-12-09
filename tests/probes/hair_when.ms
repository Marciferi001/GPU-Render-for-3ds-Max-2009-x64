-- When does Hair and Fur (geometry mode) put its hairs into the mesh? Run
-- after hair_check.ms (HFMethod = 2). Logs HairBall's triangle count at each
-- render notification, for Scanline and GPU Render: output\hair_when.txt.
global HWFile, HWTag
fn hwNote ev =
(
    local n = try ((snapshotAsMesh $HairBall).numfaces) catch (-1)
    format "% %: % tris\n" HWTag ev n to:HWFile
    flush HWFile
)
(
    HWFile = createFile (GR_TESTS + @"output\hair_when.txt")
    local evs = #(#preRender, #preRenderEval, #preRenderFrame, #postRenderFrame, #postRender)
    callbacks.removeScripts id:#hairWhen
    for ev in evs do callbacks.addScript ev ("hwNote #" + ev as string) id:#hairWhen
    local cam = for c in cameras where superclassOf c == camera collect c
    for r in #(#scan, #gpu) do
    (
        HWTag = r as string
        renderers.current = if r == #scan then Default_Scanline_Renderer() else GPU_Render()
        hwNote #before
        local bm = render camera:cam[1] outputSize:[320, 240] vfb:false quiet:true
        close bm
        hwNote #after
    )
    callbacks.removeScripts id:#hairWhen
    close HWFile
    format "hair_when: done\n"
)
