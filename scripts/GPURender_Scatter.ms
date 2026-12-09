-- GPU Render Scatter: scatters INSTANCES of an object over a surface.
--
-- Max's Scatter compound object merges all copies into one mesh, so every
-- copy costs memory. Instances share one mesh, and GPU Render stores that
-- mesh only once however many copies there are - forests with thousands of
-- trees fit in GPU memory. The instances work in any renderer.
--
-- Run it once (MAXScript > Run Script); it opens a floating panel.
(
    global GRScatterRollout
    try (destroyDialog GRScatterRollout) catch ()

    rollout GRScatterRollout "GPU Render Scatter" width:230
    (
        group "Objects"
        (
            pickbutton pbSource "Pick object to scatter" width:200 autoDisplay:true
            pickbutton pbSurface "Pick surface" width:200 autoDisplay:true
            checkbox cbSelFaces "Only selected faces of the surface" checked:false
        )
        group "Amount"
        (
            spinner spCount "Copies:" range:[1, 100000, 200] type:#integer fieldwidth:60
            spinner spSeed "Seed:" range:[0, 99999, 1] type:#integer fieldwidth:60
        )
        group "Where"
        (
            checkbox cbMinZ "Only above height:" checked:false across:2
            spinner spMinZ "" range:[-1e6, 1e6, 0] type:#worldunits fieldwidth:55 align:#right
            checkbox cbMaxZ "Only below height:" checked:false across:2
            spinner spMaxZ "" range:[-1e6, 1e6, 1000] type:#worldunits fieldwidth:55 align:#right
            spinner spSlope "Max slope (degrees):" range:[0, 90, 90] type:#float fieldwidth:45
        )
        group "Variation"
        (
            spinner spRot "Random rotation (deg):" range:[0, 360, 360] type:#float fieldwidth:45
            spinner spScMin "Scale min (%):" range:[1, 1000, 80] type:#float fieldwidth:45
            spinner spScMax "Scale max (%):" range:[1, 1000, 120] type:#float fieldwidth:45
            spinner spAlign "Align to surface (%):" range:[0, 100, 0] type:#float fieldwidth:45
        )
        button btScatter "Scatter instances" width:200 height:28
        button btClear "Delete this object's scatter" width:200
        label lbInfo "" width:200 height:30

        fn layerName src = "Scatter_" + src.name

        fn clearScatter src =
        (
            local lay = LayerManager.getLayerFromName (layerName src)
            if lay == undefined do return 0
            local nodes
            lay.nodes &nodes
            local n = nodes.count
            delete nodes
            n
        )

        on btClear pressed do
        (
            if pbSource.object == undefined do ( lbInfo.text = "Pick the object first."; return ok )
            local n = clearScatter pbSource.object
            lbInfo.text = "Deleted " + n as string + " instances."
        )

        on btScatter pressed do
        (
            local src = pbSource.object
            local surf = pbSurface.object
            if src == undefined or surf == undefined do ( lbInfo.text = "Pick the object and the surface."; return ok )
            if src == surf do ( lbInfo.text = "Object and surface must differ."; return ok )

            local m = snapshotAsMesh surf     -- world space
            local nf = m.numfaces
            local faces = #{1..nf}
            if cbSelFaces.checked do
            (
                local sel = #{}
                try ( sel = getFaceSelection surf.mesh ) catch ()
                if sel.numberSet == 0 do try ( sel = polyOp.getFaceSelection surf ) catch ()
                if sel.numberSet == 0 then ( lbInfo.text = "No faces selected on the surface."; delete m; return ok )
                else faces = sel * #{1..nf}
            )

            -- Faces that pass the height and slope tests, weighted by area.
            local cosMax = cos spSlope.value
            local list = #(), cum = #(), total = 0.0
            for f in faces do
            (
                local n = getFaceNormal m f
                if n.z < cosMax - 1e-4 do continue
                local c = meshop.getFaceCenter m f
                if cbMinZ.checked and c.z < spMinZ.value do continue
                if cbMaxZ.checked and c.z > spMaxZ.value do continue
                local a = meshop.getFaceArea m #{f}
                if a <= 0 do continue
                total += a
                append list f
                append cum total
            )
            if list.count == 0 do ( lbInfo.text = "No faces pass the height/slope limits."; delete m; return ok )

            clearScatter src
            local lay = LayerManager.getLayerFromName (layerName src)
            if lay == undefined do lay = LayerManager.newLayerFromName (layerName src)
            seed spSeed.value
            local made = 0
            local srcRot = src.rotation, srcScale = src.scale
            with undo off
            (
                disableSceneRedraw()
                try
                (
                    for i = 1 to spCount.value do
                    (
                        -- Pick a face by area (binary search), then a point in it.
                        local r = random 0.0 total
                        local lo = 1, hi = list.count
                        while lo < hi do ( local mid = (lo + hi) / 2; if cum[mid] < r then lo = mid + 1 else hi = mid )
                        local f = list[lo]
                        local fv = getFace m f
                        local p1 = getVert m fv.x, p2 = getVert m fv.y, p3 = getVert m fv.z
                        local a = random 0.0 1.0, b = random 0.0 1.0
                        if a + b > 1.0 do ( a = 1.0 - a; b = 1.0 - b )
                        local pos = p1 + (p2 - p1) * a + (p3 - p1) * b

                        local inst = instance src
                        inst.name = uniqueName (src.name + "_scatter")
                        lay.addNode inst
                        local sc = (random spScMin.value spScMax.value) / 100.0
                        local tm = matrix3 1
                        -- Tilt towards the surface normal.
                        local k = spAlign.value / 100.0
                        if k > 0 do
                        (
                            local up = normalize ([0, 0, 1] * (1.0 - k) + (getFaceNormal m f) * k)
                            local ax = cross [0, 0, 1] up
                            if length ax > 1e-6 do tm = (angleaxis (acos (dot [0, 0, 1] up)) (normalize ax)) as matrix3
                        )
                        tm = (srcRot as matrix3) * (rotateZMatrix (random 0.0 spRot.value)) * tm
                        tm = (scaleMatrix (srcScale * sc)) * tm
                        tm.row4 = pos
                        inst.transform = tm
                        made += 1
                    )
                )
                catch ( lbInfo.text = "Error: " + (getCurrentException()) )
                enableSceneRedraw()
            )
            delete m
            redrawViews()
            lbInfo.text = "Made " + made as string + " instances on layer\n" + (layerName src) + "."
        )
    )
    createDialog GRScatterRollout
)
