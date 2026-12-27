-- Part 7 of retest_300.ms: Blur by ID (retest_300c.ms), scenes for the RTX 5080, and why
-- Scanline hangs on ForTheProject.max (only loaded, never saved; GR_HANG picks the steps).
global GR_HANG
(
    local lgf = GR_TESTS + @"output\retest_h.txt"
    fn note s f = ( local o = openFile f mode:"a"; format "%\n" s to:o; close o )
    if GR_HANG == undefined then
    (
        close (createFile lgf)
        note ("autosave " + autosave.Enable as string + ", machine time " + localTime) lgf
        try (fileIn (GR_TESTS + "probes\\retest_300c.ms")) catch (note ("300c: " + (getCurrentException())) lgf)
        global GR_SAVE_GRS = #("rs_interior_real", "rs_wax_real", "rs_drink_real", "rs_clouds_real")
        try (fileIn (GR_TESTS + "scenes\\realism_test.ms")) catch (note ("realism: " + (getCurrentException())) lgf)
        GR_SAVE_GRS = undefined
        note "part 1 done" lgf
    )
    else
    (
        local auto = autosave.Enable
        for k in GR_HANG do
        (
            autosave.Enable = false
            loadMaxFile ((getDir #scene) + "\\ForTheProject.max") quiet:true useFileUnits:true
            autosave.Enable = auto
            for l in lights where superClassOf l == light do note ("  light " + l.name + " " + (classOf l) as string + ", shadows " + (try (l.castShadows as string + " " + (classOf l.shadowGenerator) as string) catch ("?"))) lgf
            while numEffects > 0 do deleteEffect 1
            if k == "nowater" do delete $Water
            if k == "noshadow" do for l in lights where superClassOf l == light do try (l.castShadows = false) catch ()
            if k == "shadowmap" do for l in lights where superClassOf l == light do try (l.shadowGenerator = shadowMap()) catch ()
            if k == "standard" do $Water.material = StandardMaterial diffuse:(color 20 40 60)
            renderers.current = Default_Scanline_Renderer()
            note ("> " + k) lgf
            local t0 = timeStamp(), b = render camera:(for c in cameras where superClassOf c == camera collect c)[1] outputSize:[200, 150] vfb:false quiet:true
            note ("  " + ((timeStamp() - t0) / 1000.0) as string + " s") lgf
            if b != undefined do close b
            resetMaxFile #noPrompt
        )
        note "part 2 done" lgf
    )
    format "retest_h: done\n"
)
