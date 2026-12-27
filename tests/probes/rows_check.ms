-- The last open rows of the tracker: Architectural/Raytrace, Blend family (also nested),
-- Matte/Shadow with a photo background and its alpha, fire as a light, Velocity and Shadow
-- elements. output\rows.txt, pictures output\bh\row_*.png
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
global GR_ROWS2, GR_FIREONLY
global MRWhich = #("gpu"), MROnly = #("arch*", "ray*", "blend*", "double*", "top*", "composite", "shellac", "matte*")
if GR_ROWS2 != true do fileIn (GR_TESTS + "probes\\mtl_refs.ms")
(
    local lg = createFile (GR_TESTS + @"output\rows.txt")
    local pa = GR_TESTS + @"output\bh\row_"
    fn opt n v = GPURender.setOption n v
    fn std c = StandardMaterial diffuse:c specularLevel:0
    fn base r =
    (
        resetMaxFile #noPrompt
        renderers.current = if r == "scan" then Default_Scanline_Renderer() else GPU_Render()
        if r != "scan" do ( opt "gi" 0; opt "denoise" 0; opt "antialiasing" 4 )
        backgroundColor = color 90 120 160
        local li = targetDirectionalLight pos:[-150, -200, 260] target:(targetObject pos:[0, 0, 0]) castShadows:true hotspot:800 falloff:900
        li.shadowGenerator = raytraceShadow()
        targetCamera pos:[0, -260, 130] fov:45 target:(targetObject pos:[0, 0, 22])
    )
    -- sum of the differences of two pictures, colour and alpha
    fn diff a b =
    (
        local s = 0.0, sa = 0.0, n = 0
        for y = 0 to a.height - 1 by 2 do
        (
            local p = getPixels a [0, y] a.width, q = getPixels b [0, y] b.width
            for i = 1 to p.count by 2 do ( s += (abs (p[i].r - q[i].r) + abs (p[i].g - q[i].g) + abs (p[i].b - q[i].b)) / 3.0; sa += abs (p[i].a - q[i].a); n += 1 )
        )
        #(s / n, sa / n)
    )
    fn mean a = ( local s = 0.0, n = 0; for y = 0 to a.height - 1 by 2 do for p in (getPixels a [0, y] a.width) do ( s += (p.r + p.g + p.b) / 3.0; n += 1 ); s / n )
    fn both nm f =
    (
        local b = #()
        for r in #("scan", "gpu") do ( local c = base r; f(); append b (render camera:c outputSize:[400, 240] vfb:false quiet:true outputfile:(pa + nm + "_" + r + ".png")) )
        local d = diff b[1] b[2]
        format "% colour % alpha % (0..255)\n" nm d[1] d[2] to:lg; flush lg
        for x in b do close x
    )
    -- mixes inside each other and inside Multi/Sub-Object
    fn nested =
    (
        plane length:600 width:600 material:(std (color 170 170 165))
        local a = Blend map1:(std (color 200 60 40)) map2:(std (color 40 90 200)) mask:(local c = checker(); c.coords.U_Tiling = 6; c.coords.V_Tiling = 4; c)
        local t = TopBottom topMaterial:(std (color 230 230 235)) bottomMaterial:a position:60 blend:20
        local d = DoubleSided material1:t material2:(std (color 40 190 60))
        local m = multimaterial numsubs:3; m.materialList[1] = a; m.materialList[2] = t; m.materialList[3] = d
        sphere radius:30 segs:48 pos:[-75, 0, 30] mapcoords:true material:t
        local b = box length:45 width:45 height:55 mapcoords:true material:m; convertToMesh b
        for i = 1 to b.numfaces do setFaceMatID b i (1 + mod ((i - 1) / 2) 3)
        update b
        local o = sphere radius:30 segs:48 hemisphere:0.5 pos:[75, 0, 30] mapcoords:true material:d; addModifier o (edit_mesh()); rotate o (eulerangles 200 0 0)
    )
    fn mattePhoto =
    (
        local e = bitmaptexture filename:(GR_TESTS + @"data\cc0\brick01.jpg"); environmentMap = e; e.coords.mappingType = 1; e.coords.mapping = 3; useEnvironmentMap = true
        plane length:600 width:600 material:(MatteShadow())
        sphere radius:30 segs:48 pos:[-30, 0, 30] material:(std (color 200 80 60))
        box length:40 width:40 height:70 pos:[45, -40, 0] material:(MatteShadow receiveShadows:false)
        teapot radius:20 pos:[60, 30, 0] material:(std (color 60 120 200))
    )
    if GR_FIREONLY != true do try (both "nested" nested) catch (format "nested %\n" (getCurrentException()) to:lg)
    if GR_FIREONLY != true do try (both "matte_photo" mattePhoto) catch (format "matte %\n" (getCurrentException()) to:lg)

    -- Fire: with the fire light and little GI, against bounce light only and very many paths.
    try
    (
        fn fireRoom fl paths nm =
        (
            local c = base "gpu"
            delete lights; omniLight enabled:false      -- (without any light Max adds its own)
            backgroundColor = black
            opt "gi" 1; opt "giPaths" paths; opt "giBounces" 3; opt "fireLight" fl; opt "antialiasing" 4; opt "exposure" 4
            local w = std (color 180 175 170)
            box width:400 length:400 height:4 pos:[0, 0, -4] material:w; box width:400 length:4 height:200 pos:[0, 100, 0] material:w; box width:4 length:400 height:200 pos:[-130, 0, 0] material:w
            sphere radius:20 segs:32 pos:[55, -20, 20] material:(std (color 90 140 200))
            local v = box width:43 length:35 height:90 pos:[-10, 20, 0]; v.renderable = false; v.boxMode = true
            setUserProp v "gr_volume" ("\"" + GR_TESTS + "data\\smoke_test_0003.grv\"")
            local t0 = timeStamp(), b = render camera:c outputSize:[320, 192] vfb:false quiet:true outputfile:(pa + "fire_" + nm + ".png")
            format "fire % mean % in % s\n" nm (mean b) ((timeStamp() - t0) / 1000.0) to:lg; flush lg
            b
        )
        local r = fireRoom 0.0 512 "ref", a = fireRoom 1.0 64 "light", b = fireRoom 0.0 64 "bounce"
        format "difference from the long render: with the fire light %, bounce light only %\n" (diff r a)[1] (diff r b)[1] to:lg
        fn noGi = ( local c = fireRoom 1.0 1 "nogi"; opt "gi" 0; local d = render camera:(for x in cameras where superClassOf x == camera collect x)[1] outputSize:[320, 192] vfb:false quiet:true outputfile:(pa + "fire_nogi.png"); format "without GI: mean %\n" (mean d) to:lg; close c; close d )
        noGi()
        close r; close a; close b
    ) catch (format "fire %\n" (getCurrentException()) to:lg)

    -- Shadow and Velocity elements.
    if GR_FIREONLY != true do for r in #("scan", "gpu") do try
    (
        local c = base r
        plane length:600 width:600 material:(std (color 170 170 165))
        sphere radius:30 segs:48 pos:[-60, 0, 30] material:(std (color 200 80 60))
        local bx = box name:"Mover" length:40 width:40 height:50 pos:[60, 0, 0] material:(std (color 60 110 190))
        animate on ( at time 0 bx.pos = [60, 0, 0]; at time 10 bx.pos = [90, 0, 0] )
        local rm = maxOps.GetCurRenderElementMgr(); rm.RemoveAllRenderElements(); rm.SetElementsActive true
        for k in #(ShadowRenderElement, MotionRenderElement) do
        (
            local x = k elementName:(k as string)
            if k == MotionRenderElement do ( try (x.velocityOn = true) catch (); if r == "scan" do format "motion element: %\n" (for p in getPropNames x collect #(p, getProperty x p)) to:lg )
            rm.AddRenderElement x
            rm.SetRenderElementFilename (rm.NumRenderElements() - 1) (pa + "el_" + r + "_" + (substring (k as string) 1 3) + ".png")
        )
        if r == "gpu" do opt "motionBlur" 0
        close (render camera:c frame:5 outputSize:[400, 240] vfb:false quiet:true outputfile:(pa + "el_" + r + ".png"))
        rm.RemoveAllRenderElements()
        format "elements % ok\n" r to:lg; flush lg
    ) catch (format "elements % %\n" r (getCurrentException()) to:lg)
    resetMaxFile #noPrompt
    format "done\n" to:lg; close lg; format "rows: done\n"
)
