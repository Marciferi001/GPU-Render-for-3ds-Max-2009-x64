if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local out = createFile (GR_TESTS + @"output\proc_probe.txt")
    for c in #(Marble, Wood, Cellular, Smoke, Dent, Falloff, VRayPhysicalCamera) do
    (
        try
        (
            local inst = createInstance c
            format "== % classID % super %\n" c c.classID (superClassOf c) to:out
            for p in getPropNames inst do format "  % = %\n" p (try (getProperty inst p) catch "?") to:out
        )
        catch ( format "== %: ERROR %\n" c (getCurrentException()) to:out )
    )
    close out
)
