-- Temporal denoising with everything moving: the camera slides sideways,
-- the left lamp moves 200 units (its shadows sweep the floor) and the right
-- lamp dims from 1.0 to 0.4 over frames 0-5. GPU Render with GI renders the
-- frames three ways, as floating-point .hdr files in output\:
--   animmotion_anim_####.hdr  low samples, one animation (temporal filter on)
--   animmotion_one_####.hdr   low samples, each frame on its own
--   animmotion_ref_####.hdr   many samples, each frame on its own, no denoiser
-- tests\probes\animmotion_compare.py (or any HDR reader) compares them.
-- Options: AMStep (how far the left lamp moves per frame, default 40),
-- AMTag (added to the file names, e.g. "_fast").
(
    local outDir = GR_TESTS + @"output\"
    local step = if AMStep == undefined then 40 else AMStep
    local tag = if AMTag == undefined then "" else AMTag
    resetMaxFile #noPrompt
    local grey = StandardMaterial name:"AM Grey" diffuse:(color 180 180 180) specularLevel:0
    for x in #(-160, 0, 160) do ( local b = box width:50 length:50 height:70 pos:[x, 30, 0]; b.material = grey )
    local gr = plane length:500 width:800 pos:[0, 0, 0]; gr.material = grey
    local la = omnilight pos:[-260, -60, 160] multiplier:0.8 castShadows:true
    local lb = omnilight pos:[200, -60, 160] multiplier:0.8 castShadows:true
    local cam = Targetcamera fov:70 pos:[-30, -420, 330] target:(targetObject pos:[0, 0, 0])
    with animate on
    (
        for i = 0 to 5 do at time i
        (
            la.pos = [-260 + step * i, -60, 160]
            lb.multiplier = 0.8 * (1.0 - 0.12 * i)
            cam.pos = [-30 + 12 * i, -420, 330]
        )
    )
    renderers.current = GPU_Render()
    local opts = #("gi", "antialiasing", "giPaths", "denoise")
    local old = for o in opts collect GPURender.getOption o
    GPURender.setOption "gi" 1
    local sz = [192, 112]
    -- low samples
    GPURender.setOption "antialiasing" 1; GPURender.setOption "giPaths" 2; GPURender.setOption "denoise" 1
    render camera:cam fromframe:0 toframe:5 outputSize:sz outputFile:(outDir + "animmotion" + tag + "_anim_.hdr") vfb:false quiet:true
    for i = 0 to 5 do render camera:cam frame:i outputSize:sz outputFile:(outDir + "animmotion" + tag + "_one_000" + i as string + ".hdr") vfb:false quiet:true
    -- reference
    GPURender.setOption "antialiasing" 8; GPURender.setOption "giPaths" 16; GPURender.setOption "denoise" 0
    for i = 0 to 5 do render camera:cam frame:i outputSize:sz outputFile:(outDir + "animmotion" + tag + "_ref_000" + i as string + ".hdr") vfb:false quiet:true
    for k = 1 to opts.count do GPURender.setOption opts[k] old[k]
    format "animmotion: done\n"
)
