-- Second part of retest_300.ms: UV noise bump strength, the remixed picture, Blur by ID, program sizes.
global bhScene, bhSet, bhRender, bhPbr, c_mix, BHCam, BHOut
(
    local out = createFile (GR_TESTS + @"output\retest_b.txt")
    global BHOnly = #("(none)"); fileIn (GR_TESTS + "probes\\bug_hunt.ms")
    -- Noise with UV coordinates: Scanline at 60 against GPU Render at smaller amounts.
    for c in #(#("scan", 60, 2), #("scan", 20, 2), #("gpu", 5, 2), #("gpu", 10, 2), #("gpu", 20, 2), #("scan", 60, 3), #("gpu", 5, 3), #("gpu", 10, 3), #("gpu", 20, 3)) do try
    (
        resetMaxFile #noPrompt; backgroundColor = black
        local t = noise(); t.coords.coordType = 2; t.size = (if c[3] == 2 then 0.2 else 0.5)
        plane length:100 width:100 lengthsegs:1 widthsegs:1 mapcoords:true material:(StandardMaterial diffuse:(color 160 160 160) specularLevel:0 bumpMap:t bumpMapAmount:c[2])
        targetDirectionalLight pos:[-100, -60, 120] target:(targetObject pos:[0, 0, 0]) castShadows:false hotspot:1000 falloff:1100
        local cam = targetCamera pos:[0, 0, 100] fov:(2 * atan 0.5) target:(targetObject pos:[0, 0, 0])
        renderers.current = if c[1] == "scan" then Default_Scanline_Renderer() else GPU_Render()
        if c[1] == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0 )
        local b = render camera:cam outputSize:[200, 200] vfb:false quiet:true
        b.filename = GR_TESTS + @"output\bh\n2_" + c[1] + "_" + c[2] as string + "_" + c[3] as string + ".png"; save b; close b
    ) catch (format "%: %\n" (c as string) (getCurrentException()) to:out)
    -- The remix, with the frame window open as a user has it.
    for v in #(false, true) do try
    (
        c_mix(); render camera:BHCam outputSize:[320, 240] vfb:v quiet:true
        GPURender.setLightMix 1 0.25; GPURender.setLightMix 2 2.0
        local r = GPURender.remix(), b = getLastRenderedImage()
        format "remix vfb %: %, image %\n" v r b to:out
        if b != undefined do ( local d = bitmap b.width b.height; for y = 0 to b.height - 1 do setPixels d [0, y] (getPixels b [0, y] b.width); d.filename = BHOut + "new_mix_again.png"; save d; close d )
    ) catch (format "remix: %\n" (getCurrentException()) to:out)
    -- Blur on an Object ID / Material ID.
    addEffect (Blur()); local e = getEffect 1
    for p in getPropNames e do format "% = %\n" p (try (getProperty e p) catch ("?")) to:out
    deleteEffect 1
    -- Program sizes, from the bench file in tests\data.
    local plug = (getDir #maxroot) + @"\plugins\", bat = sysInfo.tempdir + "v3_speed.bat", f = createFile bat
    format "@echo off\ncd /d \"%\"\ncopy /y \"%\" \"%\"\n(\n" plug (GR_TESTS + @"data\gpurender_bench.grs") (sysInfo.tempdir + "bench300.grs") to:f
    for k = 1 to 3 do for l in #(2, 1, 0) do format "echo level %\ngrtest \"%\" --dll gpurender_cuda8.dll --megakernel --aa 6 --level %\n" l (sysInfo.tempdir + "bench300.grs") l to:f
    format "echo done\n) > \"%\" 2>&1\n" (GR_TESTS + @"output\v3_speed.txt") to:f
    close f
    DOSCommand ("\"\"" + bat + "\"\"")
    close out
    format "retest_b: done\n"
)
