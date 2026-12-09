-- GPU Render Material Converter: turns Standard materials into GPU PBR
-- Materials, on the selected objects or in the whole scene.
--
-- Multi/Sub-Object materials are converted inside; a material shared by
-- several objects becomes one shared PBR material. Other material types
-- are left as they are. Undo (Ctrl+Z) brings the old materials back.
--
-- How a Standard material maps (an approximation: Standard and PBR shade
-- differently, so check the result):
--   Diffuse colour / map        -> Base Color / map
--   Glossiness, Specular Level  -> Roughness (no specular: fully rough)
--   Metal shader                -> Metallic 1
--   Raytrace / Reflect-Refract / Flat Mirror reflection -> Metallic by its
--                                  amount, specular colour as the metal's
--                                  colour, roughness at most 0.15
--   Raytrace refraction         -> Transmission by its amount, IOR, a
--                                  clear base and roughness at most 0.05
--   Opacity / map               -> Opacity / map
--   Self-Illumination           -> Emission (colour, or diffuse x amount)
--   Normal Bump                 -> Normal Map (plain bump maps are not
--                                  carried over: the PBR material has no
--                                  bump slot; they are listed)
--   Translucent Shader          -> Translucency and its colour
--
-- Run it once (MAXScript > Run Script); it opens a floating panel.
(
    global GRConvertRollout, GRConvertObjects, GRConvertNoDialog
    try (destroyDialog GRConvertRollout) catch ()

    -- The GPU PBR Material's class, looked up by name.
    fn grPbrClass =
    (
        local c = for k in material.classes where findString (k as string) "PBR" != undefined collect k
        if c.count > 0 then c[1] else undefined
    )

    fn grUseMap mm enabled = (if enabled and mm != undefined then mm else undefined)

    fn grIsRayMap m = m != undefined and (classOf m == Raytrace or classOf m == Reflect_Refract or classOf m == flatMirror)

    fn grStdToPbr m pbrClass notes =
    (
        local p = pbrClass()
        p.name = m.name
        p.baseColor = m.diffuse
        local dm = grUseMap m.diffuseMap m.diffuseMapEnable
        if dm != undefined do p.baseColorMap = dm
        -- Roughness from glossiness; no specular highlight = fully rough.
        local rough = if m.specularLevel < 1.0 then 1.0 else (1.0 - m.glossiness / 100.0)
        rough = amax 0.05 (amin 1.0 rough)
        local metal = if m.shaderByName == "Metal" then 1.0 else 0.0
        local rm = grUseMap m.reflectionMap m.reflectionMapEnable
        if grIsRayMap rm and m.reflectionMapAmount > 0 do
        (
            -- Standard's ray-traced reflection is tinted by the specular
            -- colour: that becomes the metal's colour.
            local a = m.reflectionMapAmount / 100.0
            metal = amax metal a
            rough = amin rough 0.15
            p.baseColor = m.diffuse * (1.0 - a) + m.specular * a
        )
        p.metallic = metal
        p.roughness = rough
        local tm = grUseMap m.refractionMap m.refractionMapEnable
        if grIsRayMap tm and m.refractionMapAmount > 0 do
        (
            -- Glass: clear (the base colour tints what shows through) and smooth.
            p.transmission = m.refractionMapAmount / 100.0
            p.ior = m.ior
            p.baseColor = white
            p.roughness = amin p.roughness 0.05
            rough = amin rough 0.05
        )
        p.opacity = m.opacity / 100.0
        local om = grUseMap m.opacityMap m.opacityMapEnable
        if om != undefined do p.opacityMap = om
        if m.useSelfIllumColor then p.emissionColor = m.selfIllumColor
        else if m.selfIllumAmount > 0 do p.emissionColor = m.diffuse * (m.selfIllumAmount / 100.0)
        local sm = grUseMap m.selfIllumMap m.selfIllumMapEnable
        if sm != undefined do p.emissionMap = sm
        local bm = grUseMap m.bumpMap m.bumpMapEnable
        if bm != undefined do
        (
            if classOf bm == Normal_Bump and bm.normal_map != undefined then
            (
                p.normalMap = bm.normal_map
                p.normalStrength = m.bumpMapAmount / 100.0
            )
            else append notes (m.name + ": bump map not carried over (the PBR material takes normal maps only)")
        )
        if m.shaderByName == "Translucent Shader" do
        (
            try ( p.translucency = 1.0; p.translucencyColor = m.translucentColor ) catch ()
        )
        p
    )

    -- Converts m (and the materials inside a Multi/Sub-Object); 'done'
    -- pairs originals with their conversions so shared materials stay shared.
    fn grConvert m pbrClass doneFrom doneTo notes =
    (
        if m == undefined do return undefined
        local i = findItem doneFrom m
        if i > 0 do return doneTo[i]
        local r = m
        if classOf m == Standardmaterial then r = grStdToPbr m pbrClass notes
        else if classOf m == Multimaterial then
        (
            for k = 1 to m.materialList.count do
                m.materialList[k] = grConvert m.materialList[k] pbrClass doneFrom doneTo notes
        )
        else if classOf m != pbrClass do append notes (m.name + ": " + (classOf m as string) + " left as it is")
        append doneFrom m
        append doneTo r
        r
    )

    -- Also callable from scripts: GRConvertObjects objs quiet:true returns
    -- #(materials converted, notes).
    fn grConvertObjects objs quiet:false =
    (
        local pbrClass = grPbrClass()
        if pbrClass == undefined do
        (
            if not quiet do messageBox "The GPU PBR Material plugin is not loaded." title:"GPU Render"
            return #(0, #("GPU PBR Material plugin not loaded"))
        )
        local doneFrom = #(), doneTo = #(), notes = #()
        local n = 0
        undo "Convert to GPU PBR" on
        (
            for o in objs where o.material != undefined do
            (
                local before = o.material
                o.material = grConvert o.material pbrClass doneFrom doneTo notes
                if o.material != before or classOf before == Multimaterial do n += 1
            )
        )
        local conv = 0
        for k = 1 to doneFrom.count where doneFrom[k] != doneTo[k] do conv += 1
        local msg = (conv as string) + " material(s) converted on " + (n as string) + " object(s)."
        if notes.count > 0 do
        (
            msg += "\n\nNot carried over:"
            for k = 1 to (amin notes.count 15) do msg += "\n  " + notes[k]
            if notes.count > 15 do msg += "\n  ... and " + (notes.count - 15) as string + " more (see the Listener)"
            for t in notes do format "GPU Render converter: %\n" t
        )
        if not quiet do messageBox msg title:"GPU Render"
        #(conv, notes)
    )
    GRConvertObjects = grConvertObjects

    rollout GRConvertRollout "GPU Render Material Converter" width:230
    (
        label lbInfo "Standard materials -> GPU PBR Material" align:#left
        button btSel "Convert selected objects" width:200
        button btAll "Convert whole scene" width:200
        label lbUndo "Undo (Ctrl+Z) restores the old ones." align:#left
        on btSel pressed do
        (
            if selection.count == 0 then messageBox "Select some objects first." title:"GPU Render"
            else grConvertObjects (selection as array)
        )
        on btAll pressed do grConvertObjects (geometry as array)
    )
    if GRConvertNoDialog != true do createDialog GRConvertRollout
)
