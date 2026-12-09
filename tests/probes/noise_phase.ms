-- Noise and Smoke map phase and contrast, Scanline and GPU Render: a
-- self-illuminated card with the map filling a 128 x 128 frame; for each
-- case, phases 0, 0.1, 0.25, 1 -> output\nphase_<renderer>_<case>_p<k>.png.
-- Contrast and how fast the pattern changes are measured outside Max.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"NPProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local oldR = renderers.current
    local cam = Targetcamera name:"NPProbeCam" fov:40 pos:[0, 0, 0] target:(targetObject name:"NPProbeCam.Target" pos:[0, 1000, 0])
    local card = plane name:"NPProbeCard" length:1000 width:1000 pos:[0, 500, 0]
    rotate card (angleaxis 90 [1, 0, 0])
    local m = StandardMaterial name:"NP Card" selfIllumAmount:100 specularLevel:0
    card.material = m
    -- #(name, map); every map has .phase
    local cases = #(
        #("n0", Noise type:0 size:20.0), #("n1", Noise type:1 size:20.0), #("n2", Noise type:2 size:20.0),
        #("n0s5", Noise type:0 size:5.0), #("n0s50", Noise type:0 size:50.0),
        #("n1l1", Noise type:1 size:20.0 levels:1.0), #("n1l6", Noise type:1 size:20.0 levels:6.0),
        #("n0th", Noise type:0 size:20.0 thresholdLow:0.3 thresholdHigh:0.7),
        #("smoke", Smoke size:40.0), #("smoke_e1", Smoke size:40.0 exponent:1.0), #("smoke_e3", Smoke size:40.0 exponent:3.0))
    try
    (
        for r in #(#(Default_Scanline_Renderer(), "scan"), #(GPU_Render(), "gpu")) do
            for c in cases where NPOnly == undefined or findItem NPOnly c[1] > 0 do
                for k = 1 to 4 do
                (
                    renderers.current = r[1]
                    m.diffuseMap = c[2]
                    c[2].phase = #(0.0, 0.1, 0.25, 1.0)[k]
                    local img = outDir + "nphase_" + r[2] + "_" + c[1] + "_p" + k as string + ".png"
                    if doesFileExist img do deleteFile img
                    render camera:cam outputSize:[128, 128] vfb:false outputfile:img
                )
    )
    catch ( format "noise_phase: %\n" (getCurrentException()) )
    delete (for o in objects where matchPattern o.name pattern:"NPProbe*" collect o)
    unhide hideList
    renderers.current = oldR
)
