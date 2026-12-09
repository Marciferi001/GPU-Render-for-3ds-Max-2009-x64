-- GPU Render: a PNG with transparency (alpha_circle.png: green circle, the
-- rest transparent with white RGB) over a red base colour, GPU Render
-- against Scanline. Cases (am_<case>_gpu.png / _scan.png / _log.txt):
--   mix    the bitmap inside a Mix (a GPU map)          red around the circle
--   direct the bitmap directly in the diffuse slot      red around the circle
--   none   as direct, Alpha Source None                 white around the circle
--   baked  inside a Mix with a Swirl (baked in Max)     red around the circle
--   transl Translucent Shader, map in the translucent colour slot, lit
--          from behind                                  red around the circle
--   pbrbase GPU PBR Material, map in Base Color         red around the circle
--   pbremit GPU PBR Material, black base, red emission x0.3, map in Emission,
--           light off                                   red around the circle
--   opac    the bitmap in the opacity slot (mono = RGB intensity)
--   opacalpha  as opac, Mono Channel Output = Alpha    cut out around the circle
--   rgbalpha   diffuse, RGB Channel Output = Alpha as RGB
--   nopremult  diffuse, Premultiplied Alpha off       darker red around the circle
--   outlevel   diffuse, Alpha Source None, Output RGB Level 0.5
--   rgbint     diffuse, Alpha Source RGB Intensity
--   spec       dark diffuse, the bitmap in Specular Level, Mono Channel Output Alpha
-- Self-contained (AMTest*).
(
    local outDir = GR_TESTS + @"output\"
    local png = GR_TESTS + @"scenes\alpha_circle.png"
    delete (for o in objects where matchPattern o.name pattern:"AMTest*" collect o)
    local hideList = for o in objects where not o.isHidden collect o
    hide hideList
    local lightsOn = for l in lights where (isProperty l #on) and l.on collect l
    for l in lightsOn do l.on = false
    local gpu = renderers.current
    local p = plane name:"AMTestPlane" length:100 width:100
    local sun = TargetDirectionallight name:"AMTestSun" pos:[0, 0, 300] castShadows:false hotspot:200 falloff:250 \
                    target:(targetObject name:"AMTestSun.Target" pos:[0, 0, 0])
    local cam = Freecamera name:"AMTestCam" pos:[0, 0, 160] fov:40
    local red = color 220 30 30
    -- Set the global AMCases (e.g. #("none")) to run only some cases.
    local cases = if AMCases != undefined then AMCases else #("mix", "direct", "none", "baked", "transl", "pbrbase", "pbremit", "opac", "opacalpha", "rgbalpha", "nopremult", "outlevel", "rgbint", "spec")
    for c in cases do
    (
        local bt = Bitmaptexture filename:png
        if c == "none" or c == "outlevel" do bt.alphaSource = 2
        if c == "opacalpha" or c == "spec" do bt.monoOutput = 1
        if c == "rgbint" do bt.alphaSource = 1
        if c == "rgbalpha" do bt.rgbOutput = 1
        if c == "nopremult" do bt.preMultAlpha = false
        if c == "outlevel" do bt.output.RGB_Level = 0.5
        local m = StandardMaterial name:("AM " + c) diffuse:red
        sun.pos = [0, 0, 300]
        sun.on = true
        case c of
        (
            "mix":    m.diffuseMap = Mix map1:bt map2:(Checker()) mixAmount:0.0
            "baked":  m.diffuseMap = Mix map1:bt map2:(Swirl()) mixAmount:0.0
            "transl": (
                m.shaderByName = "Translucent Shader"
                m.diffuse = black
                try (m.translucentColor = red) catch ()
                for i = 1 to getNumSubTexmaps m do try (if matchPattern (getSubTexmapSlotName m i) pattern:"*ranslucent*" do setSubTexmap m i bt) catch ()
                sun.pos = [0, 0, -300]
            )
            "pbrbase": m = GPUPBRMaterial name:"AM pbrbase" baseColor:red roughness:1.0 baseColorMap:bt
            "pbremit": (
                m = GPUPBRMaterial name:"AM pbremit" baseColor:black roughness:1.0 emissionColor:red emissionStrength:0.3 emissionMap:bt
                sun.on = false
            )
            "opac":      m.opacityMap = bt
            "opacalpha": m.opacityMap = bt
            "spec": (
                m.diffuse = color 40 40 40
                m.specularLevel = 100
                m.glossiness = 10
                m.specularLevelMap = bt
            )
            default:  m.diffuseMap = bt
        )
        p.material = m
        renderers.current = gpu
        local bm = render camera:cam outputSize:[256, 256] vfb:false
        bm.filename = outDir + "am_" + c + "_gpu.png"; save bm; close bm
        local dst = outDir + "am_" + c + "_log.txt"
        if doesFileExist dst do deleteFile dst
        copyFile (sysInfo.tempdir + "gpurender_log.txt") dst
        renderers.current = Default_Scanline_Renderer()
        bm = render camera:cam outputSize:[256, 256] vfb:false
        bm.filename = outDir + "am_" + c + "_scan.png"; save bm; close bm
    )
    renderers.current = gpu
    delete (for o in objects where matchPattern o.name pattern:"AMTest*" collect o)
    for l in lightsOn do try (l.on = true) catch ()
    unhide hideList
)
