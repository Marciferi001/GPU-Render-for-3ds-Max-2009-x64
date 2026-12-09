-- Volume Light in Scanline (and GPU Render with VLUseGPU = true): a
-- straight down directional beam (radius 100, sharp edge) or a spot,
-- seen side on against black (fov 20, 256 x 128, 1.38 units per pixel at
-- the beam). Each column crosses the beam over 2 sqrt(100^2 - x^2) units.
-- Writes output\vl_<renderer>_<case>.png. VLOnly limits the cases.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"VLProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    local oldR = renderers.current, oldBg = backgroundColor, oldUse = useEnvironmentMap, oldAmb = ambientColor
    backgroundColor = black; useEnvironmentMap = false; ambientColor = black
    local useGpu = VLUseGPU == true
    renderers.current = if useGpu then GPU_Render() else Default_Scanline_Renderer()
    local cam = Targetcamera name:"VLProbeCam" fov:20 pos:[0, -1000, 0] target:(targetObject name:"VLProbeCam.Target" pos:[0, 0, 0])
    -- #(name, light kind, #(light props), #(volume props), occluder)
    local cases = #(
        #("d5",     #direct, #(), #(), false),
        #("d2",     #direct, #(), #(#(#Density, 2.0)), false),
        #("d10",    #direct, #(), #(#(#Density, 10.0)), false),
        #("d20",    #direct, #(), #(#(#Density, 20.0)), false),
        #("d50",    #direct, #(), #(#(#Density, 50.0)), false),
        #("exp",    #direct, #(), #(#(#Exponential, 1), #(#Density, 20.0)), false),
        #("mult2",  #direct, #(#(#multiplier, 2.0)), #(), false),
        #("lcol",   #direct, #(#(#rgb, color 255 128 0)), #(), false),
        #("fcol",   #direct, #(), #(#(#fog_color, color 255 0 0)), false),
        #("maxl50", #direct, #(), #(#(#Density, 50.0), #(#Max_Light, 50.0)), false),
        #("minl20", #direct, #(), #(#(#Min_Light, 20.0)), false),
        #("noise",  #direct, #(), #(#(#Noise_On, 1), #(#Noise_Amount, 0.5)), false),
        #("shadow", #direct, #(#(#castShadows, true)), #(), true),
        #("spot",   #spot,   #(), #(), false),
        #("spotfar",#spot,   #(#(#useFarAtten, true), #(#farAttenStart, 600.0), #(#farAttenEnd, 1400.0)), #(), false),
        #("spotat", #spot,   #(#(#useFarAtten, true), #(#farAttenStart, 600.0), #(#farAttenEnd, 1400.0)), #(#(#Atten__Start, 50.0), #(#Atten__End, 50.0)), false),
        #("omni",   #omni,   #(#(#useFarAtten, true), #(#farAttenStart, 0.0), #(#farAttenEnd, 150.0)), #(), false),
        #("sh2",    #direct, #(#(#castShadows, true)), #(#(#Density, 2.0)), true),
        #("sh2rt",  #direct, #(#(#castShadows, true), #(#shadowGenerator, RaytraceShadow())), #(#(#Density, 2.0)), true),
        #("sh2flt", #direct, #(#(#castShadows, true)), #(#(#Density, 2.0), #(#Filter_Shadows, 2)), true),
        #("nz5",    #direct, #(), #(#(#Density, 2.0), #(#Noise_On, 1), #(#Noise_Amount, 0.5)), false),
        #("nz10",   #direct, #(), #(#(#Density, 2.0), #(#Noise_On, 1), #(#Noise_Amount, 1.0)), false),
        #("nz10u5", #direct, #(), #(#(#Density, 2.0), #(#Noise_On, 1), #(#Noise_Amount, 1.0), #(#Uniformity, 0.5)), false),
        #("minsp",  #spot,   #(), #(#(#Density, 1.0), #(#Min_Light, 20.0)), false),
        #("spotf1", #spot,   #(#(#useFarAtten, true), #(#farAttenStart, 600.0), #(#farAttenEnd, 1400.0)), #(#(#Density, 1.0)), false),
        #("card3",  #direct, #(), #(#(#Density, 2.0)), false),
        #("shsp",   #spot,   #(#(#castShadows, true)), #(#(#Density, 1.0)), true),
        #("shsprt", #spot,   #(#(#castShadows, true), #(#shadowGenerator, RaytraceShadow())), #(#(#Density, 1.0)), true),
        #("spotd1", #spot,   #(#(#attenDecay, 3), #(#DecayRadius, 500.0)), #(#(#Density, 1.0)), false))
    try
    (
        for c in cases where VLOnly == undefined or findItem VLOnly c[1] > 0 do
        (
            -- Shadows must be set when the light is made: Max 2009 ignores
            -- castShadows set afterwards.
            local sh = (for p in c[3] where p[1] == #castShadows collect p[2]).count > 0
            local l = case c[2] of
            (
                #direct: TargetDirectionallight name:"VLProbeLight" pos:[0, 0, 1000] hotspot:100 falloff:100.5 castShadows:sh \
                             target:(targetObject name:"VLProbeLight.Target" pos:[0, 0, 0])
                #spot:   TargetSpot name:"VLProbeLight" pos:[0, 0, 1000] hotspot:8 falloff:8.2 castShadows:sh \
                             target:(targetObject name:"VLProbeLight.Target" pos:[0, 0, 0])
                #omni:   Omnilight name:"VLProbeLight" pos:[0, 0, 0] castShadows:sh
            )
            for p in c[3] where p[1] != #castShadows do setProperty l p[1] p[2]
            local occ = undefined
            if c[5] do occ = box name:"VLProbeOcc" width:400 length:400 height:10 pos:[-200, 0, 40]
            -- VLCard = true: a grey card just behind the beam, to see the shadow on a surface
            local card = undefined
            if VLCard == true or c[1] == "card3" do
            (
                -- a self-illuminated 30% grey card behind the beam
                card = plane name:"VLProbeCard" length:400 width:400 pos:[0, 150, 0]
                rotate card (angleaxis 90 [1, 0, 0])
                card.material = StandardMaterial diffuse:(color 77 77 77) selfIllumAmount:100 specularLevel:0 twoSided:true
            )
            local a = Volume_Light()
            for p in c[4] do setProperty a p[1] p[2]
            appendGizmo a l
            addAtmospheric a
            local img = outDir + "vl_" + (if useGpu then "gpu" else "scan") + "_" + c[1] + ".png"
            if doesFileExist img do deleteFile img
            render camera:cam outputSize:[256, 128] vfb:false outputfile:img
            deleteAtmospheric numAtmospherics
            delete $VLProbeLight*
            if occ != undefined do delete occ
            if card != undefined do delete card
        )
    )
    catch ( format "vlight_fit: %\n" (getCurrentException()) )
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    for s in saved do addAtmospheric s
    delete (for o in objects where matchPattern o.name pattern:"VLProbe*" collect o)
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    renderers.current = oldR; backgroundColor = oldBg; useEnvironmentMap = oldUse; ambientColor = oldAmb
)
