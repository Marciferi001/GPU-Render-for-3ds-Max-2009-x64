if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- GPU Render: V-Ray support test.
-- Six spheres with VRayMtl / VRayLightMtl, lit by a V-Ray plane light,
-- rendered with GPU Render. Other scene lights are switched off during
-- the render and restored afterwards.
(
    local outDir = (GR_TESTS + @"output\")
    local maps = GR_TEX_DIR
    delete (for o in objects where matchPattern o.name pattern:"VRTest*" collect o)

    local chrome  = VRayMtl name:"VR Chrome" diffuse:(color 0 0 0) reflection:(color 230 230 230)
    local plastic = VRayMtl name:"VR Plastic" diffuse:(color 180 20 20) reflection:(color 255 255 255) \
                            reflection_fresnel:true reflection_glossiness:0.8
    local glass   = VRayMtl name:"VR Glass" diffuse:(color 0 0 0) reflection:(color 255 255 255) reflection_fresnel:true \
                            refraction:(color 255 255 255) refraction_ior:1.5 refraction_affectShadows:true \
                            refraction_fogColor:(color 120 200 255) refraction_fogMult:0.5
    local frosted = VRayMtl name:"VR Frosted" diffuse:(color 0 0 0) reflection:(color 255 255 255) reflection_fresnel:true \
                            refraction:(color 255 255 255) refraction_glossiness:0.75 refraction_ior:1.5 refraction_affectShadows:true
    local brick   = VRayMtl name:"VR Brick" reflection:(color 40 40 40) reflection_glossiness:0.6
    brick.texmap_diffuse = Bitmaptexture filename:(maps + "brick01.jpg")
    local nb = Normal_Bump()
    nb.normal_map = Bitmaptexture filename:(maps + "brick01n.jpg")
    nb.flipgreen = true
    brick.texmap_bump = nb
    brick.texmap_bump_multiplier = 100.0
    local lamp    = VRayLightMtl name:"VR LightMtl" color:(color 255 200 120) multiplier:3.0

    local wrapped = VRayMtlWrapper name:"VR Wrapper (plastic)" baseMtl:plastic
    local mats = #(chrome, wrapped, glass, frosted, brick, lamp)
    for i = 1 to 6 do
    (
        local s = sphere radius:22 segs:48 mapcoords:true pos:[-162 + (i - 1) * 65, -170, 22] name:("VRTest_" + i as string)
        s.material = mats[i]
    )

    local floorMtl = VRayMtl name:"VR Floor" diffuse:(color 150 150 150) reflection:(color 60 60 60) reflection_glossiness:0.7
    local fl = plane name:"VRTest_Floor" length:900 width:1400 pos:[0, 0, 0]
    fl.material = floorMtl
    local wall = plane name:"VRTest_Wall" length:400 width:1400 pos:[0, 200, 200]
    rotate wall (angleaxis 90 [1,0,0])
    wall.material = floorMtl

    if classOf renderers.current != GPU_Render do renderers.current = GPU_Render()
    format "renderer: %\n" renderers.current

    local lt = VRayLight name:"VRTestLight" type:0 size0:80 size1:40 multiplier:12.0 pos:[0, -230, 220]
    lt.invisible = true

    local others = for l in lights where (isProperty l #on) and l.on and l != lt and not (matchPattern l.name pattern:"*.Target") collect l
    for l in others do l.on = false

    local tgt = targetObject name:"VRTestCam.Target" pos:[0, -170, 25]
    local cam = targetCamera name:"VRTestCam" pos:[0, -560, 130] target:tgt
    cam.fov = 60

    local hidden = for o in objects where matchPattern o.name pattern:"PBRTest_*" and not o.isHidden collect o
    hide hidden

    local img = outDir + "vray_test.png"
    if doesFileExist img do deleteFile img
    render camera:cam outputSize:[1280, 720] vfb:true outputfile:img

    unhide hidden
    for l in others do l.on = true

    local logDst = outDir + "vray_test_log.txt"
    if doesFileExist logDst do deleteFile logDst
    copyFile (sysInfo.tempdir + "gpurender_log.txt") logDst
    format "Done: %\n" img
)
