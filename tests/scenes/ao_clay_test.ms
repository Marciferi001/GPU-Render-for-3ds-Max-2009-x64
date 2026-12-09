if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: ambient occlusion element and clay render. Self-contained
-- (ACTest* objects): a floor, a wall, boxes, a teapot and a cut-out leaf
-- card, with the "mr A&D Raw: Ambient Occlusion" render element. Run it
-- once normally and once with "Clay render" ticked in the GPU Render panel,
-- setting GR_AC_TAG to "normal" / "clay": ac_<tag>.png, ac_<tag>_ao.hdr, log.
global GR_AC_TAG
(
    local tag = if GR_AC_TAG == undefined then "run" else GR_AC_TAG
    local outDir = GR_TESTS + @"output\"
    local out = createFile (outDir + "ao_clay_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"ACTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local re = maxOps.GetCurRenderElementMgr()
    local oldActive = re.GetElementsActive()
    local added = undefined
    try
    (
        local cam = targetCamera name:"ACTestCam" pos:[60, -260, 130] fov:50 \
                        target:(targetObject name:"ACTestCam.Target" pos:[0, 0, 30])
        local fl = plane name:"ACTestFloor" length:600 width:600 pos:[0, 0, 0]
        fl.material = StandardMaterial name:"AC Floor" diffuse:(color 120 160 90)
        local wl = box name:"ACTestWall" length:10 width:300 height:120 pos:[0, 70, 0]
        wl.material = StandardMaterial name:"AC Brick" diffuse:(color 170 80 60)
        local b1 = box name:"ACTestBox1" length:40 width:40 height:40 pos:[-70, 20, 0]
        b1.material = GPUPBRMaterial name:"AC Gold" baseColor:(color 230 170 60) metallic:1.0 roughness:0.3
        local b2 = box name:"ACTestBox2" length:25 width:25 height:60 pos:[-70, -35, 0]
        b2.material = StandardMaterial name:"AC Glow" diffuse:(color 255 220 150) selfIllumAmount:100
        local tp = teapot name:"ACTestTeapot" radius:25 pos:[30, 0, 0]
        tp.material = GPUPBRMaterial name:"AC Glass" baseColor:white roughness:0.0 transmission:1.0
        local leaf = plane name:"ACTestLeaf" length:60 width:40 pos:[100, 20, 40]
        rotate leaf (angleaxis 90 [1, 0, 0])
        local lm = StandardMaterial name:"AC Leaf" diffuse:(color 60 140 40)
        lm.opacityMap = Checker size:1 color1:white color2:black
        lm.opacityMap.coords.U_Tiling = 4; lm.opacityMap.coords.V_Tiling = 4
        leaf.material = lm
        local sun = TargetDirectionallight name:"ACTestSun" pos:[-200, -250, 300] \
                        target:(targetObject name:"ACTestSun.Target" pos:[0, 0, 0]) castShadows:true hotspot:500 falloff:600
        local sky = skylight name:"ACTestSky" multiplier:0.5

        local cls = undefined
        for rc in RenderElement.classes where matchPattern (rc as string) pattern:"*Ambient_Occlusion*" do cls = rc
        format "AO element class: %\n" cls to:out
        if cls != undefined do ( added = cls elementName:"AC_AO"; re.AddRenderElement added )
        re.SetElementsActive true

        local ebm = #()
        local bm = render camera:cam outputSize:[960, 540] vfb:false renderElements:true renderElementBitmaps:&ebm
        bm.filename = outDir + "ac_" + tag + ".png"; save bm; close bm
        for i = 1 to ebm.count do
        (
            local nm = try (re.GetRenderElement (i - 1)).elementName catch ("")
            if nm == "AC_AO" do ( ebm[i].filename = outDir + "ac_" + tag + "_ao.hdr"; save ebm[i] )
        )
        local dst = outDir + "ac_" + tag + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    if added != undefined do try (re.RemoveRenderElement added) catch ()
    re.SetElementsActive oldActive
    delete (for o in objects where matchPattern o.name pattern:"ACTest*" collect o)
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
