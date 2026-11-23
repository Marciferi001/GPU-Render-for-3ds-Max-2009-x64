if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local out = createFile (GR_TESTS + @"output\vray_probe.txt")
    try
    (
        local names = #("VRayMtl","VRayLightMtl","VRay2SidedMtl","VRayBlendMtl","VRayMtlWrapper","VRayOverrideMtl",
                        "VRayLight","VRaySun","VRayIES","VRayShadow","VRayHDRI","VRayMap","VRaySky","VRayColor",
                        "VRayEdgesTex","VRayDirt","VRayNormalMap","VRayCompTex","VRayBmpFilter","VRay")
        for n in names do
        (
            local c = execute n
            if c == undefined or (classOf c) == UndefinedClass then ( format "== % : not found\n" n to:out )
            else
            (
                format "== % : % (superclass %) classID %\n" n c (superClassOf c) c.classID to:out
                local inst = undefined
                try ( inst = createInstance c ) catch ( try ( inst = c() ) catch () )
                if inst == undefined then format "  (could not create)\n" to:out
                else
                (
                    for p in getPropNames inst do
                    (
                        local v = try (getProperty inst p) catch "?"
                        format "  % = %\n" p v to:out
                    )
                    if isKindOf inst node do delete inst
                )
            )
        )
        format "renderers: %\n" (for r in RendererClass.classes collect r) to:out
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:out )
    close out
)
