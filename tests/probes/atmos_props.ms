-- Lists the parameters of Max's Fog and Volume Fog atmospherics and the
-- camera's environment range properties: output\atmos_props.txt
(
    local f = createFile (GR_TESTS + @"output\atmos_props.txt")
    for c in #(Fog, Volume_Fog) do
    (
        local a = c()
        format "== %\n" c to:f
        for p in getPropNames a do format "  % = %\n" p (try (getProperty a p) catch ("?")) to:f
    )
    local cam = Targetcamera()
    format "== camera env props\n" to:f
    for p in getPropNames cam where matchPattern (p as string) pattern:"*ange*" or matchPattern (p as string) pattern:"*env*" do
        format "  % = %\n" p (getProperty cam p) to:f
    delete cam
    format "numAtmospherics %\n" numAtmospherics to:f
    close f
)
