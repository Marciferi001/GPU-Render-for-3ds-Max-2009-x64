-- Where the 360 degree demo stops: output\pano_dbg.txt
(
    local o = createFile (GR_TESTS + @"output\pano_dbg.txt")
    fn st s = ( format "%\n" s to:o; flush o )
    try ( grDemo "360 degrees"; st ("built, objects " + objects.count as string) ) catch (st ("build: " + getCurrentException()))
    st ("cameras " + (for c in cameras collect c.name) as string)
    for q in #(#("small", 256, 128, 0), #("small denoised", 256, 128, 1), #("full", 2048, 1024, 1)) do try
    (
        GPURender.setOption "denoise" q[4]
        local c = (for x in cameras where superClassOf x == camera collect x)[1]
        close (render camera:c outputSize:[q[2], q[3]] vfb:false quiet:true outputfile:(GR_TESTS + @"output\bh\pd_" + q[1] + ".png"))
        st (q[1] + " ok")
    ) catch (st (q[1] + ": " + getCurrentException()))
    close o
    deleteFile (GR_TESTS + @"output\pano_dbg_log.txt"); copyFile (sysInfo.tempdir + "gpurender_log.txt") (GR_TESTS + @"output\pano_dbg_log.txt")
)
