if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- After a fix build: the cases of the bug hunt that were wrong, the light mixer against a
-- real render, render effects, old scenes, the bench file and the program sizes.
-- Logs: output\retest_*.txt
global RTOut = GR_TESTS + @"output\"
fn rtKeep n = ( deleteFile (RTOut + "retest_" + n + ".txt"); copyFile (RTOut + @"bh\bug_hunt.txt") (RTOut + "retest_" + n + ".txt") )
fn rtDo f = try (fileIn (GR_TESTS + "probes\\" + f)) catch (format "%: %\n" f (getCurrentException()))
global BH2Only = #("maps_*", "save_ref", "save_undone", "refl_flatmirror")
rtDo "bug_hunt2.ms"; rtKeep "2"
global BHOnly = #("cam_ortho*", "std_*", "new_*", "smoke_ref", "smoke_glass*", "light_inside*", "mtl_*", "map_*", "geo_flipped")
rtDo "bug_hunt.ms"; rtKeep "1"
global MRWhich = #("gpu"), MROnly = #("ray", "ray_mirror", "ad", "arch")
rtDo "mtl_refs.ms"
rtDo "bump2d_fit.ms"

-- Render effects: Blur on one Object ID or Material ID, whole image and region, against Scanline.
(
    local out = createFile (RTOut + "retest_fx.txt")
    format "effects: %\n" (for c in renderEffect.classes collect c as string) to:out
    fn fxScene =
    (
        global BHOnly = #("(none)"); bhScene(); $BHBall.gbufferChannel = 3; $BHBox.material.effectsChannel = 2
        while numEffects > 0 do deleteEffect 1
    )
    fn setLike e pat v out = for p in getPropNames e where matchPattern (p as string) pattern:pat do ( try (setProperty e p v) catch (); format "    % = %\n" p (getProperty e p) to:out )
    for k in #("obj", "mtl", "glow") do for r in #("gpu", "scan") do try
    (
        fxScene()
        local e = if k == "glow" then (execute "Lens_Effects()") else (execute "Blur()")
        addEffect e
        if r == "gpu" do format "%: %\n" k (getPropNames e) to:out
        setLike e "*imageActive*" false out; setLike e "*wholeImage*" false out
        if k == "obj" do ( setLike e "*objIdActive*" true out; setLike e "*objIdIds*" #(3) out )
        if k == "mtl" do ( setLike e "*matIdActive*" true out; setLike e "*matIdIds*" #(2) out )
        renderers.current = if r == "gpu" then GPU_Render() else Default_Scanline_Renderer()
        if r == "gpu" do ( bhSet "gi" 0; bhSet "denoise" 0 )
        bhRender ("fx_" + k + (if r == "scan" then "_scan" else "")) [320, 240] BHCam
    ) catch (format "% %: %\n" k r (getCurrentException()) to:out)
    while numEffects > 0 do deleteEffect 1
    -- Scenes saved with earlier versions (only read, never saved).
    for f in #(GR_TESTS + @"scenes\daylight_ies.max", GR_TESTS + @"scenes\daylight_mr.max", GR_TESTS + @"output\realism_save.max") do try
    (
        loadMaxFile f quiet:true useFileUnits:true
        local isGr = matchPattern (classOf renderers.current as string) pattern:"*GPU*"
        format "%: renderer %\n" (filenameFromPath f) (classOf renderers.current) to:out
        if isGr do format "  %\n" (for n in (filterString ((GPURender.optionNames()) as string) " ,;\n()#\"") collect (n + "=" + ((try (GPURender.getOption n) catch ("?")) as string))) to:out
        local c = (for x in cameras where superClassOf x == camera collect x)[1]
        if not isGr do renderers.current = GPU_Render()
        local t = bhRender ("old_" + getFilenameFile f) [320, 240] c
        format "  rendered in % s\n" t to:out
    ) catch (format "%: %\n" f (getCurrentException()) to:out)
    close out
)
rtDo "make_bench.ms"
rtDo "v3_speed.ms"
resetMaxFile #noPrompt
format "retest: done\n"
