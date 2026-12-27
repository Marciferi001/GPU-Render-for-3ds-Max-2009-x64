-- Fourth part of retest_300.ms: the light mixer against a real render, one-GPU speed, undo.
global bhScene, bhSet, bhRender, bhPbr, c_mix, BHCam, BHOut
(
    local out = createFile (GR_TESTS + @"output\retest_d.txt")
    global BHOnly = #("(none)"); fileIn (GR_TESTS + "probes\\bug_hunt.ms")
    try
    (
        c_mix(); bhRender "mix_a" [320, 240] BHCam
        GPURender.setLightMix 1 0.25; GPURender.setLightMix 2 2.0
        bhRender "mix_b" [320, 240] BHCam            -- traced again, shown with the mixer's brightnesses (the same sum as Mix again)
        format "names %\n" (GPURender.lightMixNames()) to:out
    ) catch (format "mix: %\n" (getCurrentException()) to:out)
    -- Undo of a move, a material and a deletion, by one named step each.
    try
    (
        bhScene(); clearUndoBuffer()
        bhRender "undo_a" [320, 240] BHCam
        undo "move" on $BHBall.pos.x += 30
        undo "mtl" on $BHBox.material = bhPbr green
        undo "del" on delete $BHFloor
        bhRender "undo_b" [320, 240] BHCam
        max undo; max undo; max undo
        format "after undo: floor %, ball x %, box %\n" (isValidNode $BHFloor) $BHBall.pos.x (classOf $BHBox.material) to:out
        bhRender "undo_c" [320, 240] BHCam
    ) catch (format "undo: %\n" (getCurrentException()) to:out)
    local dir = GR_TESTS + @"..\build", bat = sysInfo.tempdir + "v3_one.bat", f = createFile bat
    format "@echo off\npushd \"%\"\n(\n" dir to:f
    for k = 1 to 3 do for g = 0 to 1 do format "echo gpu %\ngrtest \"%\" --dll gpurender_cuda8.dll --megakernel --aa 2 --gpu %\n" g (sysInfo.tempdir + "bench300.grs") g to:f
    format "echo done\n) > \"%\" 2>&1\npopd\n" (GR_TESTS + @"output\v3_one.txt") to:f
    close f
    DOSCommand ("\"\"" + bat + "\"\"")
    close out
    format "retest_d: done\n"
)
