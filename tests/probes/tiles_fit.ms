-- Tiles map layouts: renders a Tiles map (brick 255, mortar 0) with renderMap
-- into output\tiles_<name>.tga (TFSize, default 512) for each case in TFCases:
-- #(name, property name/value pairs...). Defaults: every Tile Type 0-7 with no
-- fade or colour variance.
(
    local outDir = GR_TESTS + @"output\"
    local sz = if TFSize == undefined then 512 else TFSize
    local cases = TFCases
    if cases == undefined do
        cases = for k = 0 to 7 collect #("type" + k as string, #Tile_Type, k)
    local f = createFile (outDir + "tiles_cases.txt")
    for c in cases do
    (
        local tl = Tiles Brick_Color:white Mortar_Color:black Fade_Variance:0.0 Color_Variance:0.0
        for k = 2 to c.count by 2 do setProperty tl c[k] c[k + 1]
        local bm = renderMap tl size:[sz, sz] filter:false display:false
        bm.filename = outDir + "tiles_" + c[1] + ".tga"
        save bm
        close bm
        format "%" c[1] to:f
        for p in getPropNames tl where p != #coords and p != #Bricks and p != #Mortar_Map and p != #Bricks_Map and p != #Mortar do format " %=%" p (getProperty tl p) to:f
        format "\n" to:f
    )
    close f
)
