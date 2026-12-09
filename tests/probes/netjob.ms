-- Backburner check: submits C:\Temp\gr_net\net_test.max (made by
-- netrender.ms) as a network job for frames 0-2 to the Manager on BBManager
-- (a machine name), waits for the frames (up to BBWait seconds, default
-- 600) and copies them to output\net\bb_####.tga, with a status log
-- (net_bb.txt). Compare with ui_####.tga from netrender.ms.
(
    local work = @"C:\Temp\gr_net\"
    local outDir = GR_TESTS + @"output\net\"
    local f = createFile (outDir + "net_bb.txt")
    try
    (
        for i = 0 to 2 do deleteFile (work + "bb_000" + i as string + ".tga")
        loadMaxFile (work + "net_test.max") quiet:true
        rendOutputFilename = work + "bb_.tga"
        rendSaveFile = true
        local m = netrender.getmanager()
        local ok = m.connect #manual BBManager
        format "connect to %: %\n" BBManager ok to:f
        if ok do
        (
            local srv = m.getservers()
            format "servers: %\n" (for s in srv collect s.name) to:f
            local job = m.newjob()
            job.name = "GPU Render net test " + (timeStamp() as string)
            job.fromFrame = 0; job.toFrame = 2
            job.submit()
            format "submitted %\n" job.name to:f
            local waitS = if BBWait == undefined then 600 else BBWait
            local t0 = timeStamp()
            while (timeStamp() - t0) < waitS * 1000 and not (doesFileExist (work + "bb_0002.tga")) do sleep 2
            sleep 3
            format "waited % s\n" ((timeStamp() - t0) / 1000.0) to:f
            for i = 0 to 2 do
            (
                local fname = work + "bb_000" + i as string + ".tga"
                format "bb_000%.tga exists: %\n" i (doesFileExist fname) to:f
                deleteFile (outDir + "bb_000" + i as string + ".tga")
                copyFile fname (outDir + "bb_000" + i as string + ".tga")
            )
            m.disconnect()
        )
    )
    catch ( format "net_bb: %\n" (getCurrentException()) to:f )
    close f
)
