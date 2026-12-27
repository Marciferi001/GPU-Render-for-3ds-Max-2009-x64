-- Sixth part of retest_300.ms: old scenes on the render machine. They are only loaded and
-- rendered small, never saved (autosave is off meanwhile). Lens Effects from ForTheProject.max.
(
    local out = createFile (GR_TESTS + @"output\retest_f.txt"), auto = autosave.Enable
    autosave.Enable = false
    local dir = (getDir #scene) + "\\", lg = sysInfo.tempdir + "gpurender_log.txt"
    fn mean3 p = ( local b = openBitMap p, m = 0.0, n = 0; for y = 0 to b.height - 1 by 3 do for q in getPixels b [0, y] b.width do ( m += q.value; n += 1 ); close b; m / n )
    for f in #("First_real_one", "Testing", "New_test", "tsttstststest", "Video", "ForTheProject") do try
    (
        loadMaxFile (dir + f + ".max") quiet:true useFileUnits:true
        local isGr = matchPattern (classOf renderers.current as string) pattern:"*GPU*"
        format "%: renderer %, % objects, % effects %\n" f (classOf renderers.current) objects.count numEffects (for i = 1 to numEffects collect (classOf (getEffect i)) as string) to:out
        if isGr do for n in #("gi", "giBounces", "giPaths", "antialiasing", "maxDepth", "exposure", "denoise", "noiseThreshold", "skyMultiplier", "fireLight", "outlines", "lightMixer", "bloom", "clouds") do
            format "  % = %\n" n (try (GPURender.getOption n) catch ("?")) to:out
        if not isGr do renderers.current = GPU_Render()
        try ( GPURender.setOption "antialiasing" 2; GPURender.setOption "giPaths" 2; GPURender.setOption "denoise" 1 ) catch ()
        local cs = for c in cameras where superClassOf c == camera collect c
        for k in (if numEffects > 0 then #("fx", "nofx")          -- (no Scanline: it hangs on the 2-million-triangle water)
            else #("fx")) do
        (
            if k == "nofx" or k == "scan_nofx" then for i = 1 to numEffects do setActive (getEffect i) false else for i = 1 to numEffects do setActive (getEffect i) true
            if k == "scan" do renderers.current = Default_Scanline_Renderer()
            local p = GR_TESTS + @"output\bh\old_" + f + "_" + k + ".png", t0 = timeStamp(), b
            deleteFile p
            if cs.count > 0 then b = render camera:cs[1] outputSize:[400, 300] vfb:false quiet:true outputfile:p
            else b = render outputSize:[400, 300] vfb:false quiet:true outputfile:p
            if b != undefined do close b
            format "  %: % s\n" k ((timeStamp() - t0) / 1000.0) to:out
            if k == "fx" do ( deleteFile (GR_TESTS + @"output\old_log_" + f + ".txt"); copyFile lg (GR_TESTS + @"output\old_log_" + f + ".txt") )
        )
        flush out
    ) catch (format "%: %\n" f (getCurrentException()) to:out)
    resetMaxFile #noPrompt
    autosave.Enable = auto
    close out
    format "retest_f: done\n"
)
