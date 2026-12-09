-- Fog horizon noise phase, Scanline and GPU Render: layered fog (0 to 60,
-- density 60) with horizon noise, a level camera at height 30 over an
-- empty black world, 256 x 128; phases 0, 0.25, 1, 3 ->
-- output\hnphase_<renderer>_p<k>.png. How fast the wavy edge changes
-- is measured outside Max.
(
    local outDir = GR_TESTS + @"output\"
    local saved = for i = 1 to numAtmospherics collect getAtmospheric i
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local oldR = renderers.current, oldBg = backgroundColor, oldUse = useEnvironmentMap
    backgroundColor = black; useEnvironmentMap = false
    local cam = Targetcamera name:"HPProbeCam" fov:90 pos:[0, 0, 30] target:(targetObject name:"HPProbeCam.Target" pos:[0, 1000, 30])
    local a = Fog()
    a.fog_color = white; a.Fog_Type = 1; a.Top = 60.0; a.Bottom = 0.0; a.Density = 60.0; a.falloff = 2
    a.Horizon_Noise = (if HPNoNoise == true then 0 else 1); a.size = (if HPSize != undefined then HPSize else 20.0); a.angle = (if HPAngle != undefined then HPAngle else 5.0)
    local tag = (if HPTurn == true then "turn_" else "") + (if HPNoNoise == true then "hnoff_" else "hnphase_") + (if HPTag != undefined then HPTag else "")
    addAtmospheric a
    try
    (
        for r in #(#(Default_Scanline_Renderer(), "scan"), #(GPU_Render(), "gpu")) do
            for k = 1 to 4 do
            (
                renderers.current = r[1]
                -- HPTurn = true: phase 0, the camera turned 0 / 90 / 180 / 270 degrees
                if HPTurn == true then
                (
                    a.phase = 0.0
                    local ang = 90.0 * (k - 1)
                    cam.target.pos = [1000 * sin ang, 1000 * cos ang, 30]
                )
                else a.phase = #(0.0, 0.25, 1.0, 3.0)[k]
                local img = outDir + tag + r[2] + "_p" + k as string + ".png"
                if doesFileExist img do deleteFile img
                render camera:cam outputSize:[256, 128] vfb:false outputfile:img
            )
    )
    catch ( format "hn_phase: %\n" (getCurrentException()) )
    for i = numAtmospherics to 1 by -1 do deleteAtmospheric i
    for s in saved do addAtmospheric s
    delete $HPProbeCam*
    unhide hideList
    renderers.current = oldR; backgroundColor = oldBg; useEnvironmentMap = oldUse
)
