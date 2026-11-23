if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render phase 5: region, crop and blowup renders of the VRTest scene.
(
    local outDir = (GR_TESTS + @"output\")
    local log = createFile (outDir + "phase5_out.txt")
    local cam = getNodeByName "VRTestCam"
    local lt = getNodeByName "VRTestLight"
    if lt != undefined do lt.on = true

    fn grab rtype reg img logName cam log =
    (
        local path = (GR_TESTS + @"output\") + img
        if doesFileExist path do deleteFile path
        local bm = undefined
        try
        (
            if rtype == #normal then
                bm = render outputSize:[1280, 720] vfb:true outputfile:path
            else
                bm = render outputSize:[1280, 720] vfb:true renderType:rtype region:reg outputfile:path
            format "%: bitmap % x %\n" rtype bm.width bm.height to:log
        )
        catch ( format "%: ERROR %\n" rtype (getCurrentException()) to:log )
        local dst = (GR_TESTS + @"output\") + logName
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )

    -- Region rendering works on the active viewport: look through the camera there.
    viewport.activeViewport = 4
    viewport.setCamera cam
    -- Region around the glass and frosted spheres.
    local reg = box2 420 250 440 220
    grab #normal undefined "p5_full.png" "p5_full_log.txt" cam log
    grab #region reg "p5_region.png" "p5_region_log.txt" cam log
    grab #crop reg "p5_crop.png" "p5_crop_log.txt" cam log
    grab #blowup reg "p5_blowup.png" "p5_blowup_log.txt" cam log
    close log
)
