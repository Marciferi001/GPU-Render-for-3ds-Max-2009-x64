-- Command-line / network rendering check. Builds a small animated scene
-- (camera move over frames 0-2) with non-default GPU Render settings, saves
-- it to C:\Temp\gr_net\net_test.max (local disk, as a render node would
-- have it), renders frames 0-2 in this Max session (ui_####.tga), then the
-- same file with 3dsmaxcmd.exe - Max without its user interface, loading
-- the scene and the renderer settings from the file as a Backburner render
-- node does (cmd_####.tga). Copies the images, 3dsmaxcmd's output and the
-- GPU Render log of the command-line render to output\net\.
(
    local work = @"C:\Temp\gr_net\"
    local outDir = GR_TESTS + @"output\net\"
    makeDir work all:true
    makeDir outDir all:true
    for i = 0 to 2 do deleteFile (work + "cmd_000" + i as string + ".tga")
    resetMaxFile #noPrompt
    renderers.current = GPU_Render()
    local fl = plane length:600 width:600 pos:[0, 0, 0]
    fl.material = StandardMaterial name:"Net Floor" diffuseMap:(Checker U_Tiling:4 V_Tiling:4) specularLevel:0
    local cols = #((color 200 60 40), (color 60 160 60), (color 50 80 200))
    for k = 1 to 3 do
    (
        local s = sphere radius:40 pos:[(k - 2) * 120, 0, 40] segs:32
        s.material = StandardMaterial name:("Net Ball " + k as string) diffuse:cols[k] specularLevel:60 glossiness:40
    )
    local sp = targetSpot pos:[150, -200, 350] target:(targetObject pos:[0, 0, 0]) castShadows:true multiplier:1.2 hotspot:50 falloff:70
    local cam = Targetcamera name:"NetCam" fov:50 pos:[0, -450, 200] target:(targetObject pos:[0, 0, 30])
    with animate on ( at time 2 cam.pos = [80, -440, 210] )
    -- non-default settings that must come back from the file
    GPURender.setOption "antialiasing" 3
    GPURender.setOption "gi" 1
    GPURender.setOption "giPaths" 3
    GPURender.setOption "exposure" 0.5
    GPURender.setOption "denoiseStrength" 0.6
    rendTimeType = 3; rendStart = 0; rendEnd = 2
    renderWidth = 320; renderHeight = 240
    viewport.setCamera cam
    saveMaxFile (work + "net_test.max") quiet:true
    -- this session
    for i = 0 to 2 do
    (
        local bm = render camera:cam frame:i outputSize:[320, 240] vfb:false quiet:true
        bm.filename = outDir + "ui_000" + i as string + ".tga"; save bm; close bm
    )
    -- Max without its user interface
    local exe = getDir #maxroot + "3dsmaxcmd.exe"
    local cmd = "\"" + exe + "\" \"" + work + "net_test.max\" -camera:NetCam -start:0 -end:2 -width:320 -height:240 -outputName:\"" + work + "cmd_.tga\" > \"" + work + "cmd_out.txt\" 2>&1"
    local bat = createFile (work + "run_cmd.bat")
    format "@echo off\r\n%\r\n" cmd to:bat
    close bat
    local t0 = timeStamp()
    DOSCommand ("\"" + work + "run_cmd.bat\"")
    local secs = (timeStamp() - t0) / 1000.0
    for i = 0 to 2 do ( deleteFile (outDir + "cmd_000" + i as string + ".tga"); copyFile (work + "cmd_000" + i as string + ".tga") (outDir + "cmd_000" + i as string + ".tga") )
    deleteFile (outDir + "cmd_out.txt"); copyFile (work + "cmd_out.txt") (outDir + "cmd_out.txt")
    deleteFile (outDir + "gpurender_log_cmd.txt"); copyFile (sysInfo.tempdir + "gpurender_log.txt") (outDir + "gpurender_log_cmd.txt")
    local f = createFile (outDir + "net_result.txt")
    format "3dsmaxcmd took % s\ncommand: %\n" secs cmd to:f
    for i = 0 to 2 do format "cmd_000%.tga exists: %\n" i (doesFileExist (work + "cmd_000" + i as string + ".tga")) to:f
    close f
)
