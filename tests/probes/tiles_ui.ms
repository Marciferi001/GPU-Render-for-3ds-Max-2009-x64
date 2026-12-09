-- Tiles set up in the Material Editor (presets, Edge Roughness, row/column
-- edits by hand), against Scanline. Two steps:
--   TUCase = undefined: new scene - plane "TUPlane" with material "TU Tiles"
--     (a Tiles map, seed 12345, as the diffuse map, self-illuminated) in
--     Material Editor slot 1. Edit the map there.
--   TUCase = "<name>": renders the plane with Scanline and GPU Render (as
--     tiles_gpu.ms: _full and _close views) to output\tilesgpu_<scan|gpu>_<name>_*.tga,
--     and the GPU log to tilesgpu_log_<name>.txt. Compare with
--     tiles_compare.py <output> <output> <name> ...
(
    local outDir = GR_TESTS + @"output\"
    if TUCase == undefined then
    (
        resetMaxFile #noPrompt
        local pl = plane name:"TUPlane" length:200 width:200 pos:[0, 0, 0] lengthsegs:1 widthsegs:1
        local m = StandardMaterial name:"TU Tiles" selfIllumAmount:100 specularLevel:0 diffuseMap:(Tiles Random_Seed:12345)
        pl.material = m
        meditMaterials[1] = m
        Targetcamera name:"TUFull" fov:45 pos:[0, 0, 241.4] target:(targetObject pos:[0, 0, 0])
        Targetcamera name:"TUClose" fov:3 pos:[-50, -50, 120] target:(targetObject pos:[-50, -50, 0])
        format "tiles_ui: scene ready - edit material slot 1\n"
    )
    else
    (
        for r in #("scan", "gpu") do
        (
            renderers.current = if r == "gpu" then GPU_Render() else Default_Scanline_Renderer()
            if r == "gpu" do GPURender.setOption "gi" 0
            for v in #(#("full", $TUFull, 512), #("close", $TUClose, 256)) do
            (
                local bm = render camera:v[2] outputSize:[v[3], v[3]] vfb:false quiet:true
                bm.filename = outDir + "tilesgpu_" + r + "_" + TUCase + "_" + v[1] + ".tga"; save bm; close bm
            )
        )
        local lg = outDir + "tilesgpu_log_" + TUCase + ".txt"; deleteFile lg; copyFile (sysInfo.tempdir + "gpurender_log.txt") lg
        format "tiles_ui: % rendered\n" TUCase
    )
)
