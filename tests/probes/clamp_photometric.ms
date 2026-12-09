-- Firefly clamp with photometric light: a default Free_Light (point) 100
-- units over a grey floor, GPU Render with GI off and on (no exposure
-- control). Prints the brightest floor value of each; with GI on it should
-- not be cut to the clamp.
(
    resetMaxFile #noPrompt
    local fl = plane length:600 width:600 pos:[0, 0, 0]
    fl.material = StandardMaterial name:"CP Grey" diffuse:(color 180 180 180) specularLevel:0
    Free_Light name:"CPLight" pos:[0, 0, (if CPHeight != undefined then CPHeight else 100)]
    local cam = Targetcamera fov:60 pos:[0, -250, 200] target:(targetObject pos:[0, 0, 0])
    SceneExposureControl.exposureControl = undefined
    renderers.current = GPU_Render()
    for gi in #(0, 1) do
    (
        GPURender.setOption "gi" gi
        local bm = render camera:cam outputSize:[160, 120] vfb:false outputHDRbitmap:true quiet:true
        local mx = 0.0
        for y = 0 to 119 do for p in (getPixels bm [0, y] 160) do mx = amax #(mx, p.r / 255.0)
        format "clamp_photometric: gi % brightest %\n" gi mx
        close bm
    )
)
