-- How maps sit in mental ray's skin, SSS and car paint materials: output\sss_maps.txt
(
    local o = createFile (GR_TESTS + @"output\sss_maps.txt")
    for c in #(SSS_Fast_Skin_Material__mi, SSS_Fast_Material__mi, SSS_Physical_Material__mi, Car_Paint_Material__mi) do
    (
        local m = c()
        format "== %  subs %\n" c m.numsubs to:o
        for i = 1 to (getNumSubTexmaps m) do format "  map % %\n" i (getSubTexmapSlotName m i) to:o
        for p in #(#overall_color_shader, #diffuse_color_shader, #front_sss_color_shader, #transmission_shader, #base_color_shader) do
            try ( setProperty m p (checker()); format "  % = % connected %\n" p (getProperty m p) (try (getProperty m (((substring (p as string) 1 ((p as string).count - 7)) + "_connected") as name)) catch ("?")) to:o )
            catch ( format "  %: %\n" p (getCurrentException()) to:o )
        for i = 1 to (getNumSubTexmaps m) do if (getSubTexmap m i) != undefined do format "  map % is %\n" i (getSubTexmap m i) to:o
    )
    format "done\n" to:o; close o
)
