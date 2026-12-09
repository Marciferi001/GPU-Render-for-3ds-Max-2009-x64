if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: absorption (river water), depth of field and stochastic opacity.
-- Builds its own objects (named P1*), hides everything else while rendering,
-- then restores the scene. Set GR_P1_TAG to name the outputs (default "run").
--  absorb_<tag>_nodof.png  sloping riverbed under GPU PBR water with absorption
--  absorb_<tag>_dof.png    the same through the camera's Depth of Field effect,
--                          focused on the middle pole
(
    local outDir = (GR_TESTS + @"output\")
    local tag = if GR_P1_TAG == undefined then "run" else GR_P1_TAG
    local log = createFile (outDir + "absorb_" + tag + "_out.txt")
    delete (for o in objects where matchPattern o.name pattern:"P1*" collect o)
    local hidden = for o in objects where not o.isHidden collect o
    for o in hidden do o.isHidden = true
    local offL = for l in lights where (isProperty l #on) and l.on collect l
    for l in offL do l.on = false
    local oldEnv = environmentMap
    local oldUse = useEnvironmentMap
    local oldBg = backgroundColor
    useEnvironmentMap = false
    backgroundColor = color 150 185 230

    fn grab cam img logName =
    (
        if doesFileExist img do deleteFile img
        render camera:cam outputSize:[960, 540] vfb:true outputfile:img
        local dst = (GR_TESTS + @"output\") + logName
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
    )
    try
    (
        local m = units.decodeValue "1m"     -- scene units per metre
        format "system unit: %, % units per m\n" units.SystemType m to:log

        -- Riverbed: sloping from shallow near the camera to about 2 m deep.
        local bed = Plane name:"P1Bed" length:(10 * m) width:(10 * m) lengthsegs:1 widthsegs:1 pos:[0, 4 * m, -1.0 * m]
        rotate bed (angleaxis -11 [1, 0, 0])
        bed.material = StandardMaterial name:"P1Sand" diffuse:(color 205 175 120)
        bed.material.diffuseMap = Checker color1:(color 210 180 125) color2:(color 150 120 80)
        bed.material.diffuseMap.coords.U_Tiling = 8; bed.material.diffuseMap.coords.V_Tiling = 8

        -- Water: GPU PBR glass with absorption (this colour after 1 m).
        local water = Plane name:"P1Water" length:(10 * m) width:(10 * m) lengthsegs:1 widthsegs:1 pos:[0, 4 * m, 0]
        local wm = GPUPBRMaterial name:"P1WaterMtl" baseColor:(color 255 255 255) metallic:0.0 roughness:0.02 \
                                  transmission:1.0 ior:1.33
        wm.absorptionColor = color 110 150 95
        wm.absorptionDistance = 1.0 * m
        water.material = wm

        -- Red poles at 1.5, 4 and 7 m.
        local ys = #(1.5, 4.0, 7.0)
        for i = 1 to 3 do
        (
            local b = Box name:("P1Pole" + i as string) length:(0.15 * m) width:(0.15 * m) height:(2.5 * m) \
                          pos:[(i - 2) * 1.2 * m, ys[i] * m, -2.0 * m]
            b.material = StandardMaterial name:"P1Red" diffuse:(color 220 40 35)
        )

        -- Stochastic opacity: 16 stacked 30%-opaque green cards in front of a white board.
        local leaf = StandardMaterial name:"P1Leaf" diffuse:(color 60 160 50) opacity:30 twoSided:true
        for i = 1 to 16 do
        (
            local c = Plane name:("P1Card" + i as string) length:(1.0 * m) width:(1.0 * m) lengthsegs:1 widthsegs:1 \
                            pos:[-2.6 * m, (1.0 + i * 0.05) * m, 0.6 * m]
            rotate c (angleaxis 90 [1, 0, 0])
            c.material = leaf
        )
        local board = Box name:"P1Board" length:(0.1 * m) width:(1.6 * m) height:(1.2 * m) pos:[-2.6 * m, 2.1 * m, 0.0]
        board.material = StandardMaterial name:"P1White" diffuse:(color 230 230 230)

        -- Sun.
        local sun = TargetDirectionallight name:"P1Sun" pos:[3 * m, -4 * m, 8 * m] \
                        target:(Targetobject name:"P1Sun.Target" pos:[0, 3 * m, 0])
        sun.multiplier = 1.3
        sun.castShadows = true
        sun.overshoot = true

        -- Camera, target on the middle pole.
        local cam = targetCamera name:"P1Cam" pos:[0, -2.5 * m, 1.4 * m] fov:55 \
                        target:(Targetobject name:"P1Cam.Target" pos:[0, 4 * m, 0])

        grab cam (outDir + "absorb_" + tag + "_nodof.png") ("absorb_" + tag + "_nodof_log.txt")

        -- Depth of field through Max's Depth of Field multi-pass effect.
        try
        (
            cam.mpassEnabled = true
            cam.mpassEffect = Depth_of_FieldMPassCamEffect()
            cam.mpassEffect.useTargetDistance = true
            cam.mpassEffect.sampleRadius = 0.03 * m
        )
        catch ( format "DOF effect: %\n" (getCurrentException()) to:log )
        grab cam (outDir + "absorb_" + tag + "_dof.png") ("absorb_" + tag + "_dof_log.txt")
    )
    catch ( format "ERROR: %\n" (getCurrentException()) to:log )

    delete (for o in objects where matchPattern o.name pattern:"P1*" collect o)
    for o in hidden do o.isHidden = false
    for l in offL do l.on = true
    environmentMap = oldEnv
    useEnvironmentMap = oldUse
    backgroundColor = oldBg
    close log
)
