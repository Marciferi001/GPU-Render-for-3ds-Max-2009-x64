-- The last features of 3.0: flakes, thin film, hair shading, 360 degree pictures,
-- wax speed. Pictures output\bh\k_*.png, numbers output\test_300k.txt.
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local lg = createFile (GR_TESTS + @"output\test_300k.txt")
    fn opt n v = ( if not (GPURender.setOption n v) do format "option % not set\n" n to:lg )
    fn pbr c = GPUPBRMaterial baseColor:c
    fn base =
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render()
        backgroundColor = color 90 120 160
        local ck = checker(); ck.coords.U_Tiling = 12; ck.coords.V_Tiling = 12; ck.color1 = color 90 90 90; ck.color2 = color 200 200 200
        plane length:600 width:600 lengthsegs:1 widthsegs:1 material:(StandardMaterial diffuseMap:ck specularLevel:0)
        local li = targetDirectionalLight pos:[-150, -200, 260] target:(targetObject pos:[0, 0, 0]) castShadows:true hotspot:800 falloff:900
        li.shadowGenerator = raytraceShadow()
        opt "antialiasing" 4; opt "denoise" 0; opt "gi" 1; opt "giPaths" 8
    )
    fn shot nm c w h =
    (
        local f = GR_TESTS + @"output\bh\k_" + nm + ".png", t0 = timeStamp()
        if doesFileExist f do deleteFile f
        close (render camera:c outputSize:[w, h] vfb:false quiet:true outputfile:f)
        format "% % s\n" nm ((timeStamp() - t0) / 1000.0) to:lg; flush lg
    )
    fn cam1 = targetCamera pos:[0, -260, 130] fov:45 target:(targetObject pos:[0, 0, 22])
    fn three a b c = ( sphere radius:30 segs:64 pos:[-75, 0, 30] material:a; sphere radius:30 segs:64 pos:[0, 0, 30] material:b; sphere radius:30 segs:64 pos:[75, 0, 30] material:c )
    try
    (
        base()
        local a = pbr (color 150 8 10); a.metallic = 0.35; a.roughness = 0.42; a.coat = 1.0; a.flakes = 0.35; a.flakeSize = 0.6
        local b = pbr white; b.transmission = 1.0; b.roughness = 0.0; b.ior = 1.0; b.filmThickness = 420.0; b.filmVariation = 0.6
        local c = pbr (color 6 7 8); c.roughness = 0.04; c.filmThickness = 380.0; c.filmVariation = 0.9
        three a b c; shot "flakes_film" (cam1()) 640 360
        -- the values survive saving and loading
        local f = GR_TESTS + @"output\k_save.max"
        opt "panorama" 2; opt "eyeDistance" 3.0
        saveMaxFile f quiet:true; loadMaxFile f quiet:true useFileUnits:true
        local m = (for o in geometry where classOf o.material == GPUPBRMaterial and o.material.flakes > 0 collect o.material)[1]
        format "saved: flakes % size % panorama % eyes %\n" m.flakes m.flakeSize (GPURender.getOption "panorama") (GPURender.getOption "eyeDistance") to:lg
    ) catch (format "flakes: %\n" (getCurrentException()) to:lg)
    try
    (
        for h = 0 to 2 do
        (
            base(); seed 7
            local hm = pbr (color 74 42 22); hm.roughness = 0.34; hm.hairShading = h
            for g = 0 to 5 do
            (
                -- strands: strips of 8 pieces
                local vs = #(), fs = #()
                for i = 1 to 250 do
                (
                    local o = [random -60.0 60.0, random -12.0 12.0, 85.0], ph = o.x * 0.1
                    for k = 0 to 8 do
                    (
                        local a = k / 8.0, p = o + [8.0 * sin (229.0 * a + 57.3 * ph), -40.0 * a * a, -70.0 * a]
                        append vs p; append vs (p + [0.35, 0.1, 0.0])
                        if k > 0 do ( local n = vs.count; append fs [n - 3, n - 2, n]; append fs [n - 3, n, n - 1] )
                    )
                )
                mesh vertices:vs faces:fs material:hm
            )
            shot ("hair_" + h as string) (cam1()) 480 270
        )
    ) catch (format "hair: %\n" (getCurrentException()) to:lg)
    try
    (
        base(); three (pbr (color 200 60 40)) (pbr (color 60 160 80)) (pbr (color 60 90 200))
        box length:40 width:40 height:120 pos:[0, -420, 0] material:(pbr (color 200 180 40))
        local c = targetCamera pos:[0, -200, 60] fov:45 target:(targetObject pos:[0, 0, 60])
        opt "panorama" 1; shot "pano_mono" c 1024 512
        opt "panorama" 2; opt "eyeDistance" 6.0; shot "pano_stereo" c 800 800
        opt "outlines" 1; opt "panorama" 1; opt "gi" 0; shot "pano_outlines" c 800 400
    ) catch (format "360: %\n" (getCurrentException()) to:lg)
    try
    (
        base()
        local w = pbr (color 246 226 190); w.roughness = 0.4; w.sssRadius = 3.0
        three w w w; shot "wax" (cam1()) 640 360
    ) catch (format "wax: %\n" (getCurrentException()) to:lg)
    resetMaxFile #noPrompt
    format "done\n" to:lg; close lg
    format "test_300k: done\n"
)
