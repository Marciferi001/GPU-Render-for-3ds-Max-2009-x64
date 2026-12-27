(
    local o = createFile (GR_TESTS + @"output\sss_bump.txt"), m = SSS_Fast_Skin_Material__mi()
    local b = m.bump
    format "% % %\n" b (classOf b) (try ((getPropNames b) as string) catch ("?")) to:o
    for p in getPropNames b do format "  % = %\n" p (try (getProperty b p) catch ("?")) to:o
    format "subs %\n" (getNumSubTexmaps b) to:o
    for i = 1 to (getNumSubTexmaps b) do format "  %\n" (getSubTexmapSlotName b i) to:o
    format "done\n" to:o; close o
)
global GR_SUNONLY = true
fileIn (GR_TESTS + "probes\\units_test.ms")
