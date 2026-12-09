if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: translucency. Self-contained: builds its own objects and camera
-- (TLTest*), hides everything else while rendering, then deletes them and
-- restores the scene. Five upright cards lit by a low sun from BEHIND:
--   1. GPU PBR, translucency 0        (should stay dark: no light shows through)
--   2. GPU PBR, translucency 0.5
--   3. GPU PBR, translucency 0.8, yellow tint
--   4. Standard, Blinn               (dark)
--   5. Standard, Translucent Shader, translucent colour light green
-- GI is whatever the GPU Render panel has; set GR_TL_TAG (for example "gion" or
-- "gioff") to name the outputs: transl_<tag>.png and its log, plus
-- transl_scan.png from Scanline for comparison of the Standard cards.
global GR_TL_TAG
(
    local outDir = (GR_TESTS + @"output\")
    local out = createFile (outDir + "translucency_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"TLTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldEnv = environmentMap, oldUse = useEnvironmentMap
    useEnvironmentMap = false
    local tag = if GR_TL_TAG == undefined then "run" else GR_TL_TAG

    local cam = targetCamera name:"TLTestCam" pos:[0, -620, 90] fov:60 \
                    target:(targetObject name:"TLTestCam.Target" pos:[0, 0, 55])
    local fl = plane name:"TLTestFloor" length:1200 width:1600 pos:[0, 0, 0]
    fl.material = GPUPBRMaterial name:"TL Floor" baseColor:(color 120 120 115) roughness:0.7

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
        local green = color 70 150 45
        local m1 = GPUPBRMaterial name:"TL PBR 0" baseColor:green roughness:0.6
        local m2 = GPUPBRMaterial name:"TL PBR 0.5" baseColor:green roughness:0.6
        m2.translucency = 0.5
        local m3 = GPUPBRMaterial name:"TL PBR 0.8 yellow" baseColor:green roughness:0.6
        m3.translucency = 0.8
        m3.translucencyColor = color 255 240 120
        local m4 = StandardMaterial name:"TL Std Blinn" diffuse:green
        local m5 = StandardMaterial name:"TL Std Translucent" diffuse:green
        try ( m5.shaderByName = "Translucent Shader" ) catch ( try (m5.shaderType = 7) catch () )
        try ( m5.translucentColor = color 120 200 80 ) catch ( format "translucentColor: %\n" (getCurrentException()) to:out )
        format "m5 shader: %, props: %\n" m5.shaderByName (getPropNames m5) to:out
        local mats = #(m1, m2, m3, m4, m5)
        for i = 1 to 5 do
        (
            local p = plane name:("TLTestCard_" + i as string) length:100 width:62 \
                          pos:[-280 + (i - 1) * 140, 0, 55] lengthsegs:1 widthsegs:1
            rotate p (angleaxis 90 [1, 0, 0])
            p.material = mats[i]
        )
        -- Low sun behind the cards, shining towards the camera.
        local sunT = targetObject name:"TLTestSun.Target" pos:[0, 0, 40]
        local sun = TargetDirectionallight name:"TLTestSun" pos:[0, 700, 260] target:sunT \
                        multiplier:1.2 castShadows:true hotspot:900 falloff:1000
        -- A dim fill from the front so the dark cards are visible.
        local fill = omniLight name:"TLTestFill" pos:[0, -500, 300] multiplier:0.12 castShadows:false

        grab ("transl_" + tag + ".png") ("transl_" + tag + "_log.txt") cam
        local gpu = renderers.current
        renderers.current = Default_Scanline_Renderer()
        grab "transl_scan.png" undefined cam
        renderers.current = gpu
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    delete (for o in objects where matchPattern o.name pattern:"TLTest*" collect o)
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
