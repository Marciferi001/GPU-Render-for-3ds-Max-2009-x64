if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: VRaySun + VRaySky, then VRayHDRI environment.
-- Uses the VRTest scene from vray_materials_test.ms (run that first).
(
    local outDir = (GR_TESTS + @"output\")
    local log = createFile (outDir + "vray_sun_test_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"VRSun*" collect o)
    local lt = getNodeByName "VRTestLight"
    if lt != undefined do lt.on = false
    local wall = getNodeByName "VRTest_Wall"
    if wall != undefined do hide wall
    local cam = getNodeByName "VRTestCam"
    local oldEnv = environmentMap
    local oldUse = useEnvironmentMap

    fn grab img logName =
    (
        if doesFileExist img do deleteFile img
        render camera:(getNodeByName "VRTestCam") outputSize:[1280, 720] vfb:true outputfile:img
        local dst = (GR_TESTS + @"output\") + logName
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )

    try
    (
        -- 1. Sun and sky, sun 35 degrees up, from the front left.
        local tgt = targetObject name:"VRSun.Target" pos:[0, -170, 0]
        local sun = VRaySun name:"VRSun" pos:[-500, -700, 530] target:tgt
        sun.intensity_multiplier = 0.02
        local sky = VRaySky()
        environmentMap = sky
        useEnvironmentMap = true
        format "sun: % sky: %\n" sun sky to:log
        grab (outDir + "vray_sun_test.png") "vray_sun_test_log.txt"

        -- 2. VRayHDRI (spherical) instead, sun off.
        sun.enabled = false
        local h = VRayHDRI()
        h.hdriMapName = GR_HDR_FILE
        h.maptype = 2
        h.multiplier = 0.5
        environmentMap = h
        format "hdri: %\n" h to:log
        grab (outDir + "vray_hdri_test.png") "vray_hdri_test_log.txt"
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:log )

    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    if lt != undefined do lt.on = true
    if wall != undefined do unhide wall
    close log
)
