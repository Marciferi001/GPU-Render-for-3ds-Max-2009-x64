if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: instancing. A small forest of 2000 trees, rendered once as
-- instances (one shared mesh) and once as copies (separate meshes). The two
-- images should match; the logs show the GPU memory of each.
-- Self-contained: builds its objects (ITest*), hides everything else, then
-- deletes them and restores the scene.
(
    local outDir = (GR_TESTS + @"output\")
    local out = createFile (outDir + "instancing_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"ITest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldEnv = environmentMap, oldUse = useEnvironmentMap, oldBg = backgroundColor
    useEnvironmentMap = false
    backgroundColor = color 140 175 225

    fn grab cam img logName =
    (
        local path = (GR_TESTS + @"output\") + img
        if doesFileExist path do deleteFile path
        local t0 = timeStamp()
        render camera:cam outputSize:[1280, 720] vfb:true outputfile:path
        local dst = (GR_TESTS + @"output\") + logName
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        (timeStamp() - t0) / 1000.0
    )
    try
    (
        local ground = plane name:"ITestGround" length:4000 width:4000 pos:[0, 1200, 0]
        ground.material = GPUPBRMaterial name:"I Ground" baseColor:(color 110 130 70) roughness:0.8

        -- One tree: cone crown on a cylinder trunk, pivot at the base.
        local crown = cone name:"ITestTree" radius1:40 radius2:0 height:150 heightsegs:6 sides:24 pos:[0, 0, 40]
        local trunk = cylinder radius:8 height:40 sides:12 pos:[0, 0, 0]
        convertToMesh crown
        attach crown trunk
        crown.pivot = [0, 0, 0]
        crown.material = GPUPBRMaterial name:"I Tree" baseColor:(color 50 110 40) roughness:0.7
        format "tree: % faces\n" crown.mesh.numfaces to:out

        local sun = TargetDirectionallight name:"ITestSun" pos:[1500, -1500, 2500] \
                        target:(Targetobject name:"ITestSun.Target" pos:[0, 1000, 0])
        sun.multiplier = 1.2; sun.castShadows = true; sun.overshoot = true
        local cam = targetCamera name:"ITestCam" pos:[0, -900, 350] fov:60 \
                        target:(targetObject name:"ITestCam.Target" pos:[0, 1000, 0])

        -- 2000 instances
        seed 11
        local trees = #()
        for i = 1 to 2000 do
        (
            local t = instance crown
            t.name = "ITestTree_i" + i as string
            local s = random 0.6 1.4
            t.transform = (scaleMatrix [s, s, s]) * (rotateZMatrix (random 0 360)) * (transMatrix [random -1800 1800, random -300 3000, 0])
            append trees t
        )
        crown.isHidden = true
        local tI = grab cam "instancing_inst.png" "instancing_inst_log.txt"

        -- The same trees as independent copies.
        for t in trees do ( convertToMesh t )      -- breaks the instancing
        local tC = grab cam "instancing_copies.png" "instancing_copies_log.txt"
        format "render time: instances %s, copies %s\n" tI tC to:out
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    delete (for o in objects where matchPattern o.name pattern:"ITest*" collect o)
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    backgroundColor = oldBg
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
