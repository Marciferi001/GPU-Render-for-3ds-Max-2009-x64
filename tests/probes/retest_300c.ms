-- Third part of retest_300.ms: Noise by UV coordinates in the diffuse and bump slots, Blur by ID,
-- program sizes with grtest.exe from the build folder.
global bhScene, bhSet, bhRender, bhPbr, c_mix, BHCam, BHOut
(
    local out = createFile (GR_TESTS + @"output\retest_c.txt")
    global BHOnly = #("(none)"); fileIn (GR_TESTS + "probes\\bug_hunt.ms")
    for slot in #("diff", "bump") do for s in #(0.2, 0.5) do for r in #("scan", "gpu") do try
    (
        resetMaxFile #noPrompt; backgroundColor = black
        local t = noise(); t.coords.coordType = 2; t.size = s
        local m = StandardMaterial diffuse:(color 160 160 160) specularLevel:0
        if slot == "diff" then ( m.diffuseMap = t; m.useSelfIllumColor = false; m.selfIllumAmount = 100 ) else ( m.bumpMap = t; m.bumpMapAmount = 10 )
        plane length:100 width:100 lengthsegs:1 widthsegs:1 mapcoords:true material:m
        targetDirectionalLight pos:[-100, -60, 120] target:(targetObject pos:[0, 0, 0]) castShadows:false hotspot:1000 falloff:1100
        local cam = targetCamera pos:[0, 0, 100] fov:(2 * atan 0.5) target:(targetObject pos:[0, 0, 0])
        renderers.current = if r == "scan" then Default_Scanline_Renderer() else GPU_Render()
        if r == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0 )
        local b = render camera:cam outputSize:[200, 200] vfb:false quiet:true
        b.filename = GR_TESTS + @"output\bh\n3_" + slot + "_" + (if s < 0.3 then "2" else "5") + "_" + r + ".png"; save b; close b
    ) catch (format "% %: %\n" slot r (getCurrentException()) to:out)
    for k in #("obj", "mtl", "all") do for r in #("gpu", "scan", "region") do try
    (
        bhScene(); $BHBall.gbufferChannel = 3; $BHBox.material.effectsChannel = 2
        while numEffects > 0 do deleteEffect 1
        local e = Blur(); addEffect e; e = getEffect 1
        if k != "all" do e.selImageActive = false
        if k == "obj" do ( e.selObjIdsActive = true; e.selObjIdsIds = #(3) )
        if k == "mtl" do ( e.selMatIdsActive = true; e.selMatIdsIds = #(2) )
        if r == "scan" do renderers.current = Default_Scanline_Renderer()
        if r == "region" do bhSet "bucketsAlways" 1
        bhRender ("fx_" + k + (if r == "gpu" then "" else "_" + r)) [320, 240] BHCam
    ) catch (format "% %: %\n" k r (getCurrentException()) to:out)
    while numEffects > 0 do deleteEffect 1
    local dir = GR_TESTS + @"..\build", bat = sysInfo.tempdir + "v3_speed.bat", f = createFile bat
    format "@echo off\npushd \"%\"\n(\n" dir to:f
    for k = 1 to 3 do for l in #(2, 1, 0) do format "echo level %\ngrtest \"%\" --dll gpurender_cuda8.dll --megakernel --aa 6 --level %\n" l (sysInfo.tempdir + "bench300.grs") l to:f
    format "echo done\n) > \"%\" 2>&1\npopd\n" (GR_TESTS + @"output\v3_speed.txt") to:f
    close f
    DOSCommand ("\"\"" + bat + "\"\"")
    close out
    format "retest_c: done\n"
)
