-- Dent map, Scanline and GPU Render: a self-illuminated card with a Dent
-- map filling a 128 x 128 frame (2.84 units per pixel); cases vary size,
-- strength and iterations -> output\dent_<renderer>_<case>.png.
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"DFProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local oldR = renderers.current
    -- DFZoom = true: fov 5 (0.35 units per pixel), so the dents span pixels
    local cam = Targetcamera name:"DFProbeCam" fov:(if DFZoom == true then 5 else 40) pos:[0, 0, 0] target:(targetObject name:"DFProbeCam.Target" pos:[0, 1000, 0])
    local card = plane name:"DFProbeCard" length:1000 width:1000 pos:[0, 500, 0]
    rotate card (angleaxis 90 [1, 0, 0])
    local m = StandardMaterial name:"DF Card" selfIllumAmount:100 specularLevel:0
    card.material = m
    local cases = #(#("def", Dent()), #("s20", Dent size:20.0), #("s100", Dent size:100.0),
                    #("str5", Dent strength:5.0), #("str60", Dent strength:60.0),
                    #("it1", Dent iterations:1), #("it6", Dent iterations:6))
    try
    (
        for r in #(#(Default_Scanline_Renderer(), "scan"), #(GPU_Render(), "gpu")) do
            for c in cases do
            (
                renderers.current = r[1]
                m.diffuseMap = c[2]
                local img = outDir + (if DFZoom == true then "dentz_" else "dent_") + r[2] + "_" + c[1] + ".png"
                if doesFileExist img do deleteFile img
                render camera:cam outputSize:[128, 128] vfb:false outputfile:img
            )
    )
    catch ( format "dent_fit: %\n" (getCurrentException()) )
    delete (for o in objects where matchPattern o.name pattern:"DFProbe*" collect o)
    unhide hideList
    renderers.current = oldR
)
