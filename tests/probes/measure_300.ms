-- Measurements before writing the last 3.0 features: classes and values of mental ray's
-- skin and car paint materials (output\mr_props.txt), Volume Fog noise against Scanline
-- (output\bh\vf_<type>_<levels>_<scan|gpu>.png), rest of the bug hunt (output\bug_hunt5.txt).
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
global M3Last
global BHOnly = #("(none)"), bhBase, bhScene, bhGi, bhSet, bhStd, bhPbr, bhSmoke, bhRender, bhWarnings, bhGlassBox, BHCam, BHOut
fileIn (GR_TESTS + "probes\\bug_hunt.ms")
if M3Last != true do
(
    local out = createFile (GR_TESTS + @"output\mr_props.txt")
    local all = for c in material.classes collect c
    for c in all do format "class %\n" c to:out
    for c in all where matchPattern (c as string) pattern:"*SSS*" or matchPattern (c as string) pattern:"*Car_Paint*" or matchPattern (c as string) pattern:"*skin*" do try
    ( local m = c(); format "=== % (%)\n" c (m.classID as string) to:out; for p in getPropNames m do format "  % = %\n" p (try (getProperty m p) catch ("?")) to:out ) catch (format "=== % %\n" c (getCurrentException()) to:out)
    for c in textureMap.classes where matchPattern (c as string) pattern:"*mi" do format "map %\n" c to:out
    close out
)
if M3Last != true do
(
    local lg = createFile (GR_TESTS + @"output\vfog_noise.txt")
    for ty in #(0, 1, 2) do for lv in #(1.0, 3.0, 6.0) do for r in #("scan", "gpu") do try
    (
        resetMaxFile #noPrompt; backgroundColor = black
        plane length:400 width:400 pos:[0, 0, -20] material:(StandardMaterial diffuse:black specularLevel:0)
        local g = BoxGizmo length:200 width:200 height:6 pos:[0, 0, 0], v = Volume_Fog()
        addAtmospheric v; appendGizmo v g
        v.Density = 60; v.Step_Size = 1.0; v.Max_Steps = 100; v.Noise_Type = ty; v.levels = lv; v.size = 25; v.fog_color = white
        try (v.Exponential = 0; v.Fog_Background = 1) catch ()
        local c = targetCamera pos:[0, 0, 200] fov:45 target:(targetObject pos:[0, 0, 0])
        renderers.current = if r == "scan" then Default_Scanline_Renderer() else GPU_Render()
        if r == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0; GPURender.setOption "antialiasing" 3 )
        local p = GR_TESTS + @"output\bh\vf_" + ty as string + "_" + (lv as integer) as string + "_" + r + ".png"; deleteFile p
        close (render camera:c outputSize:[256, 256] vfb:false quiet:true outputfile:p)
        format "% % % type read back % density %\n" ty lv r v.Noise_Type v.Density to:lg
    ) catch (format "% % %: %\n" ty lv r (getCurrentException()) to:lg)
    close lg
)
(
    local o = createFile (GR_TESTS + @"output\bug_hunt5.txt")
    fn m5Go nm f o = ( format "> %\n" nm to:o; try ( f(); format "  % s\n" (bhRender nm [320, 240] BHCam) to:o ) catch (format "  ERROR %\n" (getCurrentException()) to:o); flush o )
    fn d1 = ( bhScene(); bhSet "dof" 1; bhSet "fStop" 1.4; bhSet "antialiasing" 6; BHCam.target.pos = [-45, -20, 25] )
    fn d2 = ( d1(); bhSet "fStop" 64 )
    fn d3 = ( d1(); bhGlassBox [40, -60, 0]; bhSet "apertureBlades" 5 )
    fn w1 = ( bhScene(); bhGi(); local m = bhPbr white rough:0.0 trans:1.0; m.ior = 1.33; m.absorptionColor = color 60 160 150; m.absorptionDistance = 40; local h = sphere radius:30 segs:48 hemisphere:0.5 pos:[0, -60, 0] material:m; convertToMesh h; meshop.deleteFaces h (for i = 1 to h.numfaces where (getFaceNormal h i).z < -0.99 collect i) )
    fn e1 = ( bhScene(); bhGi(); for x in #(#("bloom", 0.2), #("glare", 0.1), #("chromaticAberration", 0.01), #("lensDistortion", -0.1), #("filmGrain", 0.2), #("filmic", 1)) do bhSet x[1] x[2] )
    fn h1 = ( bhScene(); bhGi(); bhSet "mediumDensity" 0.002; local g = bhGlassBox [0, -70, 0]; addAtmospheric (Fog()) )
    fn h2 = ( bhScene(); bhGi(); bhSet "mediumDensity" 0.002; bhSet "denoise" 1; delete $BHLight; omniLight enabled:false; backgroundColor = black )
    fn h3 = ( bhScene(); bhGi(); bhSet "aerialDistance" 400; bhSmoke pos:[0, 20, 0] )
    fn s1 = ( bhScene(); bhGi(); bhSet "denoise" 1; bhSmoke pos:[0, -40, 0]; $BHBall.gbufferChannel = 3; $BHBox.gbufferChannel = 5
        local rm = maxOps.GetCurRenderElementMgr(); rm.RemoveAllRenderElements(); rm.SetElementsActive true
        for c in #(Z_Depth, Diffuse, alpha, Object_ID, Self_Illumination) do try ( local x = c elementName:(c as string); rm.AddRenderElement x; rm.SetRenderElementFilename (rm.NumRenderElements() - 1) (BHOut + "smel_" + c as string + ".png") ) catch () )
    for c in #(#("dof_14", d1), #("dof_64", d2), #("dof_glass5", d3), #("water_open", w1), #("fx_mild", e1), #("haze_glass_fog", h1), #("haze_no_sky", h2), #("aerial_smoke", h3), #("smoke_elements", s1)) do m5Go c[1] c[2] o
    -- effects in a region and a blowup against the full picture
    try ( e1(); bhSet "filmGrain" 0; viewport.setCamera BHCam; local f = render outputSize:[320, 240] vfb:false quiet:true, g = render outputSize:[320, 240] vfb:false quiet:true renderType:#regionCrop region:#(80, 60, 239, 179)
        f.filename = BHOut + "fxr_full.png"; save f; g.filename = BHOut + "fxr_crop.png"; save g; close f; close g ) catch (format "fx region: %\n" (getCurrentException()) to:o)
    local rmEnd = maxOps.GetCurRenderElementMgr(); rmEnd.RemoveAllRenderElements()
    resetMaxFile #noPrompt; format "done\n" to:o; close o
    format "measure_300: done\n"
)
