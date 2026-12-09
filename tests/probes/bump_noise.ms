-- Noise bump strength, Scanline and GPU Render: a card facing the camera,
-- lit from the side (grazing), grey diffuse with a Noise bump map; for
-- each case -> output\bump_<renderer>_<case>.png. The spread of the
-- shading is compared outside Max.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"BNProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local oldR = renderers.current
    -- BNZoom = true: fov 5 (0.35 units per pixel)
    local cam = Targetcamera name:"BNProbeCam" fov:(if BNZoom == true then 5 else 40) pos:[0, 0, 0] target:(targetObject name:"BNProbeCam.Target" pos:[0, 1000, 0])
    local card = plane name:"BNProbeCard" length:1000 width:1000 pos:[0, 500, 0] lengthsegs:1 widthsegs:1
    rotate card (angleaxis 90 [1, 0, 0])
    local lt = Omnilight name:"BNProbeLight" pos:[-2000, 450, 0] multiplier:1.0
    local m = StandardMaterial name:"BN Card" diffuse:(color 180 180 180) specularLevel:0
    card.material = m
    local cases = #(#("n0_30", Noise type:0 size:20.0, 30), #("n0_100", Noise type:0 size:20.0, 100),
                    #("n2_30", Noise type:2 size:20.0, 30), #("smoke_30", Smoke size:40.0, 30),
                    #("cell_30", Cellular size:20.0, 30), #("dent_30", Dent size:40.0, 30))
    try
    (
        for r in #(#(Default_Scanline_Renderer(), "scan"), #(GPU_Render(), "gpu")) do
            for c in cases do
            (
                renderers.current = r[1]
                m.bumpMap = c[2]; m.bumpMapAmount = c[3]
                local img = outDir + (if BNZoom == true then "bumpz_" else "bump_") + r[2] + "_" + c[1] + ".png"
                if doesFileExist img do deleteFile img
                render camera:cam outputSize:[128, 128] vfb:false outputfile:img
            )
    )
    catch ( format "bump_noise: %\n" (getCurrentException()) )
    delete (for o in objects where matchPattern o.name pattern:"BNProbe*" collect o)
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
    renderers.current = oldR
)
