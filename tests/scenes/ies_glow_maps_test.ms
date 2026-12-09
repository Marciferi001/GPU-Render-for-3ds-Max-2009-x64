if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: IES, glowing objects and 3D maps. Self-contained: builds its own
-- objects and camera (GTest*), hides everything else while rendering, then
-- deletes them and restores the scene.
--  1. ies_glow.png   a photometric light with the spot60.ies web file and a glowing sphere
--                    (and ies_glow_scan.png from Scanline for comparison)
--  2. maps3d.png     Wood, Dent, Marble, Smoke, Cellular and a GPU PBR sphere
--                    (and maps3d_scan.png from Scanline for comparison)
(
    local outDir = (GR_TESTS + @"output\")
    local out = createFile (outDir + "ies_glow_maps_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"GTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldEnv = environmentMap, oldUse = useEnvironmentMap
    useEnvironmentMap = false
    local cam = targetCamera name:"GTestCam" pos:[0, -560, 130] fov:60 \
                    target:(targetObject name:"GTestCam.Target" pos:[0, -170, 25])
    local fl = plane name:"GTestFloor" length:900 width:1400 pos:[0, 0, 0]
    fl.material = GPUPBRMaterial name:"G Floor" baseColor:(color 150 150 150) roughness:0.5
    local wl = plane name:"GTestWall" length:400 width:1400 pos:[0, 200, 200]
    rotate wl (angleaxis 90 [1,0,0])
    wl.material = fl.material

    fn grab img logName c =
    (
        local path = (GR_TESTS + @"output\") + img
        if doesFileExist path do deleteFile path
        render camera:c outputSize:[1280, 720] vfb:true outputfile:path
        if logName != undefined do
        (
            local dst = (GR_TESTS + @"output\") + logName
            if doesFileExist dst do deleteFile dst
            copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        )
    )
    try
    (
        fn stdm nm mp = ( local m = StandardMaterial name:nm; m.diffuseMap = mp; m.specularLevel = 30; m.glossiness = 30; m )
        local mats = #(GPUPBRMaterial name:"G PBR Gold" baseColor:(color 230 170 60) metallic:1.0 roughness:0.25,
                       stdm "G Wood" (Wood thickness:4),
                       stdm "G Dent" (Dent size:60 strength:20),
                       stdm "G Marble" (Marble size:30),
                       stdm "G Smoke" (Smoke size:15),
                       stdm "G Cellular" (Cellular size:6 spread:0.3))
        for i = 1 to 6 do
        (
            local s = sphere radius:22 segs:48 mapcoords:true pos:[-162 + (i - 1) * 65, -170, 22] name:("GTest_" + i as string)
            s.material = mats[i]
        )

        -- 1. A photometric light with an IES web file, and a glowing sphere.
        local itgt = targetObject name:"GTestIES.Target" pos:[-60, -170, 0]
        local ies = Target_Light name:"GTestIES" pos:[-60, -170, 160] target:itgt
        format "photometric light props: %\n" (getPropNames ies) to:out
        try ( ies.distribution = 3 ) catch ( format "distribution: %\n" (getCurrentException()) to:out )
        try ( ies.webFile = (GR_TESTS + @"data\spot60.ies") ) catch ( format "webFile: %\n" (getCurrentException()) to:out )
        local glow = sphere radius:10 segs:32 pos:[120, -230, 10] name:"GTestGlow"
        glow.material = StandardMaterial name:"G Glow" diffuse:(color 255 180 90) selfIllumAmount:100
        grab "ies_glow.png" "ies_glow_log.txt" cam
        local gpu0 = renderers.current
        renderers.current = Default_Scanline_Renderer()
        grab "ies_glow_scan.png" undefined cam
        renderers.current = gpu0
        ies.enabled = false
        delete glow

        -- 2. 3D maps with a standard light; Scanline for comparison.
        local key = omniLight name:"GTestLight" pos:[-150, -450, 260] multiplier:1.0 castShadows:true
        grab "maps3d.png" "maps3d_log.txt" cam
        local gpu = renderers.current
        renderers.current = Default_Scanline_Renderer()
        grab "maps3d_scan.png" undefined cam
        renderers.current = gpu
        delete key
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    delete (for o in objects where matchPattern o.name pattern:"GTest*" collect o)
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
