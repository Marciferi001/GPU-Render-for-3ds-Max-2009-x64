-- How does Hair and Fur (geometry mode) hand its hairs to a renderer?
-- Run after hair_check.ms (HFMethod = 2). During a render (#preRenderFrame)
-- logs the scene's nodes and HairBall's triangle count, for Scanline,
-- mental ray and GPU Render: output\hair_how.txt.
global HHFile, HHTag
fn hhNote =
(
    format "% during render: % nodes (incl. hidden)\n" HHTag objects.count to:HHFile
    for o in objects do format "  % % hidden:% faces:%\n" o.name (classOf o) o.isHidden (try ((snapshotAsMesh o).numfaces) catch ("?")) to:HHFile
    flush HHFile
)
(
    HHFile = createFile (GR_TESTS + @"output\hair_how.txt")
    HHTag = ""
    callbacks.removeScripts id:#hairHow
    callbacks.addScript #preRenderFrame "hhNote()" id:#hairHow
    local cam = for c in cameras where superclassOf c == camera collect c
    for r in #(#scan, #mr, #gpu) do
    (
        HHTag = r as string
        renderers.current = case r of (#scan: Default_Scanline_Renderer(); #mr: mental_ray_renderer(); #gpu: GPU_Render())
        format "% before: % nodes\n" HHTag objects.count to:HHFile
        local bm = render camera:cam[1] outputSize:[320, 240] vfb:false quiet:true
        bm.filename = GR_TESTS + @"output\hair_how_" + HHTag + ".png"; save bm; close bm
        format "% after: % nodes\n" HHTag objects.count to:HHFile
    )
    callbacks.removeScripts id:#hairHow
    close HHFile
    format "hair_how: done\n"
)
