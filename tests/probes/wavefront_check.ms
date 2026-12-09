-- Wavefront mode against the one-kernel mode: the same frame rendered
-- with GPURender.setOption "wavefront" 0 and 1, with GI on and off, at
-- 1280 x 720. Scene: long_anim.ms's first frame (120 teapots, a sphere, a
-- box, one shadowed light) plus a mirror box and a glass-like sphere
-- (Standard, raytraced reflection / refraction amounts through Raytrace
-- maps) so GI off has branching rays. Prints trace times; saves
-- output\wavefront_<gi>_<mode>.png and the render logs for comparing.
(
    global LAFrames = 1, LASize = [1280, 720], LABlock = undefined, LAScan = false
    resetMaxFile #noPrompt
    seed 3
    local fl = plane length:1200 width:1200
    fl.material = StandardMaterial diffuse:(color 160 160 160)
    for i = 0 to 119 do
    (
        local t = teapot radius:12 segments:6 pos:[-275 + (mod i 12) * 50, -225 + (i / 12) * 50, 0]
        t.material = StandardMaterial diffuse:(color (random 60 230) (random 60 230) (random 60 230)) specularLevel:40
    )
    local mir = StandardMaterial diffuse:(color 40 40 40)
    mir.reflectionMapEnable = true; mir.reflectionMap = Raytrace(); mir.reflectionMapAmount = 80
    box length:20 width:160 height:80 pos:[0, 120, 0] material:mir
    local gl = StandardMaterial diffuse:(color 200 220 255) opacity:100
    gl.refractionMapEnable = true; gl.refractionMap = Raytrace(); gl.refractionMapAmount = 90
    sphere radius:40 segments:48 pos:[-80, -60, 40] material:gl
    omniLight pos:[-300, -300, 400] castShadows:true
    local cam = Targetcamera fov:55 pos:[0, -600, 300] target:(targetObject pos:[0, 0, 0])
    renderers.current = GPU_Render()
    GPURender.setOption "antialiasing" 2
    GPURender.setOption "giPaths" 4
    GPURender.setOption "noiseThreshold" 0
    GPURender.setOption "denoise" 0
    local out = GR_TESTS + @"output\"
    for gi in #(0, 1) do for wf in #(0, 1, 0, 1) do
    (
        GPURender.setOption "gi" gi
        GPURender.setOption "wavefront" wf
        local t0 = timeStamp()
        local bm = render camera:cam outputSize:[1280, 720] vfb:false quiet:true
        local ms = timeStamp() - t0
        local f = out + "wavefront_" + gi as string + "_" + wf as string + ".png"
        deleteFile f
        bm.filename = f
        save bm
        close bm
        local lg = out + "wavefront_" + gi as string + "_" + wf as string + "_log.txt"
        deleteFile lg
        copyFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt") lg
        format "wavefront_check: gi % wavefront % took % ms\n" gi wf ms
    )
    GPURender.setOption "wavefront" 0
)
