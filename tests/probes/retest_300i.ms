-- Part 8 of retest_300.ms: Scanline's time on wavy water (GPU PBR and Standard) by size and
-- shadow type - why ForTheProject.max (2 million triangles) seems to hang there.
(
    global bhScene, bhSet, bhRender, bhStd, bhPbr, BHCam, BHOut
    local o = createFile (GR_TESTS + @"output\retest_i.txt")
    for s in #(70, 140, 280) do for m in #("pbr", "std") do for sh in #("none", "ray", "map") do try
    (
        bhScene(); delete $BHFloor
        local w = plane name:"W" length:600 width:600 lengthsegs:s widthsegs:s
        addModifier w (Noisemodifier scale:40 strength:[0, 0, 12])
        w.material = if m == "pbr" then bhPbr white rough:0.0 trans:1.0 else bhStd (color 60 90 120)
        if sh == "none" then $BHLight.castShadows = false else $BHLight.shadowGenerator = (if sh == "ray" then raytraceShadow() else shadowMap())
        renderers.current = Default_Scanline_Renderer()
        local t0 = timeStamp(), b = render camera:BHCam outputSize:[200, 150] vfb:false quiet:true
        format "% tris % %: % s\n" (s * s * 2) m sh ((timeStamp() - t0) / 1000.0) to:o
        close b; flush o
    ) catch (format "% % %: %\n" s m sh (getCurrentException()) to:o)
    close o
    format "retest_i: done\n"
)
