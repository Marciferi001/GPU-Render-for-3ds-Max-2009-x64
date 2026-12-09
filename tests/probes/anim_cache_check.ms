-- Animation scene cache (objects reused from frame to frame) and the
-- per-frame time report (%TEMP%\gpurender_frames.txt).
--  1. long_anim.ms, 40 frames at 640 x 360 in one render (teapots, a growing
--     sphere, a sliding box, a moving light, a circling camera): compare
--     output\long_anim\la_0000..0039 with output\long_anim_ref40\ (rendered
--     before the cache); the frame report goes to anim_cache_frames_1.txt.
--  2. 400 dense teapots (about 6.5 million triangles) that stay still, the
--     camera moving over 6 frames: from the third frame the export should
--     reuse every teapot. Report: anim_cache_frames_2.txt.
(
    local out = GR_TESTS + @"output\"
    fn copyReport dst =
    (
        deleteFile dst
        copyFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_frames.txt") dst
    )
    global LAFrames = 40, LASize = [640, 360], LABlock = undefined, LAScan = false
    fileIn (GR_TESTS + @"probes\long_anim.ms")
    copyReport (out + "anim_cache_frames_1.txt")

    resetMaxFile #noPrompt
    plane length:800 width:800
    local m = StandardMaterial diffuse:(color 200 90 60)
    for i = 0 to 399 do teapot radius:6 segments:16 pos:[-280 + (mod i 20) * 28, -280 + (i / 20) * 28, 0] material:m
    omniLight pos:[-200, -300, 400] castShadows:true
    local cam = Targetcamera fov:50 pos:[0, -520, 300] target:(targetObject pos:[0, 0, 0])
    animationRange = interval 0 5
    with animate on ( at time 0 cam.pos = [0, -520, 300]; at time 5 cam.pos = [200, -480, 260] )
    renderers.current = GPU_Render()
    local dir = out + @"anim_cache\"
    makeDir dir
    local bm = render camera:cam fromframe:0 toframe:5 outputSize:[640, 360] vfb:false quiet:true outputfile:(dir + "ac_.png")
    close bm
    copyReport (out + "anim_cache_frames_2.txt")
    format "anim_cache_check: done\n"
)
