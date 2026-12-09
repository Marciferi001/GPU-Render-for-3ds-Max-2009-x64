if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: render elements. Self-contained: builds its own objects and
-- camera (RETest*), adds render elements, renders, saves every element as
-- .hdr (and .png) in tests\output\elements\, then removes the objects and
-- the elements again and restores the scene.
-- Objects: red GPU PBR plastic, PBR glass, Standard mirror (Raytrace map),
-- a glowing sphere and a Standard box, with Object IDs 1-5 and material
-- effects channels 1-5. Also adds a Shadow element (not supported: should
-- be listed as a warning and left empty).
(
    local outDir = GR_TESTS + @"output\elements\"
    makeDir outDir
    local out = createFile (GR_TESTS + @"output\elements_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"RETest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldEnv = environmentMap, oldUse = useEnvironmentMap, oldBg = backgroundColor
    useEnvironmentMap = false
    backgroundColor = color 80 105 150
    local re = maxOps.GetCurRenderElementMgr()
    local oldCount = re.NumRenderElements()
    local oldActive = re.GetElementsActive()
    local added = #()
    try
    (
        local cam = targetCamera name:"RETestCam" pos:[0, -330, 120] fov:50 \
                        target:(targetObject name:"RETestCam.Target" pos:[0, 0, 25])
        local fl = plane name:"RETestFloor" length:900 width:1200 pos:[0, 0, 0]
        fl.material = StandardMaterial name:"RE Floor" diffuse:(color 160 150 140)
        local s1 = sphere name:"RETestRed" radius:25 segs:48 pos:[-100, 0, 25]
        s1.material = GPUPBRMaterial name:"RE Red" baseColor:(color 200 30 30) roughness:0.3
        local s2 = sphere name:"RETestGlass" radius:25 segs:48 pos:[-35, 0, 25]
        s2.material = GPUPBRMaterial name:"RE Glass" baseColor:white roughness:0.0 transmission:1.0
        local s3 = sphere name:"RETestMirror" radius:25 segs:48 pos:[30, 0, 25]
        local mm = StandardMaterial name:"RE Mirror" diffuse:(color 30 30 30) specularLevel:60 glossiness:50
        mm.reflectionMapEnable = true; mm.reflectionMap = Raytrace(); mm.reflectionMapAmount = 80
        s3.material = mm
        local s4 = sphere name:"RETestGlow" radius:12 segs:32 pos:[-60, 70, 12]
        s4.material = StandardMaterial name:"RE Glow" diffuse:(color 255 200 120) selfIllumAmount:100
        local b5 = box name:"RETestBox" length:40 width:40 height:40 pos:[100, 0, 0]
        b5.material = StandardMaterial name:"RE Box" diffuse:(color 60 120 200) specularLevel:40 glossiness:30
        local objs = #(s1, s2, s3, s4, b5)
        for i = 1 to 5 do
        (
            objs[i].gbufferChannel = i
            try ( objs[i].material.effectsChannel = i ) catch ( format "effectsChannel %: %\n" i (getCurrentException()) to:out )
        )
        local key = omniLight name:"RETestKey" pos:[-150, -200, 260] multiplier:1.0 castShadows:true
        local fill = skylight name:"RETestSky" multiplier:0.4

        -- Render elements (MAXScript class names of Max 2009).
        fn addEl cls nm =
        (
            -- Only real render element classes (some names are also other classes).
            local c = undefined
            for rc in RenderElement.classes where stricmp (rc as string) cls == 0 do c = rc
            local e = if c == undefined then undefined else try (c elementName:nm) catch (undefined)
            if e != undefined then ( re.AddRenderElement e; append added e )
            e
        )
        local eNames = #(#("Diffuse", "RE_Diffuse"), #("Diffuse", "RE_DiffuseUnlit"), #("Specular", "RE_Specular"),
                         #("Reflection", "RE_Reflection"), #("Refraction", "RE_Refraction"),
                         #("Self_Illumination", "RE_SelfIllum"), #("BackgroundRenderElement", "RE_Background"),
                         #("Lighting", "RE_Lighting"), #("Z_Depth", "RE_ZDepth"), #("Alpha", "RE_Alpha"),
                         #("Object_ID", "RE_ObjectID"), #("Material_ID", "RE_MaterialID"),
                         #("ShadowRenderElement", "RE_Shadow"))
        for p in eNames do
        (
            local e = addEl p[1] p[2]
            format "% %: %\n" p[1] p[2] (if e == undefined then "NOT CREATED" else "ok") to:out
        )
        for e in added where e.elementName == "RE_DiffuseUnlit" do try (e.lightingOn = false) catch ()
        for e in added where e.elementName == "RE_ZDepth" do ( e.zMin = 250; e.zMax = 500 )
        re.SetElementsActive true

        local beauty = outDir + "beauty.hdr"
        if doesFileExist beauty do deleteFile beauty
        local ebm = #()
        local bm = render camera:cam outputSize:[960, 540] vfb:false renderElements:true \
                       renderElementBitmaps:&ebm
        bm.filename = beauty; save bm; close bm
        format "element bitmaps: %\n" ebm.count to:out
        for i = 1 to ebm.count do
        (
            local nm = try (re.GetRenderElement (i - 1)).elementName catch ("element" + i as string)
            local b = ebm[i]
            if b == undefined then ( format "  %: undefined\n" nm to:out; continue )
            -- These images belong to Max's element manager: save them as
            -- they are (copying or closing them crashes Max 2009).
            b.filename = outDir + nm + ".hdr"
            save b
            format "  % (% x %)\n" nm b.width b.height to:out
        )
        local logDst = GR_TESTS + @"output\elements_log.txt"
        if doesFileExist logDst do deleteFile logDst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") logDst
        format "done\n" to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    for e in added do try (re.RemoveRenderElement e) catch ()
    re.SetElementsActive oldActive
    delete (for o in objects where matchPattern o.name pattern:"RETest*" collect o)
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    backgroundColor = oldBg
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    close out
)
