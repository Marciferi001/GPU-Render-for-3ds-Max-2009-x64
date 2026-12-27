-- Volume Fog: how dense Scanline is at full density, by gizmo height, step and density,
-- and the noise with uniformity (output\vfog_full.txt; pictures bh\vh_*)
(
    local lg = createFile (GR_TESTS + @"output\vfog_full.txt")
    -- type uniformity height step density size
    for q in #(#(0, 1.0, 6.0, 1.0, 60.0, 25.0), #(2, 1.0, 6.0, 1.0, 60.0, 25.0), #(0, 1.0, 20.0, 1.0, 20.0, 25.0), #(0, 1.0, 20.0, 4.0, 20.0, 25.0), #(0, 1.0, 6.0, 4.0, 60.0, 25.0),
               #(0, 0.3, 6.0, 1.0, 60.0, 25.0), #(1, 0.3, 6.0, 1.0, 60.0, 25.0), #(2, 0.3, 6.0, 1.0, 60.0, 25.0), #(2, -0.3, 6.0, 1.0, 60.0, 25.0), #(0, -0.2, 6.0, 1.0, 60.0, 25.0),
               #(0, 0.0, 6.0, 1.0, 60.0, 10.0), #(1, 0.0, 6.0, 1.0, 60.0, 10.0), #(2, 0.0, 6.0, 1.0, 60.0, 10.0), #(1, 0.0, 60.0, 2.0, 15.0, 20.0)) do for r in #("scan", "gpu") do try
    (
        resetMaxFile #noPrompt; backgroundColor = black
        plane length:400 width:400 pos:[0, 0, -20] material:(StandardMaterial diffuse:black specularLevel:0)
        local g = BoxGizmo length:200 width:200 height:q[3] pos:[0, 0, 0], v = Volume_Fog()
        addAtmospheric v; appendGizmo v g
        v.Density = q[5]; v.Step_Size = q[4]; v.Max_Steps = 100; v.Noise_Type = q[1]; v.levels = 3.0; v.size = q[6]; v.Uniformity = q[2]; v.fog_color = white
        v.Exponential = 0; v.Fog_Background = 1
        local c = targetCamera pos:[0, 0, 200] fov:45 target:(targetObject pos:[0, 0, 0])
        renderers.current = if r == "scan" then Default_Scanline_Renderer() else GPU_Render()
        if r == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0; GPURender.setOption "antialiasing" 3 )
        local nm = "vh_" + (q[1] as integer) as string + "_u" + (q[2] as string) + "_h" + ((q[3] as integer) as string) + "_s" + ((q[4] as integer) as string) + "_z" + ((q[6] as integer) as string) + "_" + r
        local p = GR_TESTS + @"output\bh\" + nm + ".png"; if doesFileExist p do deleteFile p
        local b = render camera:c outputSize:[256, 256] vfb:false quiet:true outputfile:p
        format "% expo %\n" nm v.Exponential to:lg
        close b
    ) catch (format "% %: %\n" q r (getCurrentException()) to:lg)
    format "done\n" to:lg; close lg; resetMaxFile #noPrompt
    format "vfog_full: done\n"
)
