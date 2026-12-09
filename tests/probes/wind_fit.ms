-- Volume Fog wind, Scanline and GPU Render: fog in a thin box gizmo at one
-- depth (500) in front of a black card, seen by a level camera (fov 40,
-- 128 x 128: 2.84 units per pixel at the gizmo). For wind left and top,
-- renders phase 0 and phase 0.25 (wind strength 40) and saves
-- output\wind_<renderer>_<dir>_<phase>.png; the shift between the two
-- frames is the wind's movement (measured outside Max).
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"WFProbe*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    local oldR = renderers.current, oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = black; useEnvironmentMap = false
    local gpu = GPU_Render()
    -- WFSide = true: seen from the side (camera at x -500 looking along +x),
    -- so front / back wind moves across the frame (wind_side_<r>_<dir>_*.png).
    local side = WFSide == true
    local cam = if side then Targetcamera name:"WFProbeCam" fov:40 pos:[-500, 500, 0] target:(targetObject name:"WFProbeCam.Target" pos:[500, 500, 0]) \
                else Targetcamera name:"WFProbeCam" fov:40 pos:[0, 0, 0] target:(targetObject name:"WFProbeCam.Target" pos:[0, 1000, 0])
    local card = plane name:"WFProbeCard" length:2000 width:2000 pos:(if side then [300, 500, 0] else [0, 800, 0])
    rotate card (if side then (angleaxis 90 [0, 1, 0]) else (angleaxis 90 [1, 0, 0]))
    card.material = StandardMaterial name:"WF Black" diffuse:black specularLevel:0
    local giz = if side then BoxGizmo name:"WFProbeGizmo" width:10 length:600 height:600 pos:[0, 500, -300] \
                else BoxGizmo name:"WFProbeGizmo" width:600 length:10 height:600 pos:[0, 500, -300]
    local a = Volume_Fog()
    a.fog_color = white; a.Density = 40.0; a.Step_Size = 0.5; a.Max_Steps = 100
    a.Uniformity = 0.0; a.size = 20.0; a.Soften_Gizmo_Edges = 0.0; a.Wind_Strength = 40.0
    if WFNoise != undefined do a.Noise_Type = WFNoise   -- 0 regular, 1 fractal, 2 turbulence
    appendGizmo a giz
    addAtmospheric a
    -- WFPhaseOnly = true: no wind, phases 0, 0.25, 1, 3 (wind_<r>_ph<k>.png).
    try
    (
        for r in #(#(Default_Scanline_Renderer(), "scan"), #(gpu, "gpu")) do
            if WFPhaseOnly == true then
            (
                a.Wind_Strength = 0.0
                for k = 1 to 4 do
                (
                    renderers.current = r[1]
                    a.phase = #(0.0, 0.25, 1.0, 3.0)[k]
                    local img = outDir + "wind_" + r[2] + "_n" + (a.Noise_Type as string) + "_ph" + k as string + ".png"
                    if doesFileExist img do deleteFile img
                    render camera:cam outputSize:[128, 128] vfb:false outputfile:img
                )
            )
            else
            for d in #(#(0, "front"), #(1, "back"), #(2, "left"), #(3, "right"), #(4, "top"), #(5, "bottom")) do
                for ph in #(0.0, 0.25) do
                (
                    renderers.current = r[1]
                    a.Wind_Direction = d[1]; a.phase = ph
                    local img = outDir + (if side then "wind_side_" else "wind_") + r[2] + "_" + d[2] + "_" + (if ph == 0.0 then "0" else "1") + ".png"
                    if doesFileExist img do deleteFile img
                    render camera:cam outputSize:[128, 128] vfb:false outputfile:img
                )
    )
    catch ( format "wind_fit: %\n" (getCurrentException()) )
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    for s in saved do addAtmospheric s
    delete (for o in objects where matchPattern o.name pattern:"WFProbe*" collect o)
    unhide hideList
    renderers.current = oldR; backgroundColor = oldBg; useEnvironmentMap = oldUse
)
