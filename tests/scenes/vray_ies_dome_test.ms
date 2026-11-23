if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: VRayIES test (uniform point light from its lumens), then a V-Ray dome light.
(
    local outDir = (GR_TESTS + @"output\")
    local log = createFile (outDir + "vray_ies_test_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"VRIes*" collect o)
    local offL = for l in lights where (isProperty l #on) and l.on collect l
    for l in offL do l.on = false
    local offS = for l in lights where (isProperty l #enabled) and l.enabled collect l
    for l in offS do l.enabled = false
    local oldEnv = environmentMap
    local oldUse = useEnvironmentMap
    useEnvironmentMap = false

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
        format "system unit: % (% m per unit)\n" units.SystemType (units.decodeValue "1m") to:log
        local tgt = targetObject name:"VRIes.Target" pos:[0, -170, 0]
        local ies = VRayIES name:"VRIes" pos:[0, -230, 160] target:tgt
        ies.power = 20000.0
        ies.color = color 255 230 200
        format "ies: % power %\n" ies ies.power to:log
        grab (outDir + "vray_ies_test.png") "vray_ies_test_log.txt"

        ies.enabled = false
        local dome = VRayLight name:"VRIesDome" type:1 multiplier:1.0 color:(color 200 220 255) pos:[0, 0, 300]
        format "dome: %\n" dome to:log
        grab (outDir + "vray_dome_test.png") "vray_dome_test_log.txt"
        delete dome
        ies.enabled = true
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:log )

    for l in offL do l.on = true
    for l in offS do l.enabled = true
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    close log
)
