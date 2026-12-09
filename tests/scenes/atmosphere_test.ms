-- GPU Render: Max's Fog atmosphere. Self-contained (ATTest*): a ground,
-- hills (boxes and cones) from near to far, a mirror-like water strip in
-- front, a low sun. Renders each fog with GPU Render and Scanline:
--   atmo_std_gpu.png / _scan.png    standard fog, 0% at 200 to 90% at 4000, exponential
--   atmo_lin_gpu.png / _scan.png    standard fog, linear, background not fogged
--   atmo_layer_gpu.png / _scan.png  layered fog 0 to 60, density 60, falloff top
--   atmo_two_gpu.png / _scan.png    the layered and the standard fog together
--   atmo_vol_gpu.png / _scan.png    Volume Fog filling the scene (noise, uniformity 0.2)
--   atmo_volgiz_gpu.png / _scan.png Volume Fog inside a sphere gizmo over the water
--   atmo_vlight_gpu.png / _scan.png Volume Light on a spot with Shadow Map shadows through the hills
--   atmo_fire_gpu.png / _scan.png   Fire Effect in a sphere gizmo on the water
-- plus a log per GPU render. Restores the scene's atmospherics.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"ATTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    local oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = color 110 150 210; useEnvironmentMap = false
    local gpu = renderers.current
    try
    (
        local g = plane name:"ATTestGround" length:20000 width:20000 pos:[0, 8000, 0]
        g.material = StandardMaterial name:"AT Ground" diffuse:(color 90 120 60)
        local w = plane name:"ATTestWater" length:300 width:2000 pos:[0, 250, 0.5]
        local wm = StandardMaterial name:"AT Water" diffuse:(color 10 20 30)
        wm.reflectionMap = Raytrace(); wm.reflectionMapAmount = 80
        w.material = wm
        local hm = StandardMaterial name:"AT Hill" diffuse:(color 120 110 90)
        seed 7
        for i = 1 to 24 do
        (
            local d = 500.0 * (1.2 ^ i)
            local x = (if mod i 2 == 0 then 1 else -1) * (random 0.15 0.5) * d
            local hgt = (random 0.6 1.2) * d * 0.08
            local o = if mod i 2 == 0 then box name:("ATTestHill" + i as string) length:(hgt * 2) width:(hgt * 3) height:hgt \
                      else cone name:("ATTestHill" + i as string) radius1:(hgt * 1.5) radius2:0 height:hgt
            o.pos = [x, d, 0]
            o.material = hm
        )
        local sun = TargetDirectionallight name:"ATTestSun" pos:[-3000, -2000, 2500] castShadows:true hotspot:20000 falloff:21000 \
                        target:(targetObject name:"ATTestSun.Target" pos:[0, 3000, 0])
        local cam = Targetcamera name:"ATTestCam" fov:55 pos:[0, 0, 30] target:(targetObject name:"ATTestCam.Target" pos:[0, 1000, 20])
        cam.nearrange = 200; cam.farrange = 4000
        fn fogOf props =
        (
            local a = case props[1][1] of (#volume: Volume_Fog(); #vlight: Volume_Light(); #fire: Fire_Effect(); default: Fog())
            if hasProperty a #fog_color do a.fog_color = color 190 200 215
            for p in props where p[1] != #volume and p[1] != #vlight and p[1] != #fire and p[1] != #gizmo do setProperty a p[1] p[2]
            for p in props where p[1] == #gizmo do appendGizmo a p[2]
            a
        )
        local giz = SphereGizmo name:"ATTestGizmo" radius:400 pos:[0, 900, 0]
        local fgiz = SphereGizmo name:"ATTestFireGizmo" radius:80 pos:[150, 400, 60]
        -- shadows set when made: Max 2009 ignores castShadows set afterwards
        local spot = TargetSpot name:"ATTestSpot" pos:[-200, 700, 600] hotspot:15 falloff:18 castShadows:true \
                         target:(targetObject name:"ATTestSpot.Target" pos:[-150, 1100, 0])
        local cases = #(
            #("std",   #(#(#(#Fog_Type, 0), #(#Near, 0.0), #(#Far, 90.0), #(#Exponential, 1)))),
            #("lin",   #(#(#(#Fog_Type, 0), #(#Near, 0.0), #(#Far, 90.0), #(#Fog_Background, 0)))),
            #("layer", #(#(#(#Fog_Type, 1), #(#Top, 60.0), #(#Bottom, 0.0), #(#Density, 60.0), #(#falloff, 0)))),
            #("two",   #(#(#(#Fog_Type, 1), #(#Top, 60.0), #(#Bottom, 0.0), #(#Density, 60.0), #(#falloff, 0)),
                         #(#(#Fog_Type, 0), #(#Near, 0.0), #(#Far, 60.0)))),
            #("vol",    #(#(#(#volume, 1), #(#Density, 0.5), #(#Uniformity, 0.2), #(#size, 200.0), #(#Step_Size, 20.0), #(#Max_Steps, 400)))),
            #("volgiz", #(#(#(#volume, 1), #(#Density, 3.0), #(#Uniformity, 0.3), #(#size, 60.0), #(#Step_Size, 8.0), #(#gizmo, giz)))),
            #("vlight", #(#(#(#vlight, 1), #(#Density, 2.0), #(#gizmo, spot)))),
            #("fire",   #(#(#(#fire, 1), #(#Density, 20.0), #(#gizmo, fgiz)))))
        -- Globals: ATOnly (e.g. #("vol")) runs only some cases; ATKeep = true
        -- leaves the ATTest objects and the last fog in the scene.
        for c in cases where ATOnly == undefined or findItem ATOnly c[1] > 0 do
        (
            spot.on = c[1] == "vlight"
            for p in c[2] do addAtmospheric (fogOf p)
            renderers.current = gpu
            local img = outDir + "atmo_" + c[1] + "_gpu.png"
            if doesFileExist img do deleteFile img
            render camera:cam outputSize:[640, 360] vfb:false outputfile:img
            local dst = outDir + "atmo_" + c[1] + "_log.txt"
            if doesFileExist dst do deleteFile dst
            copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
            renderers.current = Default_Scanline_Renderer()
            img = outDir + "atmo_" + c[1] + "_scan.png"
            if doesFileExist img do deleteFile img
            render camera:cam outputSize:[640, 360] vfb:false outputfile:img
            if ATKeep != true do for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
        )
    )
    catch ( format "atmosphere_test: %\n" (getCurrentException()) )
    if ATKeep != true do
    (
        renderers.current = gpu
        for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
        for a in saved do addAtmospheric a
        backgroundColor = oldBg; useEnvironmentMap = oldUse
        delete (for o in objects where matchPattern o.name pattern:"ATTest*" collect o)
        for l in lightsOn do try (l.on = true) catch ()
        unhide hideList
    )
)
