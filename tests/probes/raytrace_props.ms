-- Lists the Raytrace map's parameters: output\raytrace_props.txt
(
    local f = createFile (GR_TESTS + @"output\raytrace_props.txt")
    local r = Raytrace()
    for p in getPropNames r.parameters do format "% = %\n" p (try (getProperty r.parameters p) catch ("?")) to:f
    close f
)
