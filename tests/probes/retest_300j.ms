-- Part 9 of retest_300.ms: the same scenes with the released 2.1 files (output\cv21_*.grs, made
-- from this build's rs_*_real.grs by probes\grs_to_21\conv.py) and with this build, by grtest.exe.
(
    local g = GR_TESTS + @"..\", bat = sysInfo.tempdir + "gr_cmp.bat", f = createFile bat
    format "@echo off\n(\n" to:f
    for s in #("wax", "interior", "clouds", "drink") do
    (
        format "echo ## 2.1 %\npushd \"%Release\\GPURender-2.1\\plugins\"\ngrtest \"%tests\\output\\cv21_%.grs\" --dll gpurender_cuda8.dll --megakernel\npopd\n" s g g s to:f
        format "echo ## 3.0 %\npushd \"%build\"\ngrtest \"%tests\\output\\rs_%_real.grs\" --dll gpurender_cuda8.dll --megakernel\npopd\n" s g g s to:f
    )
    format "echo ## 2.1 bench\npushd \"%Release\\GPURender-2.1\\plugins\"\ngrtest \"%tests\\output\\cv21_bench.grs\" --dll gpurender_cuda8.dll --megakernel --aa 6\npopd\n" g g to:f
    format "echo ## 3.0 bench\npushd \"%build\"\ngrtest \"%tests\\data\\gpurender_bench.grs\" --dll gpurender_cuda8.dll --megakernel --aa 6\npopd\n" g g to:f
    format "echo ## 3.0 wax wavefront\npushd \"%build\"\ngrtest \"%tests\\output\\rs_wax_real.grs\" --dll gpurender_cuda8.dll --wavefront\npopd\n" g g to:f
    format "echo done\n) > \"%\" 2>&1\n" (GR_TESTS + @"output\cmp_21_30.txt") to:f
    close f
    DOSCommand ("\"\"" + bat + "\"\"")
    format "retest_j: done\n"
)
