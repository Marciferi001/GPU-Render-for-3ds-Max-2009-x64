if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render 3.0, second round. Set V3Stage first:
--   1  a sky saved by an earlier Max session is read from disk; a render is stopped by
--      the time limit (then close Max)
--   2  after starting Max again: the stopped render goes on; whole render to compare
--   3  the same scenes on the other PC (internal: tests need V3Remote = the shared folder
--      and "grtest --serve" running there), then the setting is removed again
-- output\v3_more_<stage>.txt, v3_more_*.png.
filein (GR_TESTS + "gr_options.ms")
(
    global V3Stage, V3Remote, GR_TT_DIR
    if GR_TT_DIR == undefined do GR_TT_DIR = @"C:\Users\marciferi\Documents\Total Textures\"
    local out = createFile (GR_TESTS + @"output\v3_more_" + V3Stage as string + ".txt")
    fn pots =
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render()
        GPURender.setOption "gi" 1; GPURender.setOption "giBounces" 3; GPURender.setOption "giPaths" 8
        GPURender.setOption "antialiasing" 6; GPURender.setOption "noiseThreshold" 0; GPURender.setOption "denoise" 0
        backgroundColor = color 60 80 110
        local fl = plane length:4000 width:4000
        fl.material = GPUPBRMaterial name:"V3 floor" roughness:0.8 baseColor:(color 170 165 160)
        for i = 0 to 24 do teapot radius:35 segs:8 pos:[-240 + (mod i 5) * 120, -240 + (i / 5) * 120, 0] \
            material:(GPUPBRMaterial name:("p" + i as string) baseColor:(color (60 + i * 7) 120 (220 - i * 7)) metallic:(mod i 2) roughness:0.2)
        TargetDirectionallight pos:[-600, -500, 800] target:(targetObject pos:[0, 0, 0]) multiplier:1.2 castShadows:true hotspot:3000 falloff:3100 overShoot:true
        targetCamera name:"V3Cam" pos:[0, -700, 420] fov:50 target:(targetObject pos:[0, 0, 0])
    )
    fn shot nm cam out =
    (
        local path = (GR_TESTS + @"output\v3_more_") + nm + ".png"
        if doesFileExist path do deleteFile path
        local t0 = timeStamp()
        close (render camera:cam outputSize:[640, 360] vfb:false quiet:true outputfile:path)
        format "% %s\n" nm ((timeStamp() - t0) / 1000.0) to:out
        local f = openFile (sysInfo.tempdir + "gpurender_log.txt")
        while not eof f do
        (
            local l = readLine f
            for p in #("environment", "Continuing", "Time limit at", "emote", "Trace:", "GPU program", "ERROR", "failed (") \
                where matchPattern l pattern:("*" + p + "*") do ( format "    %\n" l to:out; exit )
        )
        close f
    )
    try
    (
        if V3Stage == 1 or V3Stage == 2 do
        (
            resetMaxFile #noPrompt
            renderers.current = GPU_Render()
            -- the realism test's interior sky (Total Textures)
            local sky = undefined
            for v in getDirectories (GR_TT_DIR + "*") where matchPattern v pattern:"*ttex_v18*" do
                for w in getDirectories (v + "*") where doesFileExist (w + @"maps\cumulus_03.jpg") do sky = w + @"maps\cumulus_03.jpg"
            local b = Bitmaptexture filename:sky
            environmentMap = b; useEnvironmentMap = true
            b.coords.mappingType = 1; b.coords.mapping = 1
            teapot radius:40 segs:8
            shot ("sky" + V3Stage as string) (targetCamera pos:[0, -300, 120] fov:50 target:(targetObject pos:[0, 0, 30])) out
        )
        if V3Stage == 1 do
        (
            local c = pots()
            GPURender.setOption "continueRender" 1; GPURender.setOption "timeLimit" 3
            shot "cont_first" c out
        )
        if V3Stage == 2 do
        (
            local c = pots()
            GPURender.setOption "continueRender" 1; GPURender.setOption "timeLimit" 0
            shot "cont_second" c out
            GPURender.setOption "continueRender" 0
            shot "whole" c out
        )
        if V3Stage == 3 do
        (
            local ini = (getDir #plugcfg) + @"\gpurender.ini"
            local c = pots()
            setINISetting ini "Remote" "folder" V3Remote
            shot "remote1" c out
            shot "remote2" c out
            GPURender.setOption "denoise" 1
            shot "remote_denoised" c out
            setINISetting ini "Remote" "folder" ""
            shot "local_denoised" c out
        )
    )
    catch (format "ERROR %\n" (getCurrentException()) to:out)
    if V3Remote != undefined do setINISetting ((getDir #plugcfg) + @"\gpurender.ini") "Remote" "folder" ""
    format "done\n" to:out
    close out
)
