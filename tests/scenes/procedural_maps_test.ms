if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render phase 6: procedural maps on the GPU, compared with Scanline.
-- Six spheres: Noise (object XYZ), Noise bump, Checker with Noise inside,
-- radial Gradient, Mix masked by a Checker, Falloff (Fresnel).
(
    local outDir = (GR_TESTS + @"output\")
    delete (for o in objects where matchPattern o.name pattern:"VRTest_?" or matchPattern o.name pattern:"PTest*" collect o)

    fn stdMat nm = ( local m = StandardMaterial name:nm; m.diffuse = color 200 200 200; m.specularLevel = 30; m.glossiness = 30; m )

    local m1 = stdMat "P Noise"
    m1.diffuseMap = Noise size:12 type:1 levels:4 color1:(color 30 60 160) color2:(color 240 220 120)

    local m2 = stdMat "P Bump"
    m2.bumpMap = Noise size:4 type:2 levels:3
    m2.bumpMapAmount = 60

    local m3 = stdMat "P Checker+Noise"
    local ck = Checker color1:(color 20 20 20) color2:(color 230 230 230)
    ck.coords.U_Tiling = 4; ck.coords.V_Tiling = 4
    ck.map2 = Noise size:6 color1:(color 200 40 40) color2:(color 250 200 60)
    m3.diffuseMap = ck

    local m4 = stdMat "P Gradient"
    m4.diffuseMap = Gradient gradientType:1 color1:(color 255 255 255) color2:(color 40 140 220) color3:(color 20 20 60)

    local m5 = stdMat "P Mix"
    local mk = Checker()
    mk.coords.U_Tiling = 3; mk.coords.V_Tiling = 3
    m5.diffuseMap = Mix color1:(color 230 120 30) color2:(color 40 160 80) mask:mk

    local m6 = stdMat "P Falloff"
    m6.diffuseMap = Falloff color1:(color 20 30 120) color2:(color 250 250 250) type:2

    local mats = #(m1, m2, m3, m4, m5, m6)
    for i = 1 to 6 do
    (
        local s = sphere radius:22 segs:48 mapcoords:true pos:[-162 + (i - 1) * 65, -170, 22] name:("PTest_" + i as string)
        s.material = mats[i]
    )
    local lt = getNodeByName "VRTestLight"
    if lt != undefined do lt.on = false
    local key = omniLight name:"PTestLight" pos:[-150, -450, 260] multiplier:1.0 castShadows:true

    local cam = getNodeByName "VRTestCam"
    local gpu = renderers.current
    fn grab img logName cam =
    (
        if doesFileExist img do deleteFile img
        render camera:cam outputSize:[1280, 720] vfb:true outputfile:img
        if logName != undefined do
        (
            local dst = (GR_TESTS + @"output\") + logName
            if doesFileExist dst do deleteFile dst
            copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        )
    )
    grab (outDir + "proc_gpu.png") "proc_gpu_log.txt" cam
    renderers.current = Default_Scanline_Renderer()
    grab (outDir + "proc_scanline.png") undefined cam
    renderers.current = gpu
    if lt != undefined do lt.on = true
)
