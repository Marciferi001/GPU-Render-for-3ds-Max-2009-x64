-- Blur on an Object ID: what the log says.
(
    global bhScene, bhSet, bhRender, BHCam, BHOut
    bhScene(); $BHBall.gbufferChannel = 3; $BHBox.material.effectsChannel = 2
    local e = Blur(); addEffect e; e = getEffect 1
    e.selImageActive = false; e.selObjIdsActive = true; e.selObjIdsIds = #(3)
    bhRender "fx_obj2" [320, 240] BHCam
    deleteFile (GR_TESTS + @"output\fxlog.txt"); copyFile (sysInfo.tempdir + "gpurender_log.txt") (GR_TESTS + @"output\fxlog.txt")
    local b = render camera:BHCam outputSize:[320, 240] vfb:false quiet:true channels:#(#objectID, #matID, #zDepth, #coverage, #nodeRenderID)
    local f = createFile (GR_TESTS + @"output\fxids.txt")
    for p in #([110, 130], [220, 130], [20, 200]) do format "% obj % mtl % z %\n" p (getChannelAsMask b #objectID) (getPixels b p 1) (getChannel b p #objectID) to:f
    close f; close b
    deleteEffect 1
    format "retest_g: done\n"
)
