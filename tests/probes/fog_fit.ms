-- Measures Max's Fog in Scanline: a self-illuminated white or black card
-- facing a level camera (fov 60, 65 x 65, Environment Ranges 100 / 1000)
-- at a range of distances, and a frame with no card (background). Writes
-- output\fog_fit.txt: per render the centre row and centre column (float
-- RGB), so the fog's transmittance and colour can be fitted per pixel.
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
    -- fog_fit_gpu.txt): the same numbers should come out.
    local oldR = renderers.current
    local useGpu = FFUseGPU == true
    if not useGpu do renderers.current = Default_Scanline_Renderer()
    local oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = black; useEnvironmentMap = false
    local mWhite = StandardMaterial name:"FF White" diffuse:black useSelfIllumColor:true selfIllumColor:white specularLevel:0 twoSided:true
    local mBlack = StandardMaterial name:"FF Black" diffuse:black specularLevel:0 twoSided:true
    local f = createFile (outDir + (if useGpu then "fog_fit_gpu.txt" else "fog_fit.txt"))
    fn mk props =
    (
        local a = Fog()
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
        #("std_lin",  #(#(#Fog_Type, 0), #(#Near, 0.0), #(#Far, 100.0)), #(0)),
        #("std_lin2", #(#(#Fog_Type, 0), #(#Near, 20.0), #(#Far, 70.0)), #(0)),
        #("std_exp",  #(#(#Fog_Type, 0), #(#Near, 0.0), #(#Far, 100.0), #(#Exponential, 1)), #(0)),
        #("std_exp2", #(#(#Fog_Type, 0), #(#Near, 20.0), #(#Far, 70.0), #(#Exponential, 1)), #(0)),
        #("lay_none", #(#(#Fog_Type, 1), #(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 2)), #(50, 150, -50)),
        #("lay_top",  #(#(#Fog_Type, 1), #(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 0)), #(50, 150, -50)),
        #("lay_bot",  #(#(#Fog_Type, 1), #(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 1)), #(50, 150, -50)),
        #("lay_d20",  #(#(#Fog_Type, 1), #(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 20.0), #(#falloff, 2)), #(50)),
        #("lay_exp",  #(#(#Fog_Type, 1), #(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 2), #(#Exponential, 1)), #(50)))
    local dists = #(25, 50, 100, 150, 200, 300, 400, 550, 700, 850, 1000, 1200, 1500, 2000, 3000)
    for cs in cases do
    (
        addAtmospheric (mk cs[2])
        for h in cs[3] do
        (
            local cam = Targetcamera name:"FFProbeCam" fov:60 pos:[0, 0, h] target:(targetObject name:"FFProbeCam.Target" pos:[0, 1000, h])
            cam.nearrange = 100; cam.farrange = 1000
            for d in dists do
                for m in #(mWhite, mBlack) do
                (
                    local p = plane name:"FFProbeCard" length:(4.0 * d) width:(4.0 * d) pos:[0, d, h]
                    rotate p (angleaxis 90 [1, 0, 0])
                    p.material = m
                    local bm = render camera:cam outputSize:[65, 65] vfb:false outputHDRbitmap:true
                    format "% h % d % % %\n" cs[1] h d (if m == mWhite then "W" else "B") (rowcol bm) to:f
                    close bm
                    delete p
                )
            local bm = render camera:cam outputSize:[65, 65] vfb:false outputHDRbitmap:true
            format "% h % d bg - %\n" cs[1] h (rowcol bm) to:f
            close bm
            delete (for o in objects where matchPattern o.name pattern:"FFProbe*" collect o)
        )
        deleteAtmospheric 1
    )
    close f
    for a in saved do addAtmospheric a
    renderers.current = oldR
    backgroundColor = oldBg; useEnvironmentMap = oldUse
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
)
