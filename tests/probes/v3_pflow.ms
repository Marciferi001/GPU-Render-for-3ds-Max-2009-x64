if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- Particle Flow as smoke (scripts\GPURender_Smoke.ms sets the same properties on the
-- PF Source): output\v3_pflow.png and the log's Smoke line in output\v3_pflow.txt.
(
    resetMaxFile #noPrompt
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1; GPURender.setOption "antialiasing" 4
    backgroundColor = color 60 80 110
    local out = createFile (GR_TESTS + @"output\v3_pflow.txt")
    try
    (
        local pf = PF_Source name:"V3 PF" Logo_Size:40 Emitter_Length:40 Emitter_Width:40 Emitter_Height:1 pos:[0, 0, 5] Quantity_Viewport:100
        particleFlow.beginEdit()
        local b = Birth(); b.Emit_Start = 0; b.Emit_Stop = 100 * 160; b.Amount = 600
        local p = Position_Icon(), s = Speed(), r = RenderParticles(), sh = ShapeStandard()
        s.Speed = 200; s.Divergence = 15; s.Direction = 0; s.Reverse = true
        particleFlow.endEdit()
        local ev = Event()
        for a in #(b, p, s, sh, r) do ev.appendAction a
        pf.appendInitialActionList ev
        setUserProp pf "gr_smoke" 1; setUserProp pf "gr_radius" 14; setUserProp pf "gr_grow" 2; setUserProp pf "gr_fire_time" 12
        local fl = plane length:4000 width:4000
        fl.material = GPUPBRMaterial roughness:0.8 baseColor:(color 170 165 160)
        TargetDirectionallight pos:[-600, -500, 800] target:(targetObject pos:[0, 0, 0]) castShadows:true hotspot:3000 falloff:3100 overShoot:true multiplier:1.2
        local cam = targetCamera pos:[0, -900, 300] fov:45 target:(targetObject pos:[0, 0, 200])
        sliderTime = 50f
        local f = GR_TESTS + @"output\v3_pflow.png"
        if doesFileExist f do deleteFile f
        close (render camera:cam outputSize:[640, 360] vfb:false quiet:true outputfile:f)
        local l = openFile (sysInfo.tempdir + "gpurender_log.txt")
        while not eof l do ( local t = readLine l; if matchPattern t pattern:"*Smoke*" or matchPattern t pattern:"*Totals*" or matchPattern t pattern:"*particle*" do format "%\n" t to:out )
        close l
    )
    catch (format "ERROR %\n" (getCurrentException()) to:out)
    format "done\n" to:out
    close out
)
