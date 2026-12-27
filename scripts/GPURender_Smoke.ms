-- GPU Render Smoke: smoke and fire from Blender or from Max's particles.
--
-- From Blender: export with scripts\GPURender_Blender_Smoke.py (one .grv file per
-- frame), then "Add volume" here and pick one of the files. A wire box shows
-- where the smoke is: move, turn and scale it like any object.
-- From particles: select a particle system (Particle Flow, Super Spray, PArray,
-- ...) and press "Selected particles become smoke".
-- The settings are kept with the object (Object Properties > User Defined) and
-- saved with the scene. Run it once (MAXScript > Run Script).
(
    global GRSmokeRollout
    try (destroyDialog GRSmokeRollout) catch ()

    rollout GRSmokeRollout "GPU Render Smoke" width:240
    (
        group "Add"
        (
            button btFile "Add volume (.grv files)..." width:210
            checkbox cbSeq "Sequence (one file per frame)" checked:true
            button btPart "Selected particles become smoke" width:210
            button btOff "Selected: no smoke any more" width:210
        )
        group "Look (of the selected objects)"
        (
            spinner spDens "Density:" range:[0, 1000, 1] type:#float fieldwidth:60
            colorpicker cpCol "Smoke colour:" color:(color 204 204 204) fieldwidth:60
            spinner spFwd "Scatter forward:" range:[-0.9, 0.9, 0.3] type:#float fieldwidth:60
            spinner spFire "Fire brightness:" range:[0, 1000, 1] type:#float fieldwidth:60
            spinner spLow "Coolest fire (K):" range:[800, 10000, 1100] type:#float fieldwidth:60
            spinner spHigh "Hottest fire (K):" range:[800, 20000, 2300] type:#float fieldwidth:60
        )
        group "Files"
        (
            spinner spOff "Frame offset:" range:[-100000, 100000, 0] type:#integer fieldwidth:60
        )
        group "Particles"
        (
            spinner spRad "Puff radius:" range:[0.001, 1e6, 10] type:#worldunits fieldwidth:60
            spinner spGrow "Times larger after 1 s:" range:[1, 100, 2] type:#float fieldwidth:60
            spinner spVox "Voxel size (0 = auto):" range:[0, 1e6, 0] type:#worldunits fieldwidth:60
            spinner spFT "Burns for (frames):" range:[0, 100000, 0] type:#float fieldwidth:60
        )
        button btApply "Apply to the selected objects" width:210 height:26
        label lbInfo "" width:210 height:30

        fn isSmoke o = (getUserProp o "gr_volume") != undefined or (getUserProp o "gr_smoke") == 1
        -- (User properties are read with a point as the decimal mark.)
        fn num v = substituteString (v as string) "," "."
        fn setLook o =
        (
            setUserProp o "gr_density" (num spDens.value)
            setUserProp o "gr_color" ("\"" + num (cpCol.color.r / 255.0) + " " + num (cpCol.color.g / 255.0) + " " + num (cpCol.color.b / 255.0) + "\"")
            setUserProp o "gr_forward" (num spFwd.value)
            setUserProp o "gr_fire" (num spFire.value)
            setUserProp o "gr_fire_low" (num spLow.value)
            setUserProp o "gr_fire_high" (num spHigh.value)
            if (getUserProp o "gr_volume") != undefined then setUserProp o "gr_frame_offset" spOff.value
            else
            (
                setUserProp o "gr_radius" (num spRad.value)
                setUserProp o "gr_grow" (num spGrow.value)
                setUserProp o "gr_voxel" (num spVox.value)
                setUserProp o "gr_fire_time" (num spFT.value)
            )
        )
        fn getLook o =
        (
            fn rd o k d = (local v = getUserProp o k; if v == undefined then d else (try (v as float) catch (d)))
            spDens.value = rd o "gr_density" 1; spFwd.value = rd o "gr_forward" 0.3; spFire.value = rd o "gr_fire" 1
            spLow.value = rd o "gr_fire_low" 1100; spHigh.value = rd o "gr_fire_high" 2300
            spOff.value = (rd o "gr_frame_offset" 0) as integer
            spRad.value = rd o "gr_radius" 10; spGrow.value = rd o "gr_grow" 1; spVox.value = rd o "gr_voxel" 0; spFT.value = rd o "gr_fire_time" 0
            local c = getUserProp o "gr_color"
            if c != undefined do
            (
                local p = filterString (c as string) " \""
                if p.count == 3 do cpCol.color = color (255 * (p[1] as float)) (255 * (p[2] as float)) (255 * (p[3] as float))
            )
        )

        -- Size of the smoke in a .grv file, in Max's units: #(lower corner, upper corner).
        fn grvBox path =
        (
            local f = fopen path "rb"
            if f == undefined do return undefined
            local ok = true
            for c in #(71, 82, 86, 49) do if readByte f #unsigned != c do ok = false       -- "GRV1"
            local r = undefined
            if ok do
            (
                for i = 1 to 3 do readLong f
                local v = for i = 1 to 6 collect readFloat f
                local m = units.decodeValue "1m"
                r = #([v[1], v[2], v[3]] * m, [v[4], v[5], v[6]] * m)
            )
            fclose f
            r
        )

        on btFile pressed do
        (
            local p = getOpenFileName caption:"Voxel file" types:"GPU Render voxels (*.grv)|*.grv|"
            if p == undefined do return ok
            local bb = grvBox p
            if bb == undefined do ( lbInfo.text = "Not a GPU Render voxel file."; return ok )
            local pat = p
            if cbSeq.checked do
            (
                -- smoke_0042.grv -> smoke_####.grv
                local base = getFilenameFile p, n = base.count, k = n
                while k > 0 and (findString "0123456789" base[k]) != undefined do k -= 1
                if k < n do
                (
                    local h = ""
                    for i = k + 1 to n do h += "#"
                    local stem = (getFilenamePath p) + (if k > 0 then substring base 1 k else "")
                    pat = stem + h + ".grv"
                    -- The box holds the smoke of every frame (files under 100 bytes are empty frames).
                    for f in getFiles (stem + "*.grv") where getFileSize f > 100 do
                    (
                        local b = grvBox f
                        if b != undefined do for a = 1 to 3 do
                        (
                            bb[1][a] = amin bb[1][a] b[1][a]
                            bb[2][a] = amax bb[2][a] b[2][a]
                        )
                    )
                )
            )
            local s = bb[2] - bb[1]
            undo "Add volume" on
            (
                local o = box name:(uniqueName "Smoke") width:s.x length:s.y height:s.z
                o.renderable = false; o.boxMode = true; o.castShadows = false; o.receiveShadows = false
                o.wirecolor = color 255 160 40
                -- The voxels are measured from the pivot.
                o.pos = [(bb[1].x + bb[2].x) / 2, (bb[1].y + bb[2].y) / 2, bb[1].z]
                o.pivot = [0, 0, 0]
                setUserProp o "gr_volume" ("\"" + pat + "\"")
                setLook o
                select o
            )
            lbInfo.text = o.name + " added."
        )
        on btPart pressed do
        (
            local n = 0
            for o in selection where (superClassOf o == GeometryClass) do ( setUserProp o "gr_smoke" 1; setLook o; n += 1 )
            lbInfo.text = n as string + " object(s) will render as smoke."
        )
        on btOff pressed do
        (
            for o in selection do ( setUserProp o "gr_smoke" 0; if (getUserProp o "gr_volume") != undefined do setUserProp o "gr_volume" "\"\"" )
            lbInfo.text = "Done."
        )
        on btApply pressed do
        (
            local n = 0
            for o in selection where isSmoke o do ( setLook o; n += 1 )
            lbInfo.text = if n == 0 then "Select smoke first." else (n as string + " object(s) changed.")
        )
        on GRSmokeRollout open do
        (
            local o = if selection.count > 0 then selection[1] else undefined
            if o != undefined and isSmoke o do getLook o
        )
    )
    createDialog GRSmokeRollout
)
