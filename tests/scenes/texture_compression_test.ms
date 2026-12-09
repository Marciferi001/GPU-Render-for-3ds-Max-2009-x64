if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: compressed textures. Self-contained (TCTest* objects).
-- A close-up of a brick wall (diffuse bitmap + normal map) and a brick ball.
-- Render it twice, with "Compress textures" off and on in the GPU Render
-- panel, setting GR_TC_TAG to "off" / "on": tc_off.png, tc_on.png and logs.
-- The diffuse bitmap should be compressed, the normal map not.
global GR_TC_TAG
(
    local tag = if GR_TC_TAG == undefined then "run" else GR_TC_TAG
    local out = createFile (GR_TESTS + @"output\tc_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"TCTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    try
    (
        local cam = targetCamera name:"TCTestCam" pos:[0, -160, 60] fov:45 \
                        target:(targetObject name:"TCTestCam.Target" pos:[0, 0, 45])
        local m = StandardMaterial name:"TC Brick"
        m.diffuseMap = Bitmaptexture filename:(GR_TEX_DIR + "brick01.jpg")
        m.diffuseMap.coords.U_Tiling = 2; m.diffuseMap.coords.V_Tiling = 2
        local nb = Normal_Bump()
        nb.normal_map = Bitmaptexture filename:(GR_TEX_DIR + "brick01n.jpg")
        nb.normal_map.coords.U_Tiling = 2; nb.normal_map.coords.V_Tiling = 2
        m.bumpMap = nb; m.bumpMapAmount = 100
        local wall = plane name:"TCTestWall" length:150 width:220 pos:[0, 40, 50] mapcoords:true
        rotate wall (angleaxis 90 [1, 0, 0])
        wall.material = m
        local ball = sphere name:"TCTestBall" radius:25 segs:48 pos:[-40, -10, 25] mapcoords:true
        ball.material = m
        local fl = plane name:"TCTestFloor" length:300 width:300 pos:[0, 0, 0]
        fl.material = StandardMaterial name:"TC Floor" diffuse:(color 120 120 120)
        local key = omniLight name:"TCTestKey" pos:[-120, -120, 160] castShadows:true
        local path = GR_TESTS + @"output\tc_" + tag + ".png"
        if doesFileExist path do deleteFile path
        render camera:cam outputSize:[1280, 720] vfb:true outputfile:path
        local dst = GR_TESTS + @"output\tc_" + tag + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    delete (for o in objects where matchPattern o.name pattern:"TCTest*" collect o)
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
