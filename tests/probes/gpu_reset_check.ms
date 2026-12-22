-- Recovery after a GPU failure: (1) a normal render, (2) a render after
-- which the CUDA DLL breaks the GPUs as a driver time-out does
-- (GR_TEST_GPU_FAULT=1), (3) a normal render, which must reset the GPUs
-- and render on them (log: "reset before this one"), not fall back to the
-- CPU. On 2 x Quadro 6000 (R390) it cannot: the log must then say "restart Max".
-- Writes output\gpu_reset_check.txt and output\reset_<n>.png.
(
    local out = GR_TESTS + @"output\"
    local f = createFile (out + "gpu_reset_check.txt")
    fn logLines f =
    (
        local lg = openFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt")
        while not eof lg do
        (
            local l = readLine lg
            if matchPattern l pattern:"Trace:*" or matchPattern l pattern:"GPU:*" or matchPattern l pattern:"*reset*" or matchPattern l pattern:"*fail*" \
               or matchPattern l pattern:"*CPU*" or matchPattern l pattern:"*MB free*" do format "  %\n" l to:f
        )
        close lg
    )
    resetMaxFile #noPrompt
    plane length:600 width:600
    teapot radius:60
    omniLight pos:[200, -200, 300]
    local cam = Targetcamera fov:45 pos:[0, -400, 250] target:(targetObject pos:[0, 0, 30])
    renderers.current = GPU_Render()
    GPURender.setOption "denoise" 0
    for i = 1 to 3 do
    (
        systemTools.setEnvVariable "GR_TEST_GPU_FAULT" (if i == 2 then "1" else "0")
        local bm = render camera:cam outputSize:[480, 270] vfb:false quiet:true
        local img = out + "reset_" + (i as string) + ".png"
        deleteFile img; bm.filename = img; save bm; close bm
        format "render %%:\n" i (if i == 2 then " (GPUs broken after it)" else "") to:f
        logLines f
    )
    systemTools.setEnvVariable "GR_TEST_GPU_FAULT" "0"
    close f
    format "gpu_reset_check: done\n"
)
