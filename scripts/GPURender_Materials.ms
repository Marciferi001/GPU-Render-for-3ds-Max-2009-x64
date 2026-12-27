-- GPU Render Material Library: ready-made GPU PBR Materials.
--
-- Pick a group and a material, then
--   To selection        puts it on the selected objects (one material for all)
--   To Material Editor  puts it into the active slot, to look at or change
-- Double-click does the first with objects selected, else the second.
-- Ctrl+Z takes it off the objects again. Everything is a normal GPU PBR Material:
-- change any value afterwards, add your own maps.
--
-- Glass colour (absorption) and the softness of wax, skin and the like depend on
-- the object's size. "Fit to the object's size" (on) sets them so that they look
-- right on the selected object whatever its size; off: real centimetres in the
-- scene's units, for scenes built in real size.
--
-- From a script (global GRMaterialsBatch = true: no dialog):
--   grMaterialNames()            -> #(#("Metals", #("Gold", ...)), ...)
--   grMakeMaterial "Gold" size:1.0  -> the material, or undefined (size 1: real centimetres)
--   grObjectSize $Ball01            -> the size to give, to fit an object
(
    global grMakeMaterial, grMaterialNames, grObjectSize, GRMaterialsRollout, GRMaterialsBatch
    try (destroyDialog GRMaterialsRollout) catch ()

    -- Name, base colour, then property / value pairs. "cm": a length in centimetres.
    local lib = #(
        #("Metals", #(
            #("Gold",              color 255 196 88,  #(#metallic, 1.0, #roughness, 0.12)),
            #("Silver",            color 247 243 233, #(#metallic, 1.0, #roughness, 0.10)),
            #("Copper",            color 243 162 137, #(#metallic, 1.0, #roughness, 0.18)),
            #("Chrome",            color 200 202 205, #(#metallic, 1.0, #roughness, 0.03)),
            #("Aluminium, brushed", color 232 233 235, #(#metallic, 1.0, #roughness, 0.32, #anisotropy, 0.8)),
            #("Steel, satin",      color 190 188 184, #(#metallic, 1.0, #roughness, 0.35)),
            #("Iron, cast",        color 110 108 106, #(#metallic, 1.0, #roughness, 0.62)),
            #("Brass",             color 228 190 110, #(#metallic, 1.0, #roughness, 0.22)),
            #("Bronze, old",       color 140 98 58,   #(#metallic, 1.0, #roughness, 0.45)))),
        #("Glass and liquids", #(
            #("Glass, clear",      color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.52)),
            #("Glass, frosted",    color 255 255 255, #(#transmission, 1.0, #roughness, 0.35, #ior, 1.52)),
            #("Glass, bottle green", color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.52, #absorptionColor, color 70 140 80, #absorptionDistance, "cm3.0")),
            #("Glass, amber",      color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.52, #absorptionColor, color 200 110 30, #absorptionDistance, "cm3.0")),
            #("Crystal",           color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.60, #dispersion, 0.3)),
            #("Diamond",           color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 2.42, #dispersion, 0.5)),
            #("Ice",               color 250 253 255, #(#transmission, 1.0, #roughness, 0.08, #ior, 1.31, #priority, 1)),
            #("Water",             color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.33, #priority, 2)),
            #("Soap bubble",       color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.0, #filmThickness, 420.0, #filmVariation, 0.6)),
            #("Oil on water",      color 6 7 8,       #(#roughness, 0.04, #filmThickness, 380.0, #filmVariation, 0.9)),
            #("Red wine",          color 255 255 255, #(#transmission, 1.0, #roughness, 0.0, #ior, 1.34, #absorptionColor, color 120 8 20, #absorptionDistance, "cm3.0", #priority, 2)))),
        #("Plastic, rubber, paint", #(
            #("Plastic, glossy red", color 190 24 20, #(#roughness, 0.12)),
            #("Plastic, matt white", color 225 225 222, #(#roughness, 0.55)),
            #("Rubber, black",     color 24 24 25,    #(#roughness, 0.75)),
            #("Car paint, red",    color 150 8 10,    #(#metallic, 0.35, #roughness, 0.42, #coat, 1.0, #coatRoughness, 0.02)),
            #("Car paint, red metallic", color 150 8 10, #(#metallic, 0.35, #roughness, 0.42, #coat, 1.0, #coatRoughness, 0.02, #flakes, 0.35, #flakeSize, "cm0.03")),
            #("Car paint, dark blue", color 10 26 82, #(#metallic, 0.45, #roughness, 0.40, #coat, 1.0, #coatRoughness, 0.02)),
            #("Car paint, silver", color 175 178 182, #(#metallic, 0.80, #roughness, 0.38, #coat, 1.0, #coatRoughness, 0.02, #flakes, 0.5, #flakeSize, "cm0.02")),
            #("Lacquer, black",    color 8 8 9,       #(#roughness, 0.30, #coat, 1.0, #coatRoughness, 0.01)),
            #("Wall paint, white", color 228 226 220, #(#roughness, 0.90)))),
        #("Stone, ceramic, wood", #(
            #("Porcelain",         color 238 236 230, #(#roughness, 0.25, #coat, 1.0, #coatRoughness, 0.02)),
            #("Concrete",          color 142 140 134, #(#roughness, 0.88)),
            #("Clay, fired",       color 176 92 60,   #(#roughness, 0.80)),
            #("Marble, polished",  color 236 232 224, #(#roughness, 0.15, #sssRadius, "cm0.4")),
            #("Wood, varnished",   color 124 74 38,   #(#roughness, 0.45, #coat, 0.8, #coatRoughness, 0.08)))),
        #("Soft and organic", #(
            #("Candle wax",        color 246 226 190, #(#roughness, 0.40, #sssRadius, "cm0.6")),
            #("Soap",              color 236 214 206, #(#roughness, 0.30, #sssRadius, "cm0.5")),
            #("Milk",              color 252 250 244, #(#roughness, 0.10, #sssRadius, "cm0.3")),
            #("Skin, light",       color 226 172 148, #(#roughness, 0.48, #sssRadius, "cm0.15")),
            #("Leaf",              color 70 118 40,   #(#roughness, 0.45, #translucency, 0.45, #translucencyColor, color 130 180 50)),
            #("Velvet, red",       color 110 8 16,    #(#roughness, 0.95, #sheen, 1.0)),
            #("Cloth, cotton",     color 205 200 190, #(#roughness, 1.0, #sheen, 0.25)),
            #("Paper",             color 240 238 230, #(#roughness, 0.95, #translucency, 0.25, #translucencyColor, color 240 232 214)))),
        #("Hair and fur (hair made as geometry)", #(
            #("Hair, black",       color 14 10 9,     #(#roughness, 0.32, #hairShading, 2)),
            #("Hair, brown",       color 74 42 22,    #(#roughness, 0.34, #hairShading, 2)),
            #("Hair, blonde",      color 206 164 100, #(#roughness, 0.36, #hairShading, 2)),
            #("Hair, red",         color 140 52 18,   #(#roughness, 0.35, #hairShading, 2)),
            #("Fur, soft grey",    color 120 114 108, #(#roughness, 0.55, #hairShading, 1)))),
        #("Lights", #(
            #("Glow, warm white",  color 0 0 0,       #(#roughness, 1.0, #emissionColor, color 255 214 160, #emissionStrength, 6.0)),
            #("Glow, daylight",    color 0 0 0,       #(#roughness, 1.0, #emissionColor, color 235 243 255, #emissionStrength, 6.0)),
            #("Neon, red",         color 0 0 0,       #(#roughness, 1.0, #emissionColor, color 255 14 10, #emissionStrength, 3.0)),
            #("Neon, blue",        color 0 0 0,       #(#roughness, 1.0, #emissionColor, color 14 50 255, #emissionStrength, 3.0))))
    )

    -- One centimetre in scene units.
    fn oneCm =
    (
        local names = #(#inches, #feet, #miles, #millimeters, #centimeters, #meters, #kilometers)
        local perCm = #(0.393701, 0.0328084, 6.21371e-6, 10.0, 1.0, 0.01, 1.0e-5)
        local k = findItem names units.systemType
        local u = if k > 0 then perCm[k] else 0.393701
        u / (amax units.systemScale 1.0e-9)
    )

    -- The lengths in the list suit an object about 8 cm big.
    fn grObjectSize o = ( local d = o.max - o.min; (amax #(d.x, d.y, d.z, 1.0e-6)) / (8.0 * oneCm()) )

    fn grMaterialNames = for g in lib collect #(g[1], for m in g[2] collect m[1])

    fn grMakeMaterial nm size:1.0 =
    (
        local cls = for k in material.classes where findString (k as string) "PBR" != undefined collect k
        if cls.count == 0 do return undefined
        local r = undefined
        for g in lib do for d in g[2] where d[1] == nm do
        (
            r = cls[1]()
            r.name = "GR " + nm
            r.baseColor = d[2]
            local p = d[3]
            for i = 1 to p.count by 2 do
            (
                local v = p[i + 1]
                if classOf v == String do v = ((substring v 3 -1) as float) * (oneCm()) * size
                setProperty r p[i] v
            )
        )
        r
    )

    rollout GRMaterialsRollout "GPU Render Materials" width:230
    (
        dropdownlist ddGroup "" items:(for g in lib collect g[1]) width:210
        listbox lbMat "" height:10 width:210
        checkbox chFit "Fit to the object's size" checked:true \
            tooltip:"For coloured glass, wax, skin... Off: real centimetres"
        button btSel "To selection" width:102 across:2
        button btEd "To Material Editor" width:102

        fn fill = lbMat.items = for m in lib[ddGroup.selection][2] collect m[1]
        fn make objs =
        (
            local k = 1.0
            if chFit.checked and objs.count > 0 do ( k = 0.0; for o in objs do k += grObjectSize o; k /= objs.count )
            local m = if lbMat.selection > 0 then grMakeMaterial lbMat.selected size:k else undefined
            if m == undefined do messageBox "The GPU PBR Material isn't there: is gpurender.dlr in Max's plugins folder?" title:"GPU Render"
            m
        )
        fn toSelection =
        (
            local objs = for o in selection where superClassOf o == GeometryClass or superClassOf o == shape collect o
            if objs.count == 0 then messageBox "Select one or more objects first." title:"GPU Render"
            else ( local m = make objs; if m != undefined do ( undo "GPU Render material" on (for o in objs do o.material = m); redrawViews() ) )
        )
        fn toEditor = ( local m = make (for o in selection where superClassOf o == GeometryClass collect o); if m != undefined do meditMaterials[activeMeditSlot] = m )

        on GRMaterialsRollout open do fill()
        on ddGroup selected i do ( fill(); lbMat.selection = 1 )
        on btSel pressed do toSelection()
        on btEd pressed do toEditor()
        on lbMat doubleClicked i do ( if selection.count > 0 then toSelection() else toEditor() )
    )
    if GRMaterialsBatch != true do createDialog GRMaterialsRollout
)
