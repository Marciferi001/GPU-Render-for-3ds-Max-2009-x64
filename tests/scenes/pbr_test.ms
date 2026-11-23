if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: PBR material test.
-- Adds five spheres with GPU PBR Material in front of the current scene,
-- a camera looking at them, renders with the current renderer and copies
-- the image and log to the shared folder on the main computer.
(
    local outDir = (GR_TESTS + @"output\")
    delete (for o in objects where matchPattern o.name pattern:"PBRTest*" collect o)

    local m1 = GPUPBRMaterial name:"PBR Chrome"   baseColor:(color 235 235 235) metallic:1.0 roughness:0.05
    local m2 = GPUPBRMaterial name:"PBR Brushed"  baseColor:(color 235 200 160) metallic:1.0 roughness:0.4
    local m3 = GPUPBRMaterial name:"PBR Plastic"  baseColor:(color 200 30 30)   metallic:0.0 roughness:0.3
    local m4 = GPUPBRMaterial name:"PBR Glass"    baseColor:(color 255 255 255) metallic:0.0 roughness:0.0 transmission:1.0 ior:1.5
    local m5 = GPUPBRMaterial name:"PBR Textured" metallic:0.0 roughness:0.6
    local floorObj = getNodeByName "Plane01"
    if floorObj != undefined and floorObj.material != undefined and (isProperty floorObj.material #diffuseMap) do
    (
        local brick = floorObj.material.diffuseMap
        if brick != undefined do ( m5.baseColorMap = brick; m5.roughnessMap = brick )
    )
    local mats = #(m1, m2, m3, m4, m5)
    for i = 1 to 5 do
    (
        local s = sphere radius:22 segs:48 mapcoords:true pos:[-130 + (i - 1) * 65, -170, 22] name:("PBRTest_" + i as string)
        s.material = mats[i]
    )

    local tgt = targetObject name:"PBRTestCam.Target" pos:[0, -170, 25]
    local cam = targetCamera name:"PBRTestCam" pos:[0, -560, 130] target:tgt
    cam.fov = 55

    format "Renderer: %\n" renderers.current
    local img = outDir + "pbr_test.png"
    if doesFileExist img do deleteFile img
    render camera:cam outputSize:[1280, 720] vfb:true outputfile:img

    local logSrc = sysInfo.tempdir + "gpurender_log.txt"
    local logDst = outDir + "pbr_test_log.txt"
    if doesFileExist logDst do deleteFile logDst
    copyFile logSrc logDst
    format "Done: % and %\n" img logDst
)
