-- Atmospheres row of the bug hunt, against Scanline: Fog, Layered Fog, Volume Fog, Volume Light and
-- Fire alone and together, camera inside a gizmo, Volume Fog without a gizmo, many fogs. output\atmo_last.txt
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local lg = createFile (GR_TESTS + @"output\atmo_last.txt")
    local li
    fn vf giz = ( local v = Volume_Fog(); addAtmospheric v; if giz != undefined do appendGizmo v giz; v.Density = 25; v.Step_Size = 4.0; v.Noise_Type = 1; v.size = 25; v.fog_color = (color 220 220 230); v )
    fn bx p l w h = BoxGizmo length:l width:w height:h pos:p
    fn stdf = ( local f = Fog(); addAtmospheric f; f.fog_color = (color 150 170 200); try (f.near = 0; f.far = 60) catch (); f )
    for q in #("fog", "layered", "vfog", "vlight", "fire", "all", "inside", "nogizmo", "many", "vfog_expo") do
    (
        for r in #("scan", "gpu") do try
        (
            resetMaxFile #noPrompt; backgroundColor = color 40 60 90
            plane length:600 width:600 material:(StandardMaterial diffuse:(color 160 150 140) specularLevel:0)
            sphere radius:25 segs:32 pos:[-45, 0, 25] material:(StandardMaterial diffuse:(color 190 60 50) specularLevel:0)
            box length:40 width:40 height:50 pos:[45, 0, 0] material:(StandardMaterial diffuse:(color 60 110 190) specularLevel:0)
            li = freeSpot pos:[-120, -100, 180] hotspot:30 falloff:40; li.dir = normalize [-120, -100, 160]; li.castShadows = true; li.shadowGenerator = raytraceShadow()
            omniLight pos:[150, -200, 200] multiplier:0.5
            local cam = targetCamera pos:[0, -260, 90] fov:45 target:(targetObject pos:[0, 0, 25])
            cam.nearrange = 0; cam.farrange = 600
            if q == "fog" or q == "all" do stdf()
            if q == "layered" do ( local f = stdf(); f.Fog_Type = 1; try (f.top = 40; f.bottom = 0; f.density = 30) catch () )
            if q == "vfog" or q == "all" do vf (bx [0, -40, 0] 80 200 50)
            if q == "vfog_expo" do ( local v = vf (bx [0, -40, 0] 80 200 50); v.Exponential = 1 )
            if q == "vlight" or q == "all" do ( local v = Volume_Light(); addAtmospheric v; appendGizmo v li; v.density = 3 )
            if q == "fire" or q == "all" do ( local g = SphereGizmo radius:30 pos:[0, 40, 40], f = Fire_Effect(); addAtmospheric f; appendGizmo f g )
            if q == "inside" do ( local v = vf (bx [0, -260, 0] 200 300 200); v.Density = 6 )
            if q == "nogizmo" do ( local v = vf undefined; v.Density = 3; v.Step_Size = 5.0; v.Max_Steps = 80 )
            if q == "many" do for i = 1 to 20 do ( local v = vf (bx [-150 + 15 * i, -60, 0] 20 12 40); v.Density = 40 )
            renderers.current = if r == "scan" then Default_Scanline_Renderer() else GPU_Render()
            if r == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0; GPURender.setOption "antialiasing" 3 )
            local p = GR_TESTS + @"output\bh\at_" + q + "_" + r + ".png", t0 = timeStamp()
            if doesFileExist p do deleteFile p
            close (render camera:cam outputSize:[320, 240] vfb:false quiet:true outputfile:p)
            format "% % % s\n" q r ((timeStamp() - t0) / 1000.0) to:lg; flush lg
        ) catch (format "% %: %\n" q r (getCurrentException()) to:lg)
    )
    resetMaxFile #noPrompt; format "done\n" to:lg; close lg
    format "atmo_last: done\n"
)
