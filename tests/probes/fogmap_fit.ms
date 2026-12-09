-- Fog's Environment Color Map, Opacity Map and Horizon Noise in Scanline
-- (or GPU Render with FFUseGPU = true): white and black self-illuminated
-- cards in front of a level camera at height 50; whole 65 x 65 frames.
-- Writes output\fogmap_fit.txt (fogmap_fit_gpu.txt), one line per frame.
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
    local f = createFile (outDir + (if useGpu then "fogmap_fit_gpu.txt" else "fogmap_fit.txt"))
    fn solid c = ( local m = Checker(); m.color1 = c; m.color2 = c; m )
    -- MAXScript cannot assign Fog's maps; GPU Render's interface can
    -- (which 1: colour map, 2: opacity map; the fog must be in the scene).
    fn setMap a which m =
    (
        local idx = 0
        for i = 1 to numAtmospherics where getAtmospheric i == a do idx = i
        GPURender.setFogMap idx which m
        if which == 1 then a.Use_Color_Map = 1 else a.Use_Opacity_Map = 1
    )
    fn mk props maps =
    (
        local a = Fog()
        a.fog_color = color 200 210 230
        for p in props do setProperty a p[1] p[2]
        a
    )
    local std = #(#(#Fog_Type, 0), #(#Near, 0.0), #(#Far, 100.0))
    local lay = #(#(#Fog_Type, 1), #(#Top, 100.0), #(#Bottom, 0.0), #(#Density, 50.0), #(#falloff, 2))
    local cases = #(
        #("std",       std, #(), 550),
        #("std_cmap",  std, #(#(1, solid (color 0 255 0))), 550),
        #("std_omap5", std, #(#(2, solid (color 128 128 128))), 550),
        #("std_omap0", std, #(#(2, solid black)), 550),
        #("lay",       lay, #(), 100),
        #("lay_omap5", lay, #(#(2, solid (color 128 128 128))), 100),
        #("lay_hn",    lay + #(#(#Horizon_Noise, 1)), #(), 300),
        #("lay_hn_a",  lay + #(#(#Horizon_Noise, 1), #(#angle, 15.0), #(#size, 10.0)), #(), 300),
        #("lay_hn_p",  lay + #(#(#Horizon_Noise, 1), #(#phase, 3.0)), #(), 300))
    local cam = Targetcamera name:"FFProbeCam" fov:60 pos:[0, 0, 50] target:(targetObject name:"FFProbeCam.Target" pos:[0, 1000, 50])
    cam.nearrange = 100; cam.farrange = 1000
    -- Set the global FFOnly (e.g. #("std", "lay_hn")) to run only some cases.
    for cs in cases where FFOnly == undefined or findItem FFOnly cs[1] > 0 do
    (
        local a = mk cs[2] cs[3]
        addAtmospheric a
        for m in cs[3] do setMap a m[1] m[2]
        local d = cs[4]
        for m in #(mWhite, mBlack) do
        (
            local p = plane name:"FFProbeCard" length:(4.0 * d) width:(4.0 * d) pos:[0, d, 50]
            rotate p (angleaxis 90 [1, 0, 0])
            p.material = m
            local bm = render camera:cam outputSize:[65, 65] vfb:false outputHDRbitmap:true
            local s = cs[1] + " " + (if m == mWhite then "W" else "B")
            for y = 0 to 64 do for c in (getPixels bm [0, y] 65) do s += " " + ((c.r / 255.0) as string) + "," + ((c.g / 255.0) as string) + "," + ((c.b / 255.0) as string)
            format "%\n" s to:f
            close bm
            delete p
        )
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
