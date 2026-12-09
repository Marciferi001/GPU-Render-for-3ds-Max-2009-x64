-- GPU Render: the material converter (scripts\GPURender_ConvertMaterials.ms).
-- Spheres with Standard materials of each kind (diffuse map, Metal shader,
-- ray-traced reflection and refraction, self-illumination, normal bump,
-- plain bump, a Multi/Sub-Object shared by two objects) are rendered with
-- GPU Render before and after converting them to GPU PBR Materials:
--   conv_before.png / conv_after.png, conv_out.txt (what each became).
global GRConvertObjects, GRConvertNoDialog
(
    local outDir = GR_TESTS + @"output\"
    delete (for o in objects where matchPattern o.name pattern:"CVTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    global GRConvertNoDialog = true
    fileIn (GR_TESTS + @"..\scripts\GPURender_ConvertMaterials.ms")
    GRConvertNoDialog = undefined
    local f = createFile (outDir + "conv_out.txt")
    try
    (
        local mk = fn mk n x z m = (local s = sphere name:("CVTest" + n) radius:20 pos:[x, 0, z] segs:32; s.material = m; s)
        local m1 = StandardMaterial name:"CV Diffuse map" diffuseMap:(Checker()) glossiness:40 specularLevel:50
        local m2 = StandardMaterial name:"CV Metal" diffuse:(color 200 150 60) glossiness:70 specularLevel:90
        m2.shaderByName = "Metal"
        local m3 = StandardMaterial name:"CV Mirror" diffuse:(color 20 20 20) reflectionMap:(Raytrace()) reflectionMapAmount:80
        local m4 = StandardMaterial name:"CV Glass" diffuse:(color 10 10 10) refractionMap:(Raytrace()) refractionMapAmount:100 ior:1.5
        local m5 = StandardMaterial name:"CV Glow" diffuse:(color 255 120 0) selfIllumAmount:60
        local m6 = StandardMaterial name:"CV Normal bump" bumpMap:(Normal_Bump normal_map:(Noise size:5)) bumpMapAmount:50
        local m7 = StandardMaterial name:"CV Plain bump" bumpMap:(Noise size:5) bumpMapAmount:50
        local mm = Multimaterial name:"CV Multi" numsubs:2
        mm.materialList[1] = StandardMaterial name:"CV Sub red" diffuse:(color 200 30 30)
        mm.materialList[2] = StandardMaterial name:"CV Sub blue" diffuse:(color 30 30 200)
        local objs = #(mk "1" -150 30 m1, mk "2" -90 30 m2, mk "3" -30 30 m3, mk "4" 30 30 m4,
                       mk "5" 90 30 m5, mk "6" 150 30 m6, mk "7" -150 -30 m7, mk "8" -90 -30 mm, mk "9" -30 -30 mm)
        local fl = plane name:"CVTestFloor" length:600 width:600 pos:[0, 0, -55]
        fl.material = StandardMaterial name:"CV Floor" diffuse:(color 120 120 120)
        local lt = Omnilight name:"CVTestLight" pos:[-200, -300, 300]
        local cam = Targetcamera name:"CVTestCam" fov:45 pos:[0, -450, 60] target:(targetObject name:"CVTestCam.Target" pos:[0, 0, 0])
        renderers.current = GPU_Render()
        local img = outDir + "conv_before.png"
        if doesFileExist img do deleteFile img
        render camera:cam outputSize:[640, 320] vfb:false outputfile:img
        local res = GRConvertObjects (objs + #(fl)) quiet:true
        format "converted %\n" res[1] to:f
        for t in res[2] do format "note: %\n" t to:f
        for o in objs + #(fl) do
        (
            local m = o.material
            if classOf m == Multimaterial then format "% Multi: % / %\n" o.name (classOf m.materialList[1]) (classOf m.materialList[2]) to:f
            else format "% %: base % metallic % roughness % transmission % ior % opacity % emission % normalMap % baseMap %\n" o.name (classOf m) \
                     m.baseColor m.metallic m.roughness m.transmission m.ior m.opacity m.emissionColor (m.normalMap != undefined) (m.baseColorMap != undefined) to:f
        )
        format "shared multi still shared: %\n" ($CVTest8.material == $CVTest9.material) to:f
        img = outDir + "conv_after.png"
        if doesFileExist img do deleteFile img
        render camera:cam outputSize:[640, 320] vfb:false outputfile:img
    )
    catch ( format "convert_test: %\n" (getCurrentException()) to:f; format "convert_test: %\n" (getCurrentException()) )
    close f
    delete (for o in objects where matchPattern o.name pattern:"CVTest*" collect o)
    unhide hideList
)
