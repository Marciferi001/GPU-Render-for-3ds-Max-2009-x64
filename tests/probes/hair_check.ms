-- Hair and Fur: does GPU Render get the hairs as geometry? A sphere with a
-- Hair and Fur (WSM) modifier. Prints the modifier's and the Hair and Fur
-- render effect's properties (to find the "geometry" rendering mode), sets
-- the effect to geometry where a property allows, then renders GPU Render
-- and Scanline: output\hair_gpu.png, hair_scan.png, hair_gpu_log.txt
-- (its "object" lines give the sphere's triangle count with the hairs).
-- Options: HFMethod (hairMode), HFRenderers (#(#gpu, #scan)), HFTag (image suffix).
(
    resetMaxFile #noPrompt
    SceneExposureControl.exposureControl = undefined
    local out = GR_TESTS + @"output\"
    local f = createFile (out + "hair_check_out.txt")
    local s = sphere name:"HairBall" radius:40 segs:24 pos:[0, 0, 40]
    s.material = StandardMaterial diffuse:(color 180 120 80)
    plane length:400 width:400
    local hm = try (HairMod()) catch (undefined)
    if hm == undefined do hm = try (Hair_and_Fur()) catch (undefined)
    if hm == undefined then format "no Hair and Fur modifier class\n" to:f
    else
    (
        addModifier s hm
        format "modifier: %\nproperties: %\n" (classOf hm) (getPropNames hm) to:f
        try (hm.HairCount = 3000) catch ()
        select s; max modify mode; completeRedraw(); max create mode; clearSelection()
    )
    -- The Hair and Fur render effect: added by the UI with the first hair
    -- modifier, but not by a script, so add it here (HFMethod sets hairMode: 1 buffer, 2 geometry, 3 mr prim,
    -- measured in Scanline 9 Dec; 0 renders no hair).
    if numEffects == 0 do try (addEffect (HairEffect())) catch (format "no HairEffect class\n" to:f)
    for i = 1 to numEffects do
    (
        local e = getEffect i
        format "effect %: % %\nproperties: %\n" i e (classOf e) (getPropNames e) to:f
        for pn in getPropNames e where matchPattern (pn as string) pattern:"*method*" or matchPattern (pn as string) pattern:"*render*" do
            format "  % = %\n" pn (getProperty e pn) to:f
        if HFMethod != undefined do for pn in getPropNames e where (pn as string) == "hairMode" do
            try (setProperty e pn HFMethod; format "  set % = %\n" pn HFMethod to:f) catch (format "  could not set %\n" pn to:f)
    )
    omniLight pos:[-200, -300, 300] castShadows:true
    local cam = Targetcamera fov:45 pos:[0, -260, 160] target:(targetObject pos:[0, 0, 40])
    for r in (if HFRenderers != undefined then HFRenderers else #(#gpu, #scan)) do
    (
        renderers.current = if r == #gpu then GPU_Render() else Default_Scanline_Renderer()
        local bm = render camera:cam outputSize:[480, 360] vfb:false quiet:true
        local fn0 = out + "hair_" + r as string + (if HFTag != undefined then HFTag else "") + ".png"
        deleteFile fn0
        bm.filename = fn0
        save bm
        close bm
    )
    local lg = out + "hair_gpu_log.txt"
    deleteFile lg
    copyFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt") lg
    close f
    format "hair_check: done, see output\\hair_check_out.txt\n"
)
