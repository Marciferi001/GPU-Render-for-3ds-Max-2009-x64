-- Fire Effect in Scanline (and GPU Render with FIUseGPU = true): a fire
-- in a sphere gizmo (radius 100) or a box gizmo, seen side on against
-- black (fov 30, 256 x 256). Writes output\fire_<renderer>_<case>.png.
-- FIOnly limits the cases.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"FIProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    local oldR = renderers.current, oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = black; useEnvironmentMap = false
    local useGpu = FIUseGPU == true
    renderers.current = if useGpu then GPU_Render() else Default_Scanline_Renderer()
    local cam = Targetcamera name:"FIProbeCam" fov:30 pos:[0, -500, 0] target:(targetObject name:"FIProbeCam.Target" pos:[0, 0, 0])
    -- #(name, gizmo kind, #(fire props))
    local cases = #(
        #("def",     #sphere, #()),
        #("fball",   #sphere, #(#(#Flame_Type, 1))),
        #("dens60",  #sphere, #(#(#Density, 60.0))),
        #("dens5",   #sphere, #(#(#Density, 5.0))),
        #("reg1",    #sphere, #(#(#Regularity, 1.0))),
        #("reg0",    #sphere, #(#(#Regularity, 0.0))),
        #("size15",  #sphere, #(#(#Flame_Size, 15.0))),
        #("size60",  #sphere, #(#(#Flame_Size, 60.0))),
        #("str3",    #sphere, #(#(#Stretch, 3.0))),
        #("det10",   #sphere, #(#(#Flame_Detail, 10.0))),
        #("cols",    #sphere, #(#(#Inner_Color, color 0 255 0), #(#Outer_Color, color 0 0 255))),
        #("phase50", #sphere, #(#(#phase, 50.0))),
        #("smoke",   #sphere, #(#(#Explosion, 1), #(#Smoke, 1), #(#phase, 250.0))),
        #("box",     #box,    #()),
        #("card",    #sphere, #(#(#Density, 5.0))),
        #("cyl",     #cyl,    #()))
    try
    (
        for c in cases where FIOnly == undefined or findItem FIOnly c[1] > 0 do
        (
            local g = case c[2] of
            (
                #box: BoxGizmo name:"FIProbeGizmo" width:200 length:200 height:200 pos:[0, 0, -100]
                #cyl: CylGizmo name:"FIProbeGizmo" radius:100 height:200 pos:[0, 0, -100]
                default: SphereGizmo name:"FIProbeGizmo" radius:100 pos:[0, 0, 0]
            )
            local a = Fire_Effect()
            for p in c[3] do setProperty a p[1] p[2]
            appendGizmo a g
            -- "card": a self-illuminated 30% grey card behind the fire
            local card = undefined
            if c[1] == "card" do
            (
                card = plane name:"FIProbeCard" length:400 width:400 pos:[0, 150, 0]
                rotate card (angleaxis 90 [1, 0, 0])
                card.material = StandardMaterial diffuse:(color 77 77 77) selfIllumAmount:100 specularLevel:0 twoSided:true
            )
            addAtmospheric a
            local img = outDir + "fire_" + (if useGpu then "gpu" else "scan") + "_" + c[1] + ".png"
            if doesFileExist img do deleteFile img
            render camera:cam outputSize:[256, 256] vfb:false outputfile:img
            deleteAtmospheric numAtmospherics
            delete g
            if card != undefined do delete card
        )
    )
    catch ( format "fire_fit: %\n" (getCurrentException()) )
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    for s in saved do addAtmospheric s
    delete (for o in objects where matchPattern o.name pattern:"FIProbe*" collect o)
    unhide hideList
    renderers.current = oldR; backgroundColor = oldBg; useEnvironmentMap = oldUse
)
