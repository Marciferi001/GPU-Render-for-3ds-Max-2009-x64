if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: base test scene. Six spheres (chrome, plastic, tinted glass,
-- frosted glass, brick with a normal map, glowing), a floor and a wall, lit
-- by a spot light with area shadows. Creates the camera "TestCam" that the
-- other scene tests reuse. Other lights are switched off during the render.
(
    local outDir = (GR_TESTS + @"output\")
    local maps = GR_TEX_DIR
    delete (for o in objects where matchPattern o.name pattern:"Test_*" or matchPattern o.name pattern:"TestCam*" \
                                   or matchPattern o.name pattern:"TestLight*" collect o)

    fn pbr nm base metal rough trans:0.0 ior:1.5 =
    (
        local m = GPUPBRMaterial name:nm
        m.baseColor = base; m.metallic = metal; m.roughness = rough
        m.transmission = trans; m.ior = ior
        m
    )
    local chrome  = pbr "T Chrome" (color 230 230 230) 1.0 0.03
    local plastic = pbr "T Plastic" (color 180 20 20) 0.0 0.3
    local glass   = pbr "T Glass" (color 255 255 255) 0.0 0.0 trans:1.0
    glass.absorptionColor = color 120 200 255
    glass.absorptionDistance = 30.0
    local frosted = pbr "T Frosted" (color 255 255 255) 0.0 0.35 trans:1.0
    local brick   = StandardMaterial name:"T Brick"
    brick.diffuseMap = Bitmaptexture filename:(maps + "brick01.jpg")
    local nb = Normal_Bump()
    nb.normal_map = Bitmaptexture filename:(maps + "brick01n.jpg")
    nb.flipgreen = true
    brick.bumpMap = nb
    brick.bumpMapAmount = 100
    local lamp    = StandardMaterial name:"T Glow" diffuse:(color 255 200 120) selfIllumAmount:100

    local mats = #(chrome, plastic, glass, frosted, brick, lamp)
    for i = 1 to 6 do
    (
        local s = sphere radius:22 segs:48 mapcoords:true pos:[-162 + (i - 1) * 65, -170, 22] name:("Test_" + i as string)
        s.material = mats[i]
    )

    local floorMtl = pbr "T Floor" (color 150 150 150) 0.0 0.45
    local fl = plane name:"Test_Floor" length:900 width:1400 pos:[0, 0, 0]
    fl.material = floorMtl
    local wall = plane name:"Test_Wall" length:400 width:1400 pos:[0, 200, 200]
    rotate wall (angleaxis 90 [1,0,0])
    wall.material = floorMtl

    if classOf renderers.current != GPU_Render do renderers.current = GPU_Render()
    format "renderer: %\n" renderers.current

    local ltgt = targetObject name:"TestLight.Target" pos:[0, -170, 0]
    local lt = targetSpot name:"TestLight" pos:[0, -330, 300] target:ltgt
    lt.multiplier = 1.2
    lt.hotspot = 70; lt.falloff = 90
    lt.castShadows = true
    try ( lt.shadowGenerator = Area_Shadows(); lt.shadowGenerator.length = 60; lt.shadowGenerator.width = 60 ) catch ()

    local others = for l in lights where (isProperty l #on) and l.on and l != lt and not (matchPattern l.name pattern:"*.Target") collect l
    for l in others do l.on = false

    local tgt = targetObject name:"TestCam.Target" pos:[0, -170, 25]
    local cam = targetCamera name:"TestCam" pos:[0, -560, 130] target:tgt
    cam.fov = 60

    local img = outDir + "base_scene.png"
    if doesFileExist img do deleteFile img
    render camera:cam outputSize:[1280, 720] vfb:true outputfile:img

    for l in others do l.on = true

    local logDst = outDir + "base_scene_log.txt"
    if doesFileExist logDst do deleteFile logDst
    copyFile (sysInfo.tempdir + "gpurender_log.txt") logDst
    format "Done: %\n" img
)
