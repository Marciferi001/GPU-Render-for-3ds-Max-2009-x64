if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- Smoke baked by Blender (Testing_RTX5080\blender\blender_smoke.bat) through
-- GPURender_Blender_Smoke.py: frames 10, 25 and 40 next to a 2 m tall box, size in
-- metres. global V3Grv = the file pattern (####). output\v3_blender_*.png, v3_blender.txt.
(
    global V3Grv
    if V3Grv == undefined do V3Grv = GR_TESTS + @"..\..\Testing_RTX5080\blender\out\Smoke_Domain_####.grv"
    resetMaxFile #noPrompt
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1; GPURender.setOption "giBounces" 3; GPURender.setOption "giPaths" 8; GPURender.setOption "antialiasing" 4
    backgroundColor = color 60 80 110
    local m1 = units.decodeValue "1m"
    local out = createFile (GR_TESTS + @"output\v3_blender.txt")
    try
    (
        local fl = plane length:(60 * m1) width:(60 * m1)
        fl.material = GPUPBRMaterial roughness:0.8 baseColor:(color 170 165 160)
        box length:(0.3 * m1) width:(0.3 * m1) height:(2 * m1) pos:[1.8 * m1, 0, 0] material:(GPUPBRMaterial roughness:0.6 baseColor:(color 170 60 40))
        TargetDirectionallight pos:[-15 * m1, -12 * m1, 20 * m1] target:(targetObject pos:[0, 0, 0]) castShadows:true \
            hotspot:3000 falloff:3100 overShoot:true multiplier:1.2
        local v = box name:"Blender smoke" length:(2.4 * m1) width:(2.4 * m1) height:(4 * m1)
        v.renderable = false; v.boxMode = true
        setUserProp v "gr_volume" ("\"" + V3Grv + "\"")
        local cam = targetCamera pos:[0, -9 * m1, 2.2 * m1] fov:45 target:(targetObject pos:[0, 0, 1.8 * m1])
        for fr in #(10, 25, 40) do
        (
            sliderTime = fr as time
            local f = GR_TESTS + @"output\v3_blender_" + fr as string + ".png"
            if doesFileExist f do deleteFile f
            local t0 = timeStamp()
            close (render camera:cam outputSize:[640, 480] vfb:false quiet:true outputfile:f)
            format "frame % %s\n" fr ((timeStamp() - t0) / 1000.0) to:out
            local l = openFile (sysInfo.tempdir + "gpurender_log.txt")
            while not eof l do ( local t = readLine l; if matchPattern t pattern:"*Volume*" do format "  %\n" t to:out )
            close l
        )
    )
    catch (format "ERROR %\n" (getCurrentException()) to:out)
    format "done\n" to:out
    close out
)
