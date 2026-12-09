-- GPU Render: Particle Flow particles as instances. A flow of 200
-- particles, each a copy of a small teapot (Shape Instance), spread through
-- the emitter volume with random rotation, rendered at frame 10 with GPU
-- Render and Scanline: pf_gpu.png / pf_scan.png, pf_gpu_log.txt.
(
    local outDir = GR_TESTS + @"output\"
    local existing = objects as array
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local gpu = GPU_Render()
    try
    (
        local shp = Teapot name:"PFTestShape" radius:6 segs:4 pos:[0, 0, -500]
        shp.material = StandardMaterial name:"PF Teapot" diffuse:(color 200 120 40)
        local src = PF_Source name:"PFTestSource" Quantity_Viewport:100 Logo_Size:100 Emitter_Length:200 Emitter_Width:200 Emitter_Height:100
        src.pos = [0, 0, 50]
        particleFlow.beginEdit()
        local ev = Event name:"PFTestEvent"
        ev.AppendAction (Birth Emit_Start:0 Emit_Stop:0 Amount:200)
        ev.AppendAction (Position_Icon Location:4)          -- volume
        ev.AppendAction (Rotation())                         -- random 3D
        ev.AppendAction (Shape_Instance Shape_Object:shp)
        ev.AppendAction (DisplayParticles Type:6)            -- geometry
        src.AppendAction (RenderParticles())
        particleFlow.endEdit()
        src.AppendInitialActionList ev
        hide shp
        local fl = plane name:"PFTestFloor" length:600 width:600 pos:[0, 0, -10] wirecolor:(color 140 140 140)   -- fixed: a random colour fails the image check
        local lt = Omnilight name:"PFTestLight" pos:[-200, -300, 400]
        local cam = Targetcamera name:"PFTestCam" fov:45 pos:[0, -450, 200] target:(targetObject name:"PFTestCam.Target" pos:[0, 0, 40])
        sliderTime = 10
        for r in #(#(gpu, "gpu"), #(Default_Scanline_Renderer(), "scan")) do
        (
            renderers.current = r[1]
            local img = outDir + "pf_" + r[2] + ".png"
            if doesFileExist img do deleteFile img
            render camera:cam frame:10 outputSize:[640, 360] vfb:false outputfile:img
            if r[2] == "gpu" do
            (
                local dst = outDir + "pf_gpu_log.txt"
                if doesFileExist dst do deleteFile dst
                copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
            )
        )
        renderers.current = gpu
    )
    catch ( format "particles_test: %\n" (getCurrentException()) )
    sliderTime = 0
    -- everything the test made, Particle Flow's helpers included
    delete (for o in objects where findItem existing o == 0 collect o)
    unhide hideList
)
