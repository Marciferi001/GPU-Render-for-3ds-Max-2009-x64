-- The materials GPU Render learns in 3.0: their classes, properties and defaults,
-- output\mtl_props.txt, and reference spheres mtl_<case>_<scan|mr|gpu>.png.
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local out = createFile (GR_TESTS + @"output\mtl_props.txt")
    format "%\n" (for c in material.classes collect c as string) to:out
    for n in #("Arch___Design__mi", "Architectural", "RaytraceMaterial", "Raytrace_Material", "Blend", "DoubleSided", "TopBottom", "MatteShadow", "compositematerial", "Shellac", "InkNPaint", "Shell_Material") do
        try
        (
            local m = (execute n)()
            format "=== % (%)\n" n (m.classID as string) to:out
            for p in getPropNames m do format "  % = %\n" p (try (getProperty m p) catch ("?")) to:out
        )
        catch (format "=== %: %\n" n (getCurrentException()) to:out)
    format "=== lights / cameras\n" to:out
    resetMaxFile #noPrompt
    local l = omniLight castShadows:true
    showProperties l to:out
    showProperties l.shadowGenerator to:out
    format "done\n" to:out
    close out
)
