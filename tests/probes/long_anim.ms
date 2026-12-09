-- Long animation: one render of frames 0..LAFrames-1 (default 300) at
-- 640 x 360 (LASize), as Max renders an animation (temporal denoising on),
-- written to output\long_anim\la_####.png. Scene: 120 teapots (about
-- 500k triangles), a camera circling them, a light moving across, a sphere
-- that grows (changes shape) and a box sliding through (motion blur on), GI
-- on. Memory and time are logged per block (LABlock, see below) to
-- output\long_anim_log.txt.
(
    resetMaxFile #noPrompt
    local n = if LAFrames != undefined then LAFrames else 300
    local sz = if LASize != undefined then LASize else [640, 360]
    seed 3
    local fl = plane length:1200 width:1200
    fl.material = StandardMaterial diffuse:(color 160 160 160)
    for i = 0 to 119 do
    (
        local t = teapot radius:12 segments:6 pos:[-275 + (mod i 12) * 50, -225 + (i / 12) * 50, 0]
        t.material = StandardMaterial diffuse:(color (random 60 230) (random 60 230) (random 60 230)) specularLevel:40
        t.rotation = eulerAngles 0 0 (random 0 360)
    )
    local g = sphere radius:20 segments:32 pos:[0, 0, 60]
    g.material = StandardMaterial diffuse:(color 220 200 60)
    local b = box length:30 width:30 height:30
    b.material = StandardMaterial diffuse:(color 60 120 220)
    local l = omniLight pos:[-400, -300, 300] castShadows:true multiplier:1.2
    local cam = Targetcamera fov:55 pos:[0, -600, 300] target:(targetObject pos:[0, 0, 0])
    animationRange = interval 0 (n - 1)
    with animate on
    (
        at time 0 ( g.radius = 20; b.pos = [-350, 100, 0]; l.pos = [-400, -300, 300] )
        at time (n - 1) ( g.radius = 60; b.pos = [350, 100, 0]; l.pos = [400, -300, 300] )
        for k = 0 to 8 do
            at time ((n - 1) * k / 8) cam.pos = [600 * sin (k * 45), -600 * cos (k * 45), 300]
    )
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1
    GPURender.setOption "giPaths" 4
    GPURender.setOption "antialiasing" 2
    GPURender.setOption "motionBlur" 1
    -- LAScan = true: the same run with Scanline (to tell Max's own memory use from GPU Render's).
    if LAScan == true do renderers.current = Default_Scanline_Renderer()
    -- Max 2009 sends no per-frame callback during a scripted render, so the
    -- animation is rendered in blocks of LABlock frames (default: all at
    -- once) and Max's memory (sysInfo.getMAXMemoryInfo: working set, page
    -- file use, MB) and the GPU's free memory (from the render log) are
    -- logged after each block. Temporal denoising restarts at each block.
    local blk = if LABlock != undefined then LABlock else n
    local logf = GR_TESTS + @"output\long_anim_log.txt"
    deleteFile logf
    local f = createFile logf
    format "lastFrame blockSeconds secondsPerFrame workingSetMB pagefileMB gpuFree\n" to:f
    close f
    local dir = GR_TESTS + (if blk < n then @"output\long_anim_blocks\" else @"output\long_anim\")
    makeDir dir
    local t0 = timeStamp()
    for a = 0 to n - 1 by blk do
    (
        local z = amin #(a + blk - 1, n - 1)
        local tb = timeStamp()
        local rb = render camera:cam fromframe:a toframe:z outputSize:sz vfb:false quiet:true outputfile:(dir + "la_.png")
        close rb     -- the returned bitmap would otherwise stay in memory
        local sec = (timeStamp() - tb) / 1000.0
        local mem = sysInfo.getMAXMemoryInfo()
        local gpuFree = ""
        local lf = openFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt")
        if lf != undefined do
        (
            while not eof lf do ( local ln = readLine lf; if matchPattern ln pattern:"GPU memory*" do gpuFree = substituteString ln " " "_" )
            close lf
        )
        f = openFile logf mode:"a"
        format "% % % % % %\n" z sec (sec / (z - a + 1)) (mem[3] / 1048576.0) (mem[8] / 1048576.0) gpuFree to:f
        close f
    )
    format "long_anim: % frames in % s\n" n ((timeStamp() - t0) / 1000.0)
)
