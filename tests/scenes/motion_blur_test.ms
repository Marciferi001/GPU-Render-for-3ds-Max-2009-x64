if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: motion blur. Turns on "Motion blur, shutter (frames)" in the GPU
-- Render panel (shutter 0.5) for the test. Self-contained: builds its own animated
-- objects and cameras (MBTest*), hides everything else, renders frame 5,
-- then deletes them and restores the scene.
--   mb_objects.png  red ball sliding right (30 units/frame), blue box
--                   spinning (about 144 degrees/frame), grey ball standing
--                   still, green ball moving with motion blur turned off in
--                   its Object Properties (should be sharp)
--   mb_camera.png   the same through a camera panning sideways
-- Loaded before the block: its functions must exist when the block compiles.
filein (GR_TESTS + "gr_options.ms")
(
    grSet "motionBlur" 1; grSet "shutter" 0.5
    local outDir = GR_TESTS + @"output\"
    local out = createFile (outDir + "motion_blur_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"MBTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldEnv = environmentMap, oldUse = useEnvironmentMap, oldBg = backgroundColor
    useEnvironmentMap = false
    backgroundColor = color 120 150 200
    local oldTime = sliderTime

    fn grab img logName c =
    (
        local path = (GR_TESTS + @"output\") + img
        if doesFileExist path do deleteFile path
        render camera:c frame:5 outputSize:[1280, 720] vfb:true outputfile:path
        local dst = (GR_TESTS + @"output\") + logName
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )
    try
    (
        local cam = targetCamera name:"MBTestCam" pos:[0, -420, 160] fov:50 \
                        target:(targetObject name:"MBTestCam.Target" pos:[0, 0, 25])
        local fl = plane name:"MBTestFloor" length:900 width:1400 pos:[0, 0, 0]
        fl.material = StandardMaterial name:"MB Floor" diffuse:(color 150 150 145)

        local s1 = sphere name:"MBTestSlide" radius:25 segs:32 pos:[-150, -40, 25]
        s1.material = StandardMaterial name:"MB Red" diffuse:(color 210 40 30)
        s1.pos.controller = linear_position()
        with animate on ( at time 0 s1.pos = [-150, -40, 25]; at time 10 s1.pos = [150, -40, 25] )

        local b2 = box name:"MBTestSpin" length:15 width:110 height:20 pos:[-60, 90, 0]
        b2.material = StandardMaterial name:"MB Blue" diffuse:(color 40 90 210)
        b2.rotation.controller.Z_Rotation.controller = linear_float()
        with animate on ( at time 0 b2.rotation.controller.Z_Rotation = 0; at time 10 b2.rotation.controller.Z_Rotation = 1440 )

        local s3 = sphere name:"MBTestStill" radius:25 segs:32 pos:[120, 90, 25]
        s3.material = StandardMaterial name:"MB Grey" diffuse:(color 180 180 180)

        local s4 = sphere name:"MBTestOff" radius:20 segs:32 pos:[-150, -150, 20]
        s4.material = StandardMaterial name:"MB Green" diffuse:(color 40 180 60)
        s4.pos.controller = linear_position()
        with animate on ( at time 0 s4.pos = [-150, -150, 20]; at time 10 s4.pos = [150, -150, 20] )
        s4.motionBlurOn = false

        local key = omniLight name:"MBTestKey" pos:[-200, -300, 400] multiplier:1.0 castShadows:true

        grab "mb_objects.png" "mb_objects_log.txt" cam

        -- A camera sliding sideways (camera and target together).
        local t2 = targetObject name:"MBTestPan.Target" pos:[0, 0, 25]
        local cam2 = targetCamera name:"MBTestPan" pos:[0, -420, 160] fov:50 target:t2
        cam2.pos.controller = linear_position()
        t2.pos.controller = linear_position()
        with animate on
        (
            at time 0 ( cam2.pos = [-200, -420, 160]; t2.pos = [-200, 0, 25] )
            at time 10 ( cam2.pos = [200, -420, 160]; t2.pos = [200, 0, 25] )
        )
        grab "mb_camera.png" "mb_camera_log.txt" cam2
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    delete (for o in objects where matchPattern o.name pattern:"MBTest*" collect o)
    sliderTime = oldTime
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    backgroundColor = oldBg
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    grRestore()
    close out
)
