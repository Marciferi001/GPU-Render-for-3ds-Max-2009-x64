if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: motion blur of objects that change shape. Turns on "Motion
-- blur" in the GPU Render panel for the test. Self-contained (DBTest* objects), renders
-- frame 5 to deform_blur.png (+ log):
--   a cylinder whose Bend modifier swings from 0 to 150 degrees over 10 frames
--   a sphere whose radius grows from 15 to 45 over 10 frames
--   a box that doesn't move (should be sharp)
-- Loaded before the block: its functions must exist when the block compiles.
filein (GR_TESTS + "gr_options.ms")
(
    grSet "motionBlur" 1; grSet "shutter" 0.5
    local out = createFile (GR_TESTS + @"output\deform_blur_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"DBTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldTime = sliderTime
    try
    (
        local cam = targetCamera name:"DBTestCam" pos:[0, -380, 140] fov:50 \
                        target:(targetObject name:"DBTestCam.Target" pos:[0, 0, 50])
        local fl = plane name:"DBTestFloor" length:900 width:1400 pos:[0, 0, 0]
        fl.material = StandardMaterial name:"DB Floor" diffuse:(color 150 150 145)

        local cyl = cylinder name:"DBTestBend" radius:8 height:120 heightsegs:24 sides:16 pos:[-90, 0, 0]
        cyl.material = StandardMaterial name:"DB Blue" diffuse:(color 40 90 210)
        local bm = Bend()
        addModifier cyl bm
        bm.BendAxis = 2
        bm.angle.controller = linear_float()
        with animate on ( at time 0 bm.angle = 0; at time 10 bm.angle = 150 )

        local sph = sphere name:"DBTestGrow" radius:15 segs:32 pos:[60, 0, 45]
        sph.material = StandardMaterial name:"DB Red" diffuse:(color 210 40 30)
        sph.radius.controller = linear_float()
        with animate on ( at time 0 sph.radius = 15; at time 10 sph.radius = 45 )

        local bx = box name:"DBTestStill" length:30 width:30 height:30 pos:[150, 40, 0]
        bx.material = StandardMaterial name:"DB Grey" diffuse:(color 180 180 180)

        local key = omniLight name:"DBTestKey" pos:[-200, -300, 400] castShadows:true
        local path = GR_TESTS + @"output\deform_blur.png"
        if doesFileExist path do deleteFile path
        render camera:cam frame:5 outputSize:[1280, 720] vfb:true outputfile:path
        local dst = GR_TESTS + @"output\deform_blur_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    delete (for o in objects where matchPattern o.name pattern:"DBTest*" collect o)
    sliderTime = oldTime
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    grRestore()
    close out
)
