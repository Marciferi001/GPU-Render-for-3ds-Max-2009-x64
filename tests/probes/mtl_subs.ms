-- Where the materials keep their settings (parameter blocks): output\mtl_subs.txt
(
    local out = createFile (GR_TESTS + @"output\mtl_subs.txt")
    fn walk o ind d out = ( if d < 5 and o != undefined do for i = 1 to (try o.numSubs catch 0) do (
        local s = try (getSubAnim o i) catch undefined
        format "%% = % (% subs) value %\n" ind (try (getSubAnimName o i) catch "?") (s as string) (try s.numSubs catch 0) (try (s.value as string) catch "?") to:out
        if s != undefined do walk s (ind + "  ") (d + 1) out ) )
    for m in #(RaytraceMaterial(), Architectural(), Arch___Design__mi(), MatteShadow(), Blend(), TopBottom(), DoubleSided(), compositematerial(), Shellac()) do
    ( format "=== %\n" m to:out; walk m "  " 0 out )
    local b = bitmaptexture()
    format "=== bitmap\n" to:out; for p in getPropNames b.coords do format "  coords.% = %\n" p (getProperty b.coords p) to:out
    for p in getPropNames b do format "  % = %\n" p (try (getProperty b p) catch "?") to:out
    close out
)
