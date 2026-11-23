if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local out = createFile (GR_TESTS + @"output\envmap_probe.txt")
    local b = Bitmaptexture()
    format "default: type % mapping %\n" b.coords.mappingType b.coords.mapping to:out
    b.coords.mappingType = 1
    format "after type=1: type % mapping %\n" b.coords.mappingType b.coords.mapping to:out
    for i = 0 to 4 do
    (
        try ( b.coords.mapping = i; format "mapping=% ok -> %\n" i b.coords.mapping to:out )
        catch ( format "mapping=% error\n" i to:out )
    )
    showProperties b.coords to:out
    close out
)
