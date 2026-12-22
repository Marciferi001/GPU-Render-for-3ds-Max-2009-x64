-- Scene files and device report (phase 3 of multiple CUDA support).
-- Builds the fixed benchmark scene (the queue_check teapots, GI on, 960 x 540),
-- renders it once with GPURender.saveScene so the exported scene is written
-- to data\gpurender_bench.grs, then:
--   GPURender.deviceReport()  -> output\device_report.txt (renders the bench
--                                file next to the plugin on each GPU)
--   grtest.exe --report       -> output\grtest_report.txt
--   grtest.exe <bench> --out  -> output\bench_grtest.ppm
-- The bench file is copied into Max's plugins folder (needs Max run as
-- administrator); grtest.exe must be there too. The checksums of the two
-- reports must match for the same GPU and back end.
(
    local out = GR_TESTS + @"output\"
    local bench = GR_TESTS + @"data\gpurender_bench.grs"
    local plug = (getDir #maxroot) + @"\plugins\"
    resetMaxFile #noPrompt
    seed 5
    plane length:800 width:800 wirecolor:(color 86 86 86)     -- fixed: Max gives new objects a random colour
    for i = 0 to 24 do
    (
        local t = teapot radius:14 segments:8 pos:[-160 + (mod i 5) * 80, -160 + (i / 5) * 80, 0]
        t.material = StandardMaterial diffuse:(color (random 60 230) (random 60 230) (random 60 230))
    )
    omniLight pos:[-200, -250, 350] castShadows:true
    local cam = Targetcamera fov:50 pos:[0, -480, 300] target:(targetObject pos:[0, 0, 0])
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1
    GPURender.setOption "noiseThreshold" 0
    GPURender.setOption "denoise" 0
    GPURender.setOption "workQueue" 0
    GPURender.saveScene bench
    local bm = render camera:cam outputSize:[960, 540] vfb:false quiet:true
    close bm
    format "bench file: % bytes\n" (getFileSize bench)
    -- The device report reads the copy next to the plugin (Max run as administrator).
    deleteFile (plug + "gpurender_bench.grs")
    if not (copyFile bench (plug + "gpurender_bench.grs")) do format "could not copy the bench file to %\n" plug

    local r = GPURender.deviceReport()
    local f = createFile (out + "device_report.txt")
    format "%" r to:f
    close f

    local exe = plug + "grtest.exe"
    if doesFileExist exe then
    (
        DOSCommand ("\"\"" + exe + "\" --report > \"" + out + "grtest_report.txt\" 2>&1\"")
        DOSCommand ("\"\"" + exe + "\" \"" + bench + "\" --out \"" + out + "bench_grtest.ppm\" > \"" + out + "grtest_render.txt\" 2>&1\"")
    )
    else format "no grtest.exe in %\n" plug
    format "make_bench: done\n"
)
