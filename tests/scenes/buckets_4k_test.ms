if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render phase 5: a 3840 x 2160 render (run with "Always render in buckets" on).
(
    local outDir = (GR_TESTS + @"output\")
    local cam = getNodeByName "VRTestCam"
    local img = outDir + "p5_big.png"
    if doesFileExist img do deleteFile img
    render camera:cam outputSize:[3840, 2160] vfb:true outputfile:img
    local dst = outDir + "p5_big_log.txt"
    if doesFileExist dst do deleteFile dst
    copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
)
