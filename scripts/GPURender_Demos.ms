-- GPU Render Demos: four small scenes that show what is new in 3.0.
--
-- Press a button: the scene is built (Max first asks to save yours), GPU Render is
-- set as the renderer, and Render (F9) draws it. Everything in the scenes is made
-- by this script, so look at any object, material or setting to see how it works.
--
--   Materials    car paint with flakes, gold, coloured and frosted glass, wax, velvet,
--                a soap bubble (materials from GPURender_Materials.ms)
--   Campfire     smoke and fire that lights the scene (GPURender_DemoSmoke.grv)
--   Toon         Ink 'n Paint with its ink lines
--   360 degrees  a picture all around the camera, for a 360 viewer
--
-- Keep GPURender_Materials.ms and GPURender_DemoSmoke.grv in the same folder.
-- From a script: global GRDemosBatch = true (no window), then grDemo "Campfire".
(
    global grDemo, GRDemosRollout, GRDemosBatch, GRDemosDir, GRMaterialsBatch, grMakeMaterial, grObjectSize
    try (destroyDialog GRDemosRollout) catch ()

    -- The folder of this script.
    local here = try (getFilenamePath (getSourceFileName())) catch (undefined)
    if GRDemosDir != undefined do here = GRDemosDir
    if here == undefined or not (doesFileExist (here + "GPURender_Materials.ms")) do
        for d in #(getDir #scripts + "\\", getDir #startupScripts + "\\", getDir #userScripts + "\\") do
            if doesFileExist (d + "GPURender_Materials.ms") do here = d

    fn opt n v = GPURender.setOption n v
    fn std c = StandardMaterial diffuse:c specularLevel:0
    fn pbr c rough:0.6 metal:0.0 = GPUPBRMaterial baseColor:c roughness:rough metallic:metal
    fn begin w h =
    (
        resetMaxFile #noPrompt
        renderers.current = GPU_Render()
        renderWidth = w; renderHeight = h
        opt "gi" 1; opt "giBounces" 4; opt "giPaths" 8; opt "antialiasing" 4; opt "denoise" 1; opt "denoiseStrength" 0.6
    )
    -- Shows the camera in the active viewport.
    fn look c = ( viewport.setCamera c; clearSelection(); redrawViews(); c )

    -- A photo studio: a floor that bends up into a wall, two soft lamps.
    fn dMaterials =
    (
        begin 1280 720
        backgroundColor = color 30 33 40
        local sweep = plane name:"Floor" length:500 width:900 lengthsegs:40 widthsegs:1 pos:[0, 50, 0]
        convertToMesh sweep
        for i = 1 to sweep.numverts do
        (
            local v = getVert sweep i, y = v.y - 120
            if y > 0 do
            (
                local a = amin (y / 80.0) 1.5708, r = 80.0
                setVert sweep i [v.x, 120 + r * sin (radToDeg a), r - r * cos (radToDeg a) + (amax (y - r * 1.5708) 0.0) * 2.0]
            )
        )
        update sweep
        for f = 1 to sweep.numfaces do setFaceSmoothGroup sweep f 1
        update sweep
        sweep.material = pbr (color 120 122 128) rough:0.7
        local names = #("Car paint, red metallic", "Gold", "Glass, amber", "Candle wax", "Velvet, red", "Glass, frosted", "Marble, polished")
        for i = 1 to names.count do
        (
            local x = if i <= 4 then -114 + 76 * (i - 1) else -76 + 76 * (i - 5), y = if i <= 4 then 60 else -30
            local o = if i == 1 or i == 4 then teapot radius:21 segs:12 else sphere radius:22 segs:64
            o.pos = [x, y, if classOf o == Teapot then 0 else 22]; o.name = names[i]
            if classOf o == Teapot do rotate o (angleaxis (if i == 1 then 25 else -30) [0, 0, 1])
            o.material = grMakeMaterial names[i] size:(grObjectSize o)
        )
        local b = sphere name:"Soap bubble" radius:15 segs:96 pos:[38, -20, 74]
        b.material = grMakeMaterial "Soap bubble"
        for l in #(#("Key", [-190, -200, 210], 90.0, 13.0, color 255 244 230), #("Fill", [230, -110, 150], 70.0, 3.5, color 214 228 255), #("Back", [40, 150, 270], 60.0, 5.0, color 255 255 255)) do
        (
            local s = plane name:(l[1] + " light") length:l[3] width:l[3] lengthsegs:1 widthsegs:1 pos:l[2]
            s.dir = -(normalize ([0, 0, 20] - l[2]))
            local e = GPUPBRMaterial baseColor:black emissionColor:l[5] emissionStrength:l[4]
            s.material = e
        )
        opt "filmic" 1; opt "bloom" 0.03
        look (targetCamera name:"Camera" fov:33 pos:[-30, -430, 190] target:(targetObject pos:[0, 10, 22]))
    )

    fn dCampfire =
    (
        begin 1280 720
        backgroundColor = color 1 1 3
        seed 5
        local g = plane name:"Ground" length:1600 width:1600 lengthsegs:60 widthsegs:60 material:(pbr (color 74 66 50) rough:0.95)
        addModifier g (noiseModifier scale:60 strength:[0, 0, 7] fractal:true)
        local stone = pbr (color 120 116 110) rough:0.9
        for i = 1 to 11 do
        (
            local a = i * 360.0 / 11, r = random 5.0 7.0
            local s = geosphere name:(uniqueName "Stone") radius:r segs:5 pos:[27 * cos a, 27 * sin a, 3] material:stone
            addModifier s (noiseModifier scale:9 strength:[4, 4, 4] seed:i)
            scale s [1.1, 0.9, 0.75]; rotate s (eulerangles 0 0 (random 0 360))
        )
        local bark = pbr (color 70 46 30) rough:0.9
        for i = 1 to 5 do
        (
            local a = i * 72.0
            local c = cylinder name:(uniqueName "Log") radius:2.6 height:34 sides:14 heightsegs:6 material:bark
            addModifier c (noiseModifier scale:8 strength:[1, 1, 0.5] seed:i)
            c.dir = normalize [-cos a, -sin a, 1.1]; c.pos = [15 * cos a, 15 * sin a, 1]
        )
        for i = 1 to 2 do
        (
            local a = #(35.0, 150.0)[i]
            local c = cylinder name:(uniqueName "Seat") radius:9 height:70 sides:24 heightsegs:10 material:bark
            addModifier c (noiseModifier scale:25 strength:[2, 2, 0] seed:(i + 9))
            c.dir = [-sin a, cos a, 0]; c.pos = [75 * cos a + 35 * sin a, 75 * sin a - 35 * cos a, 8]
        )
        -- Smoke and fire: a box that stands for the file (see GPURender_Smoke.ms).
        local v = box name:"Fire and smoke" width:52 length:42 height:112 pos:[7, 0, -4]
        v.boxMode = true; v.wirecolor = orange
        setUserProp v "gr_volume" ("\"" + here + "GPURender_DemoSmoke.grv\"")
        setUserProp v "gr_density" "1.0"; setUserProp v "gr_fire" "0.6"
        v.renderable = false
        local moon = targetDirectionalLight name:"Moon" pos:[260, 300, 420] target:(targetObject pos:[0, 0, 0]) castShadows:true hotspot:900 falloff:1000 multiplier:0.06 rgb:(color 150 185 255)
        moon.shadowGenerator = raytraceShadow()
        opt "fireLight" 6.0      -- brighter than the flame really is, as on a film set
        opt "filmic" 1; opt "bloom" 0.05; opt "exposure" 3.5
        look (targetCamera name:"Camera" fov:40 pos:[30, -235, 58] target:(targetObject pos:[0, 0, 38]))
    )

    fn dToon =
    (
        begin 1280 720
        backgroundColor = color 176 222 240
        opt "gi" 0; opt "denoise" 0; opt "antialiasing" 6
        fn inkMtl c lv:3 spec:false = ( local m = InkNPaint(); m.paint_color = c; m.paint_levels = lv; m.spec_on = spec; m.min_ink_width = 5.0; m.shade_amt = 68.0; m )
        plane name:"Meadow" length:3000 width:3000 lengthsegs:1 widthsegs:1 material:(inkMtl (color 140 200 90) lv:2)
        for i = 1 to 3 do ( local h = sphere name:(uniqueName "Hill") radius:#(260, 340, 220)[i] segs:80 pos:[#(-420, 60, 480)[i], #(620, 820, 560)[i], -110] material:(inkMtl (color 118 180 84) lv:2) )
        -- a small house
        local wall = inkMtl (color 250 226 170), roof = inkMtl (color 214 84 62), wood = inkMtl (color 150 98 60), glass = inkMtl (color 120 180 220) spec:true
        box name:"House" width:90 length:70 height:55 pos:[-70, 60, 0] material:wall
        local r = prism name:"Roof" side1Length:104 side2Length:62 side3Length:62 height:86 material:roof
        rotate r (angleaxis 90 [1, 0, 0]); r.pos += [-70, 60, 55 + 1] - [(r.min.x + r.max.x) / 2, (r.min.y + r.max.y) / 2, r.min.z]
        box name:"Door" width:20 length:4 height:34 pos:[-70, 24, 0] material:wood
        for x in #(-98, -42) do box name:(uniqueName "Window") width:17 length:4 height:17 pos:[x, 24, 20] material:glass
        box name:"Chimney" width:12 length:12 height:30 pos:[-45, 72, 68] material:wood
        -- trees
        for q in #([30, 90, 1.2], [95, 130, 1.5], [150, 70, 1.0], [-170, 130, 1.3]) do
        (
            cylinder name:(uniqueName "Trunk") radius:(5 * q.z) height:(34 * q.z) sides:20 pos:[q.x, q.y, 0] material:wood
            for k = 0 to 2 do sphere name:(uniqueName "Leaves") radius:((26 - 5 * k) * q.z) segs:40 pos:[q.x + #(0, 9, -5)[k + 1] * q.z, q.y - 3 * k, (46 + 17 * k) * q.z] material:(inkMtl (color 88 168 78))
        )
        -- a little robot
        local tin = inkMtl (color 236 190 60) lv:4 spec:true, dark = inkMtl (color 70 78 96) lv:3 spec:true, eye = inkMtl (color 255 255 255)
        local rob = [58, -45, 0]
        chamferBox name:"Body" width:34 length:26 height:36 fillet:6 filletsegs:4 pos:(rob + [0, 0, 16]) material:tin
        chamferBox name:"Head" width:30 length:24 height:22 fillet:6 filletsegs:4 pos:(rob + [0, 0, 57]) material:tin
        cylinder name:"Neck" radius:6 height:8 sides:24 pos:(rob + [0, 0, 50]) material:dark
        for s in #(-1, 1) do
        (
            sphere name:(uniqueName "Eye") radius:4.5 segs:32 pos:(rob + [7 * s, -12, 69]) material:eye
            sphere name:(uniqueName "Pupil") radius:2 segs:24 pos:(rob + [6.5 * s, -16, 69]) material:dark
            cylinder name:(uniqueName "Leg") radius:5 height:18 sides:24 pos:(rob + [9 * s, 0, 0]) material:dark
            local a = capsule name:(uniqueName "Arm") radius:4.5 height:36 sides:24 heightsegs:4 material:dark
            a.dir = normalize [s, -0.2, if s > 0 then 0.9 else -0.9]; a.pos = rob + [17 * s, 0, 44]
        )
        cylinder name:"Antenna" radius:1 height:14 sides:12 pos:(rob + [0, 0, 78]) material:dark
        sphere name:"Lamp" radius:4 segs:32 pos:(rob + [0, 0, 94]) material:(inkMtl (color 230 70 60) lv:3 spec:true)
        local sun = targetDirectionalLight name:"Sun" pos:[-300, -400, 420] target:(targetObject pos:[0, 0, 0]) castShadows:true hotspot:900 falloff:1000 multiplier:1.3
        sun.shadowGenerator = raytraceShadow()
        look (targetCamera name:"Camera" fov:46 pos:[25, -345, 90] target:(targetObject pos:[-2, 0, 56]))
    )

    fn dPano =
    (
        begin 2048 1024
        backgroundColor = color 190 215 245
        local wall = pbr (color 226 222 214) rough:0.9, floorM = pbr (color 134 92 58) rough:0.35
        local t = tiles()
        t.Brick_Color = color 142 98 62; t.Mortar_Color = color 70 46 30; t.Tile_Type = 1
        t.coords.U_Tiling = 4; t.coords.V_Tiling = 4
        floorM.baseColorMap = t
        box name:"Floor" width:400 length:300 height:4 pos:[0, 0, -4] material:floorM mapcoords:true
        box name:"Ceiling" width:400 length:300 height:4 pos:[0, 0, 140] material:wall
        box name:"Left wall" width:4 length:300 height:140 pos:[-202, 0, 0] material:wall
        box name:"Right wall" width:4 length:300 height:140 pos:[202, 0, 0] material:wall
        box name:"Back wall" width:400 length:4 height:140 pos:[0, -152, 0] material:(pbr (color 90 118 128) rough:0.9)
        -- the front wall has three windows
        for q in #([-172, 56], [-68, 32], [68, 32], [172, 56]) do box name:(uniqueName "Pier") width:q.y length:4 height:140 pos:[q.x, 152, 0] material:wall
        box name:"Sill" width:400 length:4 height:30 pos:[0, 152, 0] material:wall
        box name:"Lintel" width:400 length:4 height:25 pos:[0, 152, 115] material:wall
        local sun = targetDirectionalLight name:"Sun" pos:[180, 520, 420] target:(targetObject pos:[-20, 0, 0]) castShadows:true hotspot:400 falloff:420 multiplier:3.0 rgb:(color 255 238 210)
        sun.shadowGenerator = raytraceShadow()
        local things = #(#("Porcelain", 1, [-120, 70]), #("Car paint, dark blue", 1, [-130, -80]), #("Copper", 2, [0, 90]), #("Glass, bottle green", 2, [125, 80]), #("Candle wax", 1, [130, -85]), #("Chrome", 2, [0, -95]))
        for q in things do
        (
            box name:(uniqueName "Stand") width:44 length:44 height:42 pos:[q[3].x, q[3].y, 0] material:(pbr (color 238 236 232) rough:0.8)
            local o = if q[2] == 1 then teapot radius:15 segs:10 else sphere radius:16 segs:64
            o.pos = [q[3].x, q[3].y, if q[2] == 1 then 42 else 58]; o.name = q[1]
            o.material = grMakeMaterial q[1] size:(grObjectSize o)
        )
        opt "panorama" 1; opt "filmic" 1; opt "exposure" 1.8; opt "giBounces" 6
        look (targetCamera name:"Camera in the middle" fov:75 pos:[0, 0, 70] target:(targetObject pos:[0, 100, 70]))
    )

    -- Builds a demo; false: something is missing.
    fn grDemo nm =
    (
        if here == undefined or not (doesFileExist (here + "GPURender_Materials.ms")) then
        ( messageBox "GPURender_Materials.ms isn't in the folder of this script." title:"GPU Render"; false )
        else if (for c in RendererClass.classes where c as string == "GPU_Render" collect c).count == 0 then
        ( messageBox "GPU Render isn't installed: is gpurender.dlr in Max's plugins folder?" title:"GPU Render"; false )
        else
        (
            GRMaterialsBatch = true
            fileIn (here + "GPURender_Materials.ms")
            GRMaterialsBatch = false
            if nm == "Materials" do dMaterials()
            if nm == "Campfire" do dCampfire()
            if nm == "Toon" do dToon()
            if nm == "360 degrees" do dPano()
            true
        )
    )

    rollout GRDemosRollout "GPU Render Demos" width:200
    (
        label la "Builds a new scene. Then press F9."
        button b1 "Materials" width:180
        button b2 "Campfire" width:180
        button b3 "Toon" width:180
        button b4 "360 degrees" width:180
        fn start nm = if checkForSave() do grDemo nm
        on b1 pressed do start "Materials"
        on b2 pressed do start "Campfire"
        on b3 pressed do start "Toon"
        on b4 pressed do start "360 degrees"
    )
    if GRDemosBatch != true do createDialog GRDemosRollout
)
