-- Caustics: a Standard glass sphere (Raytrace map in Refraction, IOR 1.5),
-- a GPU PBR glass sphere and a curved mirror (a Standard half cylinder
-- with a Raytrace map in Reflection) on a grey floor under one omni light,
-- rendered with GPURender.setOption "caustics" 0 and 1 (GI off, 2 x 2
-- antialiasing). Saves output\caustics_<0|1>.png and the logs; the "Caustics:"
-- log line says how many photons got through and the gather radius.
-- Options: CAPhotons (default 1000000), CARadius (0 = automatic), CACPU =
-- true (the CPU renderer), CATag (names the outputs caustics_<c>_<tag>).
(
    resetMaxFile #noPrompt
    SceneExposureControl.exposureControl = undefined
    local fl = plane length:600 width:600
    fl.material = StandardMaterial diffuse:(color 170 170 170)
    local gl = StandardMaterial name:"CA Glass" diffuse:(color 255 255 255) specularLevel:90 glossiness:80
    gl.refractionMapEnable = true; gl.refractionMap = Raytrace(); gl.refractionMapAmount = 100
    gl.ior = 1.5
    sphere name:"CAGlass" radius:30 segments:48 pos:[-70, 0, 60] material:gl
    local pg = GPUPBRMaterial name:"CA PBR Glass" baseColor:(color 255 255 255) roughness:0.0
    try (pg.transmission = 1.0) catch ()
    sphere name:"CAPbr" radius:25 segments:48 pos:[40, -40, 50] material:pg
    local mir = StandardMaterial name:"CA Mirror" diffuse:(color 20 20 20)
    mir.reflectionMapEnable = true; mir.reflectionMap = Raytrace(); mir.reflectionMapAmount = 100
    local cy = cylinder name:"CAMirror" radius:60 height:40 sides:48 sliceOn:true sliceFrom:0 sliceTo:180 pos:[80, 90, 0]
    cy.material = mir
    omniLight name:"CALight" pos:[-40, -60, 300] castShadows:true
    local cam = Targetcamera fov:50 pos:[0, -380, 260] target:(targetObject pos:[0, 10, 20])
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 0
    GPURender.setOption "antialiasing" 2
    GPURender.setOption "causticPhotons" (if CAPhotons != undefined then CAPhotons else 1000000)
    GPURender.setOption "causticRadius" (if CARadius != undefined then CARadius else 0)
    GPURender.setOption "renderOnCPU" (if CACPU == true then 1 else 0)
    local out = GR_TESTS + @"output\"
    for c in #(0, 1) do
    (
        GPURender.setOption "caustics" c
        local t0 = timeStamp()
        local bm = render camera:cam outputSize:[800, 500] vfb:false quiet:true
        local ms = timeStamp() - t0
        local f = out + "caustics_" + c as string + (if CATag != undefined then "_" + CATag else "") + ".png"
        deleteFile f
        bm.filename = f
        save bm
        close bm
        local lg = out + "caustics_" + c as string + (if CATag != undefined then "_" + CATag else "") + "_log.txt"
        deleteFile lg
        copyFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt") lg
        format "caustics_check: caustics % took % ms\n" c ms
    )
    GPURender.setOption "caustics" 0
)
