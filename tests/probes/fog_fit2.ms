-- Layered Fog profile in Scanline: a camera at height 300 looks 45 degrees
-- down at a self-illuminated white or black floor card at a range of
-- heights, so the centre pixel's transmittance is the fog integrated from
-- the top of the layer down to the card (Max's layered fog counts the
-- level distance; straight-down and level rays get none). Plus a pitched camera inside a layer
-- (depth or level distance?). Writes output\fog_fit2.txt (centre pixel).
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"FFProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    -- Set the global FFUseGPU = true to measure GPU Render instead (output
    -- fog_fit2_gpu.txt): the same numbers should come out.
    local oldR = renderers.current
    local useGpu = FFUseGPU == true
    if not useGpu do renderers.current = Default_Scanline_Renderer()
    local oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = black; useEnvironmentMap = false
    local mWhite = StandardMaterial name:"FF White" diffuse:black useSelfIllumColor:true selfIllumColor:white specularLevel:0 twoSided:true
    local mBlack = StandardMaterial name:"FF Black" diffuse:black specularLevel:0 twoSided:true
    local f = createFile (outDir + (if useGpu then "fog_fit2_gpu.txt" else "fog_fit2.txt"))
    fn mk props =
    (
        local a = Fog()
        a.fog_color = color 200 210 230
        a.Fog_Type = 1
        for p in props do setProperty a p[1] p[2]
        a
    )
    fn centre cam =
    (
        local bm = render camera:cam outputSize:[33, 33] vfb:false outputHDRbitmap:true
        local c = (getPixels bm [16, 16] 1)[1]
        close bm
        c.r / 255.0
    )
    local cases = #(
        #("none100", #(#(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 2))),
        #("top100",  #(#(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 0))),
        #("bot100",  #(#(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 1))),
        #("none200", #(#(#Top, 200.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 2))),
        #("top200",  #(#(#Top, 200.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 0))),
        #("none_d20",#(#(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 20.0), #(#falloff, 2))),
        #("top_off", #(#(#Top, 150.0), #(#Bottom, 50.0), #(#Density, 50.0), #(#falloff, 0))))
    local cam = Targetcamera name:"FFProbeCam" fov:30 pos:[0, 0, 300] target:(targetObject name:"FFProbeCam.Target" pos:[0, 300, 0])
    cam.nearrange = 100; cam.farrange = 1000
    for cs in cases do
    (
        addAtmospheric (mk cs[2])
        for zc = -20 to 220 by 5 do
        (
            local s = cs[1] + " z " + (zc as string)
            for m in #(mWhite, mBlack) do
            (
                local p = plane name:"FFProbeCard" length:4000 width:4000 pos:[0, 0, zc]
                p.material = m
                s += " " + ((centre cam) as string)
                delete p
            )
            format "%\n" s to:f
        )
        deleteAtmospheric 1
    )
    delete cam
    -- Pitched camera inside a uniform layer: card perpendicular to the view at depth 40.
    addAtmospheric (mk #(#(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 2)))
    for pitch in #(0, 20, 40) do
    (
        local dir = [0, cos pitch, -(sin pitch)]
        local c2 = Targetcamera name:"FFProbeCam2" fov:30 pos:[0, 0, 50] target:(targetObject name:"FFProbeCam2.Target" pos:([0, 0, 50] + dir * 100))
        c2.nearrange = 100; c2.farrange = 1000
        local s = "pitch " + (pitch as string)
        for m in #(mWhite, mBlack) do
        (
            local p = plane name:"FFProbeCard" length:200 width:200
            p.dir = -dir
            p.pos = [0, 0, 50] + dir * 40
            p.material = m
            s += " " + ((centre c2) as string)
            delete p
        )
        format "%\n" s to:f
        delete c2
    )
    deleteAtmospheric 1
    close f
    delete (for o in objects where matchPattern o.name pattern:"FFProbe*" collect o)
    for a in saved do addAtmospheric a
    renderers.current = oldR
    backgroundColor = oldBg; useEnvironmentMap = oldUse
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
)
