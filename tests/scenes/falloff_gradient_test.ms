if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: Falloff types 0/1/2 (black -> white) and a tiled Gradient,
-- to check the GPU versions against Max (see the "check" lines in the log).
(
    local outDir = (GR_TESTS + @"output\")
    delete (for o in objects where matchPattern o.name pattern:"FTest*" collect o)
    local names = #("Towards/Away", "Perpendicular/Parallel", "Fresnel")
    for i = 0 to 2 do
    (
        local m = StandardMaterial name:("F " + names[i + 1])
        m.diffuseMap = Falloff color1:(color 0 0 0) color2:(color 255 255 255) type:i
        local s = sphere radius:22 segs:48 mapcoords:true pos:[-100 + i * 65, -260, 22] name:("FTest_" + i as string)
        s.material = m
    )
    local g = StandardMaterial name:"F Gradient tiled"
    local gr = Gradient gradientType:1
    gr.coords.U_Tiling = 2; gr.coords.V_Tiling = 2
    g.diffuseMap = gr
    local s = sphere radius:22 segs:48 mapcoords:true pos:[95, -260, 22] name:"FTest_3"
    s.material = g
    local img = outDir + "falloff_gpu.png"
    if doesFileExist img do deleteFile img
    render camera:(getNodeByName "VRTestCam") outputSize:[1280, 720] vfb:true outputfile:img
    local dst = outDir + "falloff_log.txt"
    if doesFileExist dst do deleteFile dst
    copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
)
