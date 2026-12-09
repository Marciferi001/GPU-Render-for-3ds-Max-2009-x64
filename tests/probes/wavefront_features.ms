-- Wavefront mode against the one-kernel mode on the scene tests that use
-- motion blur, depth of field, fog, render elements and buckets. Runs each
-- test twice (GPURender.setOption "wavefront" 0, then 1) from a reset scene
-- and copies its images to output\wff\<mode>_<name>. Compare with
-- wavefront_features.py. Run config.ms first. Takes several minutes.
(
    local outDir = GR_TESTS + @"output\"
    local dst = outDir + @"wff\"
    makeDir dst
    -- test script(s), images it writes (relative to output\)
    local els = for n in #("beauty", "RE_Alpha", "RE_Background", "RE_Diffuse", "RE_DiffuseUnlit", "RE_Lighting", "RE_MaterialID",
                           "RE_ObjectID", "RE_Reflection", "RE_Refraction", "RE_SelfIllum", "RE_Specular", "RE_ZDepth") collect (@"elements\" + n + ".hdr")
    local tests = #(
        #(#("motion_blur_test.ms"), #("mb_objects.png", "mb_camera.png")),
        #(#("absorption_dof_opacity_test.ms"), #("absorb_wff_nodof.png", "absorb_wff_dof.png")),
        #(#("atmosphere_test.ms"), #("atmo_std_gpu.png", "atmo_lin_gpu.png", "atmo_layer_gpu.png", "atmo_two_gpu.png",
                                    "atmo_vol_gpu.png", "atmo_volgiz_gpu.png", "atmo_vlight_gpu.png", "atmo_fire_gpu.png")),
        #(#("elements_test.ms"), els),
        #(#("base_scene_test.ms", "buckets_4k_test.ms"), #("p5_big.png")))
    global GR_P1_TAG = "wff"
    for wf in #(0, 1) do for t in tests do
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render()
        GPURender.setOption "wavefront" wf
        local t0 = timeStamp()
        for s in t[1] do
            try (fileIn (GR_TESTS + @"scenes\" + s)) catch (format "wavefront_features: % %\n" s (getCurrentException()))
        format "wavefront_features: wavefront % % took % ms\n" wf t[1][t[1].count] (timeStamp() - t0)
        for f in t[2] do
        (
            local d = dst + wf as string + "_" + (filenameFromPath f)
            deleteFile d
            if not (copyFile (outDir + f) d) do format "wavefront_features: no %\n" f
        )
    )
    GPURender.setOption "wavefront" 0
    format "wavefront_features: done\n"
)
