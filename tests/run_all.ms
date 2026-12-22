-- Runs every scene test in order (base scene first) and writes
-- output\run_all_log.txt: each script, its time, and any error.
-- Tests that compare two panel settings run twice (GI off / on, clay,
-- texture compression), setting the option and the output tag themselves.
-- Run config.ms first. With GRIsolate = true, each script starts from a
-- reset scene (GPU Render with default panel settings) plus base_scene_test.
-- Loaded before the block: its functions must exist when the block compiles.
filein (GR_TESTS + "gr_options.ms")
(
    -- #(script, MAXScript run before it: panel options and output tag)
    local runs = #(
        #("base_scene_test", ""), #("pbr_test", ""), #("normal_map_hdr_test", ""),
        #("normal_map_top_light_test", ""), #("region_crop_blowup_test", ""), #("buckets_4k_test", ""),
        #("procedural_maps_test", ""), #("falloff_gradient_test", ""), #("instancing_test", ""),
        #("motion_blur_test", ""), #("deform_blur_test", ""), #("elements_test", ""), #("ies_glow_maps_test", ""),
        #("absorption_dof_opacity_test", "grSet \"gi\" 0; global GR_P1_TAG = \"gioff\""),
        #("absorption_dof_opacity_test", "grSet \"gi\" 1; global GR_P1_TAG = \"gion\""),
        #("translucency_test", "grSet \"gi\" 0; global GR_TL_TAG = \"gioff\""),
        #("translucency_test", "grSet \"gi\" 1; global GR_TL_TAG = \"gion\""),
        #("texture_compression_test", "grSet \"compressTextures\" 0; global GR_TC_TAG = \"off\""),
        #("texture_compression_test", "grSet \"compressTextures\" 1; global GR_TC_TAG = \"on\""),
        #("ao_clay_test", "grSet \"clay\" 0; global GR_AC_TAG = \"normal\""),
        #("ao_clay_test", "grSet \"clay\" 1; global GR_AC_TAG = \"clay\""),
        #("s_items_test", ""), #("maps_aniso_test", ""), #("lights_denoise_test", ""), #("alpha_map_test", ""), #("atmosphere_test", ""), #("convert_test", ""), #("particles_test", ""), #("realism_test", ""),
        -- animation checks (probes; they load or reset their own scenes)
        #(@"..\probes\animsky", "loadMaxFile (GR_TESTS + @\"scenes\\daylight_ies.max\") quiet:true; global ISUseGPU = false; global ASSingle = false"),
        #(@"..\probes\animsky", "loadMaxFile (GR_TESTS + @\"scenes\\daylight_ies.max\") quiet:true; global ISUseGPU = true; global ASSingle = false"),
        #(@"..\probes\animlamp", ""), #(@"..\probes\animmotion", ""))
    global AMCases = undefined
    local logName = GR_TESTS + @"output\run_all_log.txt"
    local f = createFile logName
    close f
    for r in runs do
    (
        local n = r[1]
        local t0 = timeStamp()
        local err = ""
        if GRIsolate == true and n != "base_scene_test" do
        (
            resetMaxFile #noPrompt
            renderers.current = GPU_Render()
            try (filein (GR_TESTS + @"scenes\base_scene_test.ms")) catch ()
        )
        -- A leftover exposure control (e.g. mr Photographic from the mental ray
        -- probes) would darken every GPU image; tests that want one set their own.
        SceneExposureControl.exposureControl = undefined
        -- GRWorkQueue = true: every test through the plugin's work queue (workQueue option).
        if GRWorkQueue == true do try (GPURender.setOption "workQueue" 1) catch ()
        if r[2] != "" do execute r[2]
        try (filein (GR_TESTS + @"scenes\" + n + ".ms")) catch (err = getCurrentException())
        grRestore()
        f = openFile logName mode:"a"
        format "% [%] %s %\n" n r[2] ((timeStamp() - t0) / 1000.0) err to:f
        close f
    )
    for g in #("GR_P1_TAG", "GR_TL_TAG", "GR_TC_TAG", "GR_AC_TAG") do execute ("global " + g + " = undefined")
    f = openFile logName mode:"a"
    format "DONE\n" to:f
    close f
)
