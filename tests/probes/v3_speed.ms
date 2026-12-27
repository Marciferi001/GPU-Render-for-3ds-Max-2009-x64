if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- Program sizes: the benchmark at AA 6 with each GPU program forced (--level 2 = simple,
-- 1 = medium, 0 = full), three times each, with grtest.exe and the DLL from the build folder.
-- Writes output\v3_speed.txt. Needs data\gpurender_bench.grs of this build (make_bench.ms).
(
    local grs = sysInfo.tempdir + "gr_bench.grs", bat = sysInfo.tempdir + "v3_speed.bat"
    deleteFile grs; copyFile (GR_TESTS + @"data\gpurender_bench.grs") grs
    local f = createFile bat
    format "@echo off\npushd \"%\"\n(\n" (GR_TESTS + @"..\build") to:f
    for k = 1 to 3 do for l in #(2, 1, 0) do
        format "echo level %\ngrtest \"%\" --dll gpurender_cuda8.dll --megakernel --aa 6 --level %\n" l grs l to:f
    format "echo done\n) > \"%\" 2>&1\npopd\n" (GR_TESTS + @"output\v3_speed.txt") to:f
    close f
    DOSCommand ("\"\"" + bat + "\"\"")
)
