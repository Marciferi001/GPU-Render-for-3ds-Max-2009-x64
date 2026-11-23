if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: tests for the "known gaps" work.
--  1. gaps_sun.png    V-Ray Physical Camera (f/8, 1/200, ISO 100) + VRaySun at full strength + VRaySky
--  2. gaps_night.png  same camera at night settings, a VRayIES downlight with an IES profile, a glowing sphere
--  3. gaps_maps.png   VRayBlendMtl, Wood, Dent, Marble, Smoke, Cellular (and gaps_maps_scan.png from Scanline)
(
    local outDir = (GR_TESTS + @"output\")
    local out = createFile (outDir + "gaps_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"GTest*" collect o)
    local hideList = for o in objects where (matchPattern o.name pattern:"PTest*" or matchPattern o.name pattern:"FTest*") and not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local sunsOn = for l in lights where (isProperty l #enabled) and l.enabled collect l
    for l in sunsOn do l.enabled = false
    local oldEnv = environmentMap, oldUse = useEnvironmentMap
    local cam = getNodeByName "VRTestCam"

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
        -- test objects: a row of spheres
        local mats = #()
        local red = VRayMtl name:"G Red" diffuse:(color 180 30 30) reflection:(color 255 255 255) reflection_fresnel:true reflection_glossiness:0.85
        local chrome = VRayMtl name:"G Chrome" diffuse:(color 0 0 0) reflection:(color 240 240 240)
        local gold = VRayMtl name:"G Gold" diffuse:(color 0 0 0) reflection:(color 230 170 60) reflection_glossiness:0.8
        local blend = VRayBlendMtl name:"G Blend"
        blend.baseMtl = red
        blend.coatMtl[1] = chrome
        blend.Blend[1] = color 90 90 90
        blend.coatMtl[2] = gold
        local ck = Checker()
        ck.coords.U_Tiling = 6; ck.coords.V_Tiling = 3
        blend.texmap_blend[2] = ck
        fn stdm nm mp = ( local m = StandardMaterial name:nm; m.diffuseMap = mp; m.specularLevel = 30; m.glossiness = 30; m )
        mats = #(blend,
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

        -- physical camera at the same place as the test camera
        local tgt = targetObject name:"GTestPCam.Target" pos:cam.target.pos
        local pc = VRayPhysicalCamera name:"GTestPCam" pos:cam.pos target:tgt
        pc.focal_length = 30
        pc.f_number = 8; pc.shutter_speed = 200; pc.ISO = 100
        pc.whiteBalance = color 255 255 255
        pc.vignetting = true

        -- 1. daylight
        local stgt = targetObject name:"GTestSun.Target" pos:[0, -170, 0]
        local sun = VRaySun name:"GTestSun" pos:[-500, -700, 530] target:stgt
        sun.intensity_multiplier = 1.0
        environmentMap = VRaySky()
        useEnvironmentMap = true
        grab "gaps_sun.png" "gaps_sun_log.txt" pc
        sun.enabled = false

        -- 2. night: IES downlight + a glowing sphere
        useEnvironmentMap = false
        pc.f_number = 4; pc.shutter_speed = 30; pc.ISO = 1600
        local itgt = targetObject name:"GTestIES.Target" pos:[-60, -170, 0]
        local ies = VRayIES name:"GTestIES" pos:[-60, -170, 160] target:itgt
        ies.ies_file = (GR_TESTS + @"data\spot60.ies")
        ies.power = 3000.0
        local glow = sphere radius:10 segs:32 pos:[120, -230, 10] name:"GTestGlow"
        glow.material = VRayLightMtl name:"G Glow" color:(color 255 180 90) multiplier:0.6
        grab "gaps_night.png" "gaps_night_log.txt" pc
        ies.enabled = false
        delete glow

        -- 3. maps and blend, plain camera, a standard light
        local key = omniLight name:"GTestLight" pos:[-150, -450, 260] multiplier:1.0 castShadows:true
        grab "gaps_maps.png" "gaps_maps_log.txt" cam
        local gpu = renderers.current
        renderers.current = Default_Scanline_Renderer()
        grab "gaps_maps_scan.png" undefined cam
        renderers.current = gpu
        delete key
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    for l in lightsOn do try (l.on = true) catch ()
    for l in sunsOn do try (l.enabled = true) catch ()
    unhide hideList
    close out
)
