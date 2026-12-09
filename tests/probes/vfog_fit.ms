-- Measures Max's Volume Fog (no gizmo: the whole scene) in Scanline, as
-- fog_fit.ms does for Fog: white and black self-illuminated cards at a
-- range of distances in front of a level camera; centre row and column.
-- Writes output\vfog_fit.txt (or vfog_fit_gpu.txt with FFUseGPU = true).
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"FFProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    local oldR = renderers.current
    local useGpu = FFUseGPU == true
    if not useGpu do renderers.current = Default_Scanline_Renderer()
    local oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = black; useEnvironmentMap = false
    local mWhite = StandardMaterial name:"FF White" diffuse:black useSelfIllumColor:true selfIllumColor:white specularLevel:0 twoSided:true
    local mBlack = StandardMaterial name:"FF Black" diffuse:black specularLevel:0 twoSided:true
    local f = createFile (outDir + (if useGpu then "vfog_fit_gpu.txt" else "vfog_fit.txt"))
    fn mk props =
    (
        local a = Volume_Fog()
        a.fog_color = color 200 210 230
        for p in props do setProperty a p[1] p[2]
        a
    )
    fn rowcol bm =
    (
        local s = ""
        local row = getPixels bm [0, 32] 65
        for c in row do s += (c.r as string) + "," + (c.g as string) + "," + (c.b as string) + " "
        s += "| "
        for y = 0 to 64 do ( local c = (getPixels bm [32, y] 1)[1]; s += (c.r as string) + "," + (c.g as string) + "," + (c.b as string) + " " )
        s
    )
    local cases = #(
        #("u_d1",    #(#(#Density, 1.0), #(#Uniformity, 1.0))),
        #("u_d5",    #(#(#Density, 5.0), #(#Uniformity, 1.0))),
        #("u_d5s20", #(#(#Density, 5.0), #(#Uniformity, 1.0), #(#Step_Size, 20.0))),
        #("u_d5m10", #(#(#Density, 5.0), #(#Uniformity, 1.0), #(#Max_Steps, 10))),
        #("u_d5exp", #(#(#Density, 5.0), #(#Uniformity, 1.0), #(#Exponential, 1))),
        #("u_d5u0",  #(#(#Density, 5.0), #(#Uniformity, 0.0))),
        #("u_d5um5", #(#(#Density, 5.0), #(#Uniformity, -0.5))),
        #("n_d5",    #(#(#Density, 5.0))),
        #("n_d5frac",#(#(#Density, 5.0), #(#Noise_Type, 1))),
        #("n_d5turb",#(#(#Density, 5.0), #(#Noise_Type, 2))))
    local dists = #(2, 5, 10, 20, 40, 60, 80, 100, 150, 200, 300, 400, 600, 1000)
    local cam = Targetcamera name:"FFProbeCam" fov:60 pos:[0, 0, 0] target:(targetObject name:"FFProbeCam.Target" pos:[0, 1000, 0])
    cam.nearrange = 100; cam.farrange = 1000
    for cs in cases do
    (
        addAtmospheric (mk cs[2])
        for d in dists do
            for m in #(mWhite, mBlack) do
            (
                local p = plane name:"FFProbeCard" length:(4.0 * d) width:(4.0 * d) pos:[0, d, 0]
                rotate p (angleaxis 90 [1, 0, 0])
                p.material = m
                local bm = render camera:cam outputSize:[65, 65] vfb:false outputHDRbitmap:true
                format "% h 0 d % % %\n" cs[1] d (if m == mWhite then "W" else "B") (rowcol bm) to:f
                close bm
                delete p
            )
        local bm = render camera:cam outputSize:[65, 65] vfb:false outputHDRbitmap:true
        format "% h 0 d bg - %\n" cs[1] (rowcol bm) to:f
        close bm
        deleteAtmospheric 1
    )
    close f
    delete (for o in objects where matchPattern o.name pattern:"FFProbe*" collect o)
    for a in saved do addAtmospheric a
    renderers.current = oldR
    backgroundColor = oldBg; useEnvironmentMap = oldUse
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
)
