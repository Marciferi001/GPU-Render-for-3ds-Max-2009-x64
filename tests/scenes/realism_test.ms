if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: real-scenario scenes for the realism features. Self-contained
-- (RSTest*): each scene is built, rendered at 960x540 with GI on, deleted.
-- Every scene renders twice - "plain" (new features off) and "real" (on) -
-- so the pair shows what the features add. Outputs in tests\output:
--   rs_product_<plain|real>.png  car-paint teapot on a studio sweep: clear coat,
--                                filmic, bloom
--   rs_interior_<..>.png         room, sun through a window: sun shafts in a
--                                haze medium, Russian roulette GI (3 -> 12)
--   rs_ocean_<..>.png            ocean (GPURender_Ocean.ms) at a low sun: aerial
--                                perspective, glare on the sun glints
--   rs_wax_<..>.png              candle, soap and velvet: subsurface, sheen
--   rs_jewel_<..>.png            gems on black: dispersion, glare
--   rs_lens_<..>.png             street of boxes: chromatic aberration,
--                                distortion, grain, filmic
--   rs_dispersion_<..>.png       glass ball in front of light bars: dispersion
--                                (colour fringes towards the ball's rim)
--   rs_drink_<..>.png            water, ice and a straw in a glass: nesting priority
--   rs_clouds_<..>.png           field under a blue sky: clouds, low-noise sampling
--   rs_<scene>_<..>_log.txt      the render log; rs_out.txt  errors, times
-- Textures: photo textures from the Total Textures library (3DTotal) are used
-- when GR_TT_DIR points at it (default: the render machine's copy); without
-- it every surface falls back to its plain colour. The library is licensed:
-- its files are never copied into this repository, and images rendered with
-- them are kept out of tests\reference (see tests\README.md).
filein (GR_TESTS + "gr_options.ms")
global GROceanBatch = true
global GR_SAVE_GRS
filein (GR_TESTS + @"..\scripts\GPURender_Ocean.ms")
global GR_TT_DIR
if GR_TT_DIR == undefined do GR_TT_DIR = @"C:\Users\marciferi\Documents\Total Textures\"
(
    local outDir = GR_TESTS + @"output\"
    local out = createFile (outDir + "rs_out.txt")
    fn clean = delete (for o in objects where matchPattern o.name pattern:"RSTest*" collect o)
    fn pbr nm base metal rough trans:0.0 ior:1.5 =
    (
        local m = GPUPBRMaterial name:("RS " + nm)
        m.baseColor = base; m.metallic = metal; m.roughness = rough
        m.transmission = trans; m.ior = ior
        m
    )
    -- Total Textures: a map by volume ("v06") and file name, or undefined.
    fn ttFind vol fname =
    (
        local found = undefined
        if GR_TT_DIR != undefined and doesFileExist GR_TT_DIR do
            for v in getDirectories (GR_TT_DIR + "*") where found == undefined and matchPattern v pattern:("*ttex_" + vol + "*") do
                for w in getDirectories (v + "*") where found == undefined do
                    if doesFileExist (w + @"maps\" + fname) do found = w + @"maps\" + fname
        found
    )
    fn ttBitmap path = (local b = Bitmaptexture filename:path; b.coords.blur = 0.5; b)
    -- Its bump map (name + "b"), if the library has one.
    fn ttBump path = (local b = (getFilenamePath path) + (getFilenameFile path) + "b.jpg"; if doesFileExist b then ttBitmap b else undefined)
    -- Standard material with the photo as diffuse and its bump.
    fn ttStd nm vol fname fallback spec:15 gloss:25 bumpAmt:40 =
    (
        local m = StandardMaterial name:("RS " + nm) diffuse:fallback specularLevel:spec glossiness:gloss
        local p = ttFind vol fname
        if p != undefined do
        (
            m.diffuseMap = ttBitmap p
            local b = ttBump p
            if b != undefined do (m.bumpMap = b; m.bumpMapAmount = bumpAmt)
        )
        m
    )
    -- Photo as a GPU PBR material's base colour (keeps sheen, coat, SSS).
    fn ttPbr m vol fname = (local p = ttFind vol fname; if p != undefined do m.baseColorMap = ttBitmap p; m)
    -- Box mapping repeating every 'size' units (real-world scale).
    fn uvw o size = addModifier o (Uvwmap maptype:4 length:size width:size height:size)
    -- Sky photo (360 x ~105 degree panorama) as a cylindrical environment.
    fn ttSky vol fname =
    (
        local p = ttFind vol fname
        if p != undefined do
        (
            local b = Bitmaptexture filename:p
            environmentMap = b; useEnvironmentMap = true
            -- environment, cylindrical (set after assigning: Max makes a new
            -- environment map screen-mapped)
            b.coords.mappingType = 1; b.coords.mapping = 1
        )
        p != undefined
    )
    fn tryP m nm v out = try (setProperty m nm v) catch (format "  no property % on %\n" nm m to:out)
    fn grab nm cam out =
    (
        local path = (GR_TESTS + @"output\") + nm + ".png"
        if doesFileExist path do deleteFile path
        -- global GR_SAVE_GRS = #("rs_drink_real", ..): also write these scenes for grtest.exe
        if classof GR_SAVE_GRS == Array and findItem GR_SAVE_GRS nm > 0 do
            GPURender.saveScene ((GR_TESTS + @"output\") + nm + ".grs")
        local t0 = timeStamp()
        render camera:cam outputSize:[960, 540] vfb:true outputfile:path
        format "% %s\n" nm ((timeStamp() - t0) / 1000.0) to:out
        local dst = (GR_TESTS + @"output\") + nm + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )
    -- The two variants: the scene's feature options on top of a fixed base.
    fn pair nm cam opts out =
    (
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 4; grSet "antialiasing" 4
        grab ("rs_" + nm + "_plain") cam out
        for o in opts do grSet o[1] o[2]
        grab ("rs_" + nm + "_real") cam out
        grRestore()
    )
    clean()
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldBg = backgroundColor, oldUse = useEnvironmentMap, oldEnv = environmentMap
    useEnvironmentMap = false
    format "Total Textures: %\n" (if ttFind "v06" "wood03.jpg" != undefined then GR_TT_DIR else "not found (plain colours)") to:out

    -- 1 Product shot ------------------------------------------------------
    try
    (
        backgroundColor = color 20 20 22
        local sweep = plane name:"RSTestSweep" length:2000 width:2000 pos:[0, 0, 0]
        sweep.material = pbr "sweep" (color 200 200 200) 0.0 0.6
        local back = plane name:"RSTestBack" length:600 width:2000 pos:[0, 500, 300]
        rotate back (angleaxis 90 [1, 0, 0])
        back.material = sweep.material
        local slab = box name:"RSTestSlab" length:260 width:360 height:8 pos:[0, 0, 0] mapcoords:true
        slab.material = ttStd "marble" "v16" "marble05.jpg" (color 200 205 210) spec:60 gloss:70 bumpAmt:5
        uvw slab 300
        local pot = teapot name:"RSTestPot" radius:60 segs:16 pos:[0, 0, 8]
        local paint = pbr "car paint" (color 150 10 15) 0.3 0.45
        pot.material = paint
        local soft = plane name:"RSTestSoftbox" length:300 width:500 pos:[-150, -250, 450]
        rotate soft (angleaxis -130 [1, 0, 0])
        local lm = pbr "softbox" (color 255 255 255) 0.0 1.0
        lm.emissionColor = color 255 250 240; lm.emissionStrength = 6.0
        soft.material = lm
        local key = omniLight name:"RSTestKey" pos:[300, -300, 400] multiplier:0.6 castShadows:true
        local cam = targetCamera name:"RSTestCam" pos:[0, -420, 160] fov:40 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 0, 45])
        pot.material = copy paint            -- plain: no coat
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 4; grSet "antialiasing" 4
        grab "rs_product_plain" cam out
        tryP paint #coat 1.0 out; tryP paint #coatRoughness 0.05 out
        pot.material = paint
        grSet "filmic" 1; grSet "bloom" 0.08
        grab "rs_product_real" cam out
        grRestore()
    )
    catch (format "product ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 2 Interior with sun shafts -----------------------------------------
    try
    (
        backgroundColor = color 150 190 240
        local wm = pbr "walls" (color 210 205 195) 0.0 0.8
        local fl = box name:"RSTestFloor" length:600 width:600 height:10 pos:[0, 0, -10]
        local ce = box name:"RSTestCeiling" length:600 width:600 height:10 pos:[0, 0, 300]
        local wB = box name:"RSTestWallB" length:10 width:600 height:300 pos:[0, 300, 0]
        local wL = box name:"RSTestWallL" length:600 width:10 height:300 pos:[-300, 0, 0]
        -- right wall with a window hole: four boxes around it
        local r1 = box name:"RSTestWallR1" length:600 width:10 height:100 pos:[300, 0, 0]
        local r2 = box name:"RSTestWallR2" length:600 width:10 height:80 pos:[300, 0, 220]
        local r3 = box name:"RSTestWallR3" length:220 width:10 height:120 pos:[300, -190, 100]
        local r4 = box name:"RSTestWallR4" length:220 width:10 height:120 pos:[300, 190, 100]
        wm = ttStd "plaster walls" "v06" "wall07.jpg" (color 210 205 195) spec:5 bumpAmt:20
        for o in #(fl, ce, wB, wL, r1, r2, r3, r4) do (o.material = wm; uvw o 250)
        fl.material = ttStd "wood floor" "v06" "wood03.jpg" (color 140 90 55) spec:45 gloss:45 bumpAmt:15
        local rug = box name:"RSTestRug" length:200 width:280 height:1 pos:[-60, 60, 0] mapcoords:true
        rug.material = ttStd "rug" "v16" "rug01.jpg" (color 140 30 30) spec:0 bumpAmt:30
        local sofa = box name:"RSTestSofa" length:90 width:220 height:60 pos:[-150, 150, 0] mapcoords:true
        sofa.material = ttStd "sofa" "v06" "fabric_03.jpg" (color 40 70 110) spec:5 bumpAmt:40
        uvw sofa 80
        ttSky "v18" "cumulus_03.jpg"
        local sunT = targetObject name:"RSTestSun.Target" pos:[0, 0, 0]
        local sun = TargetDirectionallight name:"RSTestSun" pos:[900, -300, 700] target:sunT \
                        multiplier:3.0 castShadows:true hotspot:1500 falloff:1600
        local sky = Skylight name:"RSTestSky" pos:[0, 0, 900] multiplier:0.6
        local cam = targetCamera name:"RSTestCam" pos:[-250, -200, 150] fov:70 \
                        target:(targetObject name:"RSTestCam.Target" pos:[300, 0, 130])
        pair "interior" cam #(#("giMaxBounces", 12), #("mediumDensity", 0.002), #("mediumAlbedo", 0.95), \
                              #("mediumAnisotropy", 0.6), #("mediumDistance", 0), #("filmic", 1)) out
    )
    catch (format "interior ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 3 Sunset ocean ------------------------------------------------------
    try
    (
        backgroundColor = color 230 150 90
        ttSky "v18" "stratocumulus_08.jpg"
        local sea = grMakeOcean size:3000 segs:120 grid:12 wind:9.0 windDir:20 unitsPerMetre:10.0 rseed:3 name:"RSTestOcean"
        sea.material = pbr "water" (color 255 255 255) 0.0 0.05 trans:1.0 ior:1.33
        sea.material.absorptionColor = color 20 90 110; sea.material.absorptionDistance = 60.0
        -- Flat water beyond the waves out to the horizon (distant waves are
        -- too small to see), and a sea floor under both.
        local farSea = plane name:"RSTestFarSea" length:40000 width:40000 pos:[0, 21500, 0]
        farSea.material = sea.material
        local bed = plane name:"RSTestSeabed" length:60000 width:60000 pos:[0, 0, -200]
        bed.material = pbr "sea floor" (color 60 70 50) 0.0 0.9
        local sunT = targetObject name:"RSTestSun.Target" pos:[0, 0, 0]
        local sun = TargetDirectionallight name:"RSTestSun" pos:[0, 3000, 250] target:sunT \
                        multiplier:2.5 rgb:(color 255 190 120) castShadows:true hotspot:6000 falloff:6100
        local sky = Skylight name:"RSTestSky" pos:[0, 0, 900] multiplier:0.5
        local cam = targetCamera name:"RSTestCam" pos:[0, -1500, 60] fov:55 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 1000, 20])
        pair "ocean" cam #(#("aerialDistance", 4000), #("glare", 0.06), #("bloom", 0.05), #("filmic", 1)) out
    )
    catch (format "ocean ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 4 Wax, soap and velvet ----------------------------------------------
    try
    (
        backgroundColor = color 10 10 12
        local tbl = plane name:"RSTestTable" length:800 width:800 pos:[0, 0, 0]
        local velvet = ttPbr (pbr "velvet" (color 110 15 30) 0.0 0.9) "v16" "fabric04.jpg"
        tbl.material = velvet
        uvw tbl 120
        local candle = cylinder name:"RSTestCandle" radius:30 height:120 sides:48 pos:[-60, 0, 0]
        local wax = pbr "wax" (color 240 220 180) 0.0 0.4
        candle.material = wax
        local soap = sphere name:"RSTestSoap" radius:35 segs:48 pos:[70, -20, 35]
        soap.scale = [1.3, 0.9, 0.6]
        local soapM = pbr "soap" (color 150 220 170) 0.0 0.25
        soap.material = soapM
        local flame = sphere name:"RSTestFlame" radius:6 segs:16 pos:[-60, 0, 132]
        flame.scale = [1, 1, 2]
        local fm = pbr "flame" (color 255 200 120) 0.0 1.0
        fm.emissionColor = color 255 170 80; fm.emissionStrength = 40.0
        flame.material = fm
        local key = omniLight name:"RSTestKey" pos:[-300, 250, 300] multiplier:0.9 castShadows:true
        local rim = omniLight name:"RSTestRim" pos:[200, 400, 120] multiplier:0.6 castShadows:true
        local cam = targetCamera name:"RSTestCam" pos:[0, -330, 140] fov:45 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 0, 50])
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 4; grSet "antialiasing" 4
        grab "rs_wax_plain" cam out
        tryP wax #sssRadius 3.0 out; tryP soapM #sssRadius 2.0 out; tryP velvet #sheen 1.0 out
        grSet "giMaxBounces" 16; grSet "bloom" 0.05; grSet "filmic" 1
        grab "rs_wax_real" cam out
        grRestore()
    )
    catch (format "wax ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 5 Jewellery -------------------------------------------------------
    try
    (
        backgroundColor = color 0 0 0
        local tbl = plane name:"RSTestTable" length:600 width:600 pos:[0, 0, 0]
        tbl.material = pbr "black velvet" (color 8 8 8) 0.0 0.9
        tbl.material.sheen = 0.6
        local gold = pbr "gold" (color 255 195 90) 1.0 0.15
        local ring = torus name:"RSTestRing" radius1:40 radius2:5 segs:64 sides:16 pos:[0, 0, 40]
        rotate ring (angleaxis 75 [1, 0, 0])
        ring.material = gold
        local gemM = pbr "diamond" (color 255 255 255) 0.0 0.0 trans:1.0 ior:2.42
        local gems = #()
        for i = 1 to 3 do
        (
            local g = GeoSphere name:("RSTestGem" + i as string) radius:14 segs:1 baseType:2 \
                          pos:[-70 + (i - 1) * 70, -60, 14]
            g.material = gemM
            append gems g
        )
        -- Studio for gems: a white backdrop and two softboxes to sparkle in.
        local bd = plane name:"RSTestBackdrop" length:400 width:900 pos:[0, 250, 150]
        rotate bd (angleaxis 90 [1, 0, 0])
        bd.material = pbr "backdrop" (color 230 230 230) 0.0 0.8
        for sx in #(-1, 1) do
        (
            local sb = plane name:"RSTestSoftbox" length:120 width:200 pos:[sx * 220, -150, 260]
            sb.dir = normalize ([0, -40, 20] - sb.pos)
            local em = pbr "softbox" (color 255 255 255) 0.0 1.0
            em.emissionColor = color 255 255 255; em.emissionStrength = 8.0
            sb.material = em
        )
        local spot = targetSpot name:"RSTestSpot" pos:[100, -200, 400] multiplier:2.0 castShadows:true \
                        hotspot:25 falloff:35 target:(targetObject name:"RSTestSpot.Target" pos:[0, -30, 20])
        local cam = targetCamera name:"RSTestCam" pos:[0, -280, 160] fov:35 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, -20, 20])
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 4; grSet "antialiasing" 4; grSet "maxDepth" 12
        grab "rs_jewel_plain" cam out
        tryP gemM #dispersion 0.044 out
        grSet "glare" 0.08; grSet "glareSpikes" 6; grSet "bloom" 0.04; grSet "filmic" 1
        grab "rs_jewel_real" cam out
        grRestore()
    )
    catch (format "jewel ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 6 Lens / camera look -------------------------------------------------
    try
    (
        backgroundColor = color 120 160 220
        local road = plane name:"RSTestRoad" length:4000 width:400 pos:[0, 1500, 0]
        road.material = ttStd "cobbles" "v01" "paving06.jpg" (color 50 50 52) spec:20 bumpAmt:60
        uvw road 150
        ttSky "v18" "cumulus_01.jpg"
        local facades = #("hungary01.jpg", "hungary03.jpg", "hungary05.jpg", "hungary07.jpg", "hungary09.jpg", \
                          "hungary11.jpg", "italy01.jpg", "italy03.jpg", "italy05.jpg", "england_02.jpg")
        seed 7
        for i = 1 to 20 do
        (
            local sx = if mod i 2 == 0 then 1 else -1
            local h = random 150 600
            local b = box name:("RSTestHouse" + i as string) length:180 width:160 height:h \
                          pos:[sx * 300, (i / 2) * 260, 0]
            b.material = ttStd ("house" + i as string) "v12" facades[1 + mod (i - 1) facades.count] \
                             (color (random 120 230) (random 110 210) (random 100 190)) spec:10 bumpAmt:20
            addModifier b (Uvwmap maptype:4 length:180 width:160 height:h)
        )
        local sunT = targetObject name:"RSTestSun.Target" pos:[0, 0, 0]
        local sun = TargetDirectionallight name:"RSTestSun" pos:[1500, -800, 1500] target:sunT \
                        multiplier:2.2 castShadows:true hotspot:4000 falloff:4100
        local sky = Skylight name:"RSTestSky" pos:[0, 0, 900] multiplier:0.5
        local cam = targetCamera name:"RSTestCam" pos:[0, -300, 170] fov:75 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 1500, 150])
        pair "lens" cam #(#("chromaticAberration", 0.006), #("lensDistortion", -0.12), #("filmGrain", 0.25), \
                          #("filmic", 1), #("aerialDistance", 6000)) out
    )
    catch (format "lens ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 7 Dispersion close-up ------------------------------------------------
    -- A glass ball in front of thin white light bars: towards the rim the
    -- ball bends the view strongly, so each bar splits into colours. (A
    -- prism seen face-on only reflects internally: no light gets through.)
    try
    (
        backgroundColor = color 0 0 0
        local barM = pbr "light bar" (color 255 255 255) 0.0 1.0
        barM.emissionColor = color 255 255 255; barM.emissionStrength = 6.0
        -- Bars over a tall wall: the ball bends the view strongly, so
        -- the bars must fill far more than the frame.
        for i = 0 to 39 do
        (
            local b = box name:("RSTestBar" + i as string) length:2 width:400 height:4 pos:[0, 120, -200 + i * 12]
            b.material = barM
        )
        local wallP = plane name:"RSTestWall" length:500 width:500 pos:[0, 122, 50]
        rotate wallP (angleaxis 90 [1, 0, 0])
        wallP.material = pbr "dark wall" (color 25 25 28) 0.0 0.8
        local fillP = omniLight name:"RSTestFill" pos:[-150, -150, 200] multiplier:0.4 castShadows:false
        local pr = sphere name:"RSTestBall" radius:30 segs:64 pos:[0, 20, 50]
        local glassP = pbr "flint glass" (color 255 255 255) 0.0 0.0 trans:1.0 ior:1.62
        pr.material = glassP
        local cam = targetCamera name:"RSTestCam" pos:[0, -130, 50] fov:45 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 60, 50])
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 8; grSet "antialiasing" 4; grSet "maxDepth" 12
        grab "rs_dispersion_plain" cam out
        tryP glassP #dispersion 0.06 out
        grab "rs_dispersion_real" cam out
        grRestore()
    )
    catch (format "dispersion ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 8 Drink (nested glass, water and ice) ---------------------------------
    -- Water reaches slightly into the glass wall, ice sticks out of the water;
    -- the nesting priorities say which one is really there.
    try
    (
        backgroundColor = color 150 170 200
        -- Turned solid from a closed outline (radius, height); normals outwards.
        fn turned nm pts mtl =
        (
            local sh = splineShape name:nm
            addNewSpline sh
            for q in pts do addKnot sh 1 #corner #line [q[1], q[2], 0]
            close sh 1
            updateShape sh
            addModifier sh (Lathe segs:64 weldCore:true degrees:360)
            convertToMesh sh
            rotate sh (angleaxis 90 [1, 0, 0])
            local vol = 0.0
            for i = 1 to sh.numfaces do
            (
                local f = getFace sh i
                vol += dot (getVert sh f.x) (cross (getVert sh f.y) (getVert sh f.z))
            )
            if vol < 0 do for i = 1 to sh.numfaces do (local f = getFace sh i; setFace sh i f.x f.z f.y)
            meshop.autoSmooth sh #{1..sh.numfaces} 40
            update sh
            sh.material = mtl
            sh
        )
        local table = plane name:"RSTestTable" length:900 width:900 pos:[0, 0, 0]
        table.material = ttStd "table" "v06" "wood03.jpg" (color 140 90 55) spec:30 gloss:40 bumpAmt:15
        uvw table 250
        local back = plane name:"RSTestBack" length:300 width:900 pos:[0, 250, 150]
        rotate back (angleaxis 90 [1, 0, 0])
        back.material = StandardMaterial name:"RS checker" diffuseMap:(checker color1:(color 220 220 215) color2:(color 90 120 150))
        back.material.diffuseMap.coords.U_Tiling = 12; back.material.diffuseMap.coords.V_Tiling = 4
        local gm = pbr "drinking glass" (color 255 255 255) 0.0 0.0 trans:1.0 ior:1.5
        local wm2 = pbr "water in glass" (color 255 255 255) 0.0 0.0 trans:1.0 ior:1.33
        wm2.absorptionColor = color 170 225 235; wm2.absorptionDistance = 60.0
        local im = pbr "ice" (color 255 255 255) 0.0 0.05 trans:1.0 ior:1.31
        turned "RSTestGlass" #([0, 0.5], [28, 0.5], [32, 90], [30, 90], [26, 4.5], [0, 4.5]) gm
        turned "RSTestWater" #([0, 3.5], [27, 3.5], [29.6, 65], [0, 65]) wm2
        local ice1 = chamferBox name:"RSTestIce1" length:17 width:17 height:17 fillet:2 filletsegs:3 pos:[-9, -4, 50]
        rotate ice1 (eulerangles 20 15 30)
        local ice2 = chamferBox name:"RSTestIce2" length:16 width:16 height:16 fillet:2 filletsegs:3 pos:[11, 5, 47]
        rotate ice2 (eulerangles -15 25 10)
        ice1.material = im; ice2.material = im
        local straw = cylinder name:"RSTestStraw" radius:2.2 height:120 sides:24 pos:[-12, 6, 8]
        rotate straw (angleaxis 14 [0, 1, 0])
        straw.material = pbr "straw" (color 200 30 30) 0.0 0.4
        local soft = plane name:"RSTestSoftbox" length:200 width:300 pos:[-180, -160, 280]
        soft.dir = normalize ([0, 0, 40] - soft.pos)
        local lm = pbr "softbox" (color 255 255 255) 0.0 1.0
        lm.emissionColor = color 255 250 240; lm.emissionStrength = 7.0
        soft.material = lm
        local key = omniLight name:"RSTestKey" pos:[250, -200, 300] multiplier:0.6 castShadows:true
        local cam = targetCamera name:"RSTestCam" pos:[0, -250, 95] fov:32 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 0, 48])
        grSet "gi" 1; grSet "giBounces" 3; grSet "giPaths" 8; grSet "antialiasing" 4; grSet "maxDepth" 14
        grab "rs_drink_plain" cam out
        gm.priority = 3; im.priority = 2; wm2.priority = 1
        grSet "clampBounceOnly" 1
        grab "rs_drink_real" cam out
        grRestore()
    )
    catch (format "drink ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    -- 9 Clouds -----------------------------------------------------------
    try
    (
        backgroundColor = color 70 120 200
        local field = plane name:"RSTestField" length:20000 width:20000 pos:[0, 9000, 0]
        field.material = ttStd "field" "v01" "ground01.jpg" (color 90 110 50) spec:0 bumpAmt:30
        uvw field 400
        for i = 1 to 3 do
        (
            local b = box name:("RSTestHouse" + i as string) length:300 width:400 height:250 pos:[-700 + i * 420, 900 + i * 500, 0]
            b.material = ttStd ("cloud house" + i as string) "v12" "hungary05.jpg" (color 200 190 170) spec:10 bumpAmt:20
            uvw b 300
        )
        local sunT = targetObject name:"RSTestSun.Target" pos:[0, 0, 0]
        local sun = TargetDirectionallight name:"RSTestSun" pos:[-2600, 1500, 2200] target:sunT \
                        multiplier:1.3 rgb:(color 255 244 225) castShadows:true hotspot:20000 falloff:20100
        local sky = Skylight name:"RSTestSky" pos:[0, 0, 900] multiplier:0.6
        local cam = targetCamera name:"RSTestCam" pos:[0, -500, 70] fov:70 \
                        target:(targetObject name:"RSTestCam.Target" pos:[0, 1500, 560])
        pair "clouds" cam #(#("cloudCover", 0.42), #("lowNoiseSampling", 1)) out
    )
    catch (format "clouds ERROR: %\n" (getCurrentException()) to:out)
    clean(); useEnvironmentMap = false

    backgroundColor = oldBg; useEnvironmentMap = oldUse; environmentMap = oldEnv
    unhide hideList
    for l in lightsOn do l.on = true
    format "done\n" to:out
    close out
)
