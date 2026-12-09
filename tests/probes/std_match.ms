-- Standard material against Scanline: self-illumination (amount, with a
-- diffuse map, colour mode) and Raytrace reflection amounts. A card faces
-- the camera, lit by a directional light at 60 degrees (no shadows); for
-- reflections a self-illuminated white wall stands behind the camera.
-- Writes output\std_match.txt: per case the centre pixel from Scanline and
-- GPU Render.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"SMProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldBg = backgroundColor, oldUse = useEnvironmentMap, oldAmb = ambientColor
    backgroundColor = black; useEnvironmentMap = false; ambientColor = black
    local gpu = renderers.current
    local f = createFile (outDir + "std_match.txt")
    local cam = Targetcamera name:"SMProbeCam" fov:20 pos:[0, -200, 0] target:(targetObject name:"SMProbeCam.Target" pos:[0, 0, 0])
    local card = plane name:"SMProbeCard" length:100 width:100 pos:[0, 0, 0]
    rotate card (angleaxis 90 [1, 0, 0])
    local sunDir = normalize [0, -0.5, 0.866]
    local sun = TargetDirectionallight name:"SMProbeSun" pos:(sunDir * 300) castShadows:false hotspot:500 falloff:600 multiplier:1.0 \
                    target:(targetObject name:"SMProbeSun.Target" pos:[0, 0, 0])
    local wall = plane name:"SMProbeWall" length:4000 width:4000 pos:[0, -400, 0]
    rotate wall (angleaxis -90 [1, 0, 0])
    wall.material = StandardMaterial name:"SM Wall" diffuse:black useSelfIllumColor:true selfIllumColor:white specularLevel:0 twoSided:true
    fn mat d = StandardMaterial diffuse:d specularLevel:0
    fn chk c = ( local m = Checker(); m.color1 = c; m.color2 = c; m )
    local cases = #()
    for s in #(0, 30, 70, 100) do ( local m = mat (color 200 50 50); m.selfIllumAmount = s; append cases #("si" + s as string, m) )
    for s in #(0, 50, 100) do ( local m = mat (color 200 50 50); m.selfIllumAmount = s; m.diffuseMap = chk (color 50 150 50); append cases #("simap" + s as string, m) )
    ( local m = mat (color 200 50 50); m.useSelfIllumColor = true; m.selfIllumColor = color 0 80 0; append cases #("sicol", m) )
    for r in #(0, 50, 100) do ( local m = mat (color 100 100 100); m.reflectionMap = Raytrace(); m.reflectionMapAmount = r; append cases #("refl" + r as string, m) )
    for r in #(50) do ( local m = mat (color 100 100 100); m.reflectionMap = Raytrace(); m.reflectionMapAmount = r; m.selfIllumAmount = 50; append cases #("reflsi", m) )
    -- Reflection sweep: black diffuse, grey diffuse, fully self-illuminated grey.
    for d in #(0, 100) do for r in #(10, 25, 50, 75, 90) do
    ( local m = mat (color d d d); m.reflectionMap = Raytrace(); m.reflectionMapAmount = r; append cases #("rd" + d as string + "_" + r as string, m) )
    for r in #(25, 50, 75) do
    ( local m = mat (color 100 100 100); m.selfIllumAmount = 100; m.reflectionMap = Raytrace(); m.reflectionMapAmount = r; append cases #("rsi100_" + r as string, m) )
    for c in cases do
    (
        card.material = c[2]
        local s = c[1]
        for r in #(gpu, Default_Scanline_Renderer()) do
        (
            renderers.current = r
            local bm = render camera:cam outputSize:[33, 33] vfb:false outputHDRbitmap:true
            local p = (getPixels bm [16, 16] 1)[1]
            close bm
            s += "  " + ((p.r / 255.0) as string) + " " + ((p.g / 255.0) as string) + " " + ((p.b / 255.0) as string)
        )
        format "%\n" s to:f
    )
    close f
    renderers.current = gpu
    delete (for o in objects where matchPattern o.name pattern:"SMProbe*" collect o)
    backgroundColor = oldBg; useEnvironmentMap = oldUse; ambientColor = oldAmb
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
)
