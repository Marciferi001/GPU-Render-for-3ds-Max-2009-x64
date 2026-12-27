-- Hair shading on a real Hair and Fur object (geometry mode), by GPU PBR Material:
-- off, soft, realistic; blonde against the light too. Pictures output\bh\hf_*.png, output\hair_shade.txt
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local o = createFile (GR_TESTS + @"output\hair_shade.txt")
    for q in #(#("off", 0, false), #("soft", 1, false), #("real", 2, false), #("off_back", 0, true), #("real_back", 2, true)) do try
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render(); backgroundColor = color 60 70 90
        local s = sphere name:"HairBall" radius:40 segs:24 pos:[0, 0, 40]
        local m = GPUPBRMaterial baseColor:(if q[3] then color 206 164 100 else color 74 42 22)
        m.roughness = 0.34; m.hairShading = q[2]
        s.material = m
        plane length:600 width:600 material:(StandardMaterial diffuse:(color 150 150 150) specularLevel:0)
        local hm = HairMod()
        addModifier s hm; try (hm.HairCount = 6000) catch ()
        if q[1] == "off" do for p in getPropNames hm do format "%=%\n" p (try (getProperty hm p) catch ("?")) to:o
        select s; max modify mode; completeRedraw(); max create mode; clearSelection()
        if numEffects == 0 do addEffect (HairEffect())
        (getEffect 1).hairMode = 2
        if q[3] then omniLight pos:[120, 320, 200] castShadows:true else omniLight pos:[-200, -300, 300] castShadows:true
        local cam = Targetcamera fov:32 pos:[0, -260, 110] target:(targetObject pos:[0, 0, 38])
        GPURender.setOption "antialiasing" 4; GPURender.setOption "denoise" 0; GPURender.setOption "gi" 1; GPURender.setOption "giPaths" 4
        local f = GR_TESTS + @"output\bh\hf_" + q[1] + ".png", t0 = timeStamp()
        if doesFileExist f do deleteFile f
        close (render camera:cam outputSize:[480, 360] vfb:false quiet:true outputfile:f)
        format "> % % s\n" q[1] ((timeStamp() - t0) / 1000.0) to:o; flush o
    ) catch (format "> % %\n" q[1] (getCurrentException()) to:o)
    resetMaxFile #noPrompt
    format "done\n" to:o; close o
    format "hair_shade: done\n"
)
