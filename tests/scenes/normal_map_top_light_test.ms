if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: normal map + HDR sky test.
-- Three brick walls: no normal map / normal map / normal map with flipped green.
-- A low light from the left rakes across them so the relief shows.
(
    local outDir = (GR_TESTS + @"output\")
    local maps = GR_TEX_DIR
    local hdr = GR_HDR_FILE
    delete (for o in objects where matchPattern o.name pattern:"NrmTest*" collect o)

    fn makeMat nm useNormal flip =
    (
        local m = GPUPBRMaterial name:nm metallic:0.0 roughness:0.75
        m.baseColorMap = Bitmaptexture filename:(maps + "brick01.jpg")
        if useNormal do
        (
            m.normalMap = Bitmaptexture filename:(maps + "brick01n.jpg")
            m.normalStrength = 1.0
            m.normalFlipGreen = flip
        )
        m
    )
    local mats = #(makeMat "Nrm None" false false, makeMat "Nrm On" true false, makeMat "Nrm FlipG" true true)
    for i = 1 to 3 do
    (
        local b = box length:8 width:150 height:94 mapcoords:true pos:[-165 + (i - 1) * 165, -150, 0] name:("NrmTest_" + i as string)
        b.material = mats[i]
    )
    local l = omniLight name:"NrmTestLight" pos:[0, -165, 420] multiplier:2.0 castShadows:true

    local oldEnv = environmentMap
    local oldUse = useEnvironmentMap
    local sky = Bitmaptexture filename:hdr
    environmentMap = sky
    -- Set the mapping after assigning: Max switches new env maps to Screen.
    sky.coords.mappingType = 1  -- environment
    sky.coords.mapping = 0      -- spherical
    sky.output.output_amount = 0.12  -- dim sky so the raking light shows the relief
    format "env mapping: type % mapping %\n" sky.coords.mappingType sky.coords.mapping
    useEnvironmentMap = true

    local tgt = targetObject name:"NrmTestCam.Target" pos:[0, -150, 47]
    local cam = targetCamera name:"NrmTestCam" pos:[0, -560, 90] target:tgt
    cam.fov = 60

    local hidden = for o in objects where matchPattern o.name pattern:"PBRTest_*" and not o.isHidden collect o
    hide hidden
    local img = outDir + "normal_test_top.png"
    if doesFileExist img do deleteFile img
    render camera:cam outputSize:[1280, 720] vfb:true outputfile:img

    unhide hidden
    environmentMap = oldEnv
    useEnvironmentMap = oldUse

    local logDst = outDir + "normal_test_top_log.txt"
    if doesFileExist logDst do deleteFile logDst
    copyFile (sysInfo.tempdir + "gpurender_log.txt") logDst
    format "Done: %\n" img
)
