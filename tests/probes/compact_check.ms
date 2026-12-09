-- Compact scene data (packed normals, 8-bit BVH boxes): renders the same
-- scenes before and after a change so the images can be compared. Scene:
-- a floor, smooth teapots, 16 instanced teapots (top-level BVH), and a
-- copy of it all 100000 units from the origin (camera 2) where quantised
-- boxes are coarsest. GI on, 2 x 2 antialiasing, 4 paths, noise threshold
-- 0, denoiser off. Saves output/compact_<CCTag>_near.png / _far.png and
-- copies the render logs. CCHeavy = true adds 400 teapots (1.6 million
-- triangles) for memory and speed.
(
    resetMaxFile #noPrompt
    local tag = if CCTag != undefined then CCTag else "test"
    fn makeSet base =
    (
        local fl = plane length:600 width:600 pos:base
        fl.material = StandardMaterial name:"CC Floor" diffuse:(color 170 170 170)
        local m = StandardMaterial name:"CC Teapot" diffuse:(color 200 90 60) specularLevel:60 glossiness:40
        local t = teapot radius:30 segments:8 pos:(base + [-120, 0, 0]) material:m
        local s = sphere radius:35 segments:48 pos:(base + [120, 0, 35]) material:m
        for i = 0 to 15 do
        (
            local c = instance t
            c.pos = base + [-150 + (mod i 4) * 100, 150 + (i / 4) * 60, 0]
            c.rotation = eulerAngles 0 0 (i * 23)
            c.scale = [0.4, 0.4, 0.4]
        )
        if CCHeavy == true do
            for i = 0 to 399 do
                teapot radius:6 segments:16 pos:(base + [-280 + (mod i 20) * 28, -280 + (i / 20) * 12, 0]) material:m
        Targetcamera fov:50 pos:(base + [0, -520, 300]) target:(targetObject pos:(base + [0, 30, 20]))
    )
    local c1 = makeSet [0, 0, 0]
    local c2 = makeSet [100000, 100000, 0]
    omniLight pos:[-200, -300, 400] castShadows:true
    omniLight pos:[100000 - 200, 100000 - 300, 400] castShadows:true
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1
    GPURender.setOption "antialiasing" 2
    GPURender.setOption "giPaths" 4
    GPURender.setOption "noiseThreshold" 0
    GPURender.setOption "denoise" 0
    local out = GR_TESTS + @"output\"
    for v in #(#(c1, "near"), #(c2, "far")) do
    (
        local t0 = timeStamp()
        local bm = render camera:v[1] outputSize:[640, 480] vfb:false quiet:true
        local ms = timeStamp() - t0
        local f = out + "compact_" + tag + "_" + v[2] + ".png"
        deleteFile f
        bm.filename = f
        save bm
        close bm
        local lg = out + "compact_" + tag + "_" + v[2] + "_log.txt"
        deleteFile lg
        copyFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt") lg
        format "compact_check: % % took % ms\n" tag v[2] ms
    )
)
