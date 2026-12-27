-- Builds and renders the four demo scenes: output\bh\demo_*.png, output\demos.txt
global GR_DEMOS
global GRDemosBatch = true, GRDemosDir = GR_TESTS + @"..\scripts\"
fileIn (GR_TESTS + "..\\scripts\\GPURender_Demos.ms")
(
    local o = createFile (GR_TESTS + @"output\demos.txt")
    for q in (if classOf GR_DEMOS == Array then GR_DEMOS else #("Materials", "Campfire", "Toon", "360 degrees")) do try
    (
        grDemo q
        local f = GR_TESTS + @"output\bh\demo_" + (substring q 1 3) + ".png", t0 = timeStamp()
        if doesFileExist f do deleteFile f
        close (render camera:(for c in cameras where superClassOf c == camera collect c)[1] outputSize:[renderWidth, renderHeight] vfb:false quiet:true outputfile:f)
        format "% % s\n" q ((timeStamp() - t0) / 1000.0) to:o; flush o
    ) catch (format "% %\n" q (getCurrentException()) to:o)
    resetMaxFile #noPrompt; renderers.current = GPU_Render()   -- (the demo's settings must not reach the next test)
    format "done\n" to:o; close o; format "demos: done\n"
)
