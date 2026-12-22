-- The work queue (phase 2 of multiple CUDA support): one GI frame rendered
-- (1) the usual way, (2) GPUs through the queue (workQueue 1), (3) GPUs and
-- CPU together (setDevices "all,cpu"), (4) GPU 0 alone through the queue and
-- (5) GPU 0 + CPU (one core left over for the CPU on a 2-core PC). Saves output\queue_<case>.png and the
-- log's Trace / Speed / Work queue lines to output\queue_check.txt; puts the
-- previous GPU selection back.
(
    local out = GR_TESTS + @"output\"
    local f = createFile (out + "queue_check.txt")
    local old = GPURender.getDevices()
    resetMaxFile #noPrompt
    seed 5
    plane length:800 width:800
    for i = 0 to 24 do
    (
        local t = teapot radius:14 segments:8 pos:[-160 + (mod i 5) * 80, -160 + (i / 5) * 80, 0]
        t.material = StandardMaterial diffuse:(color (random 60 230) (random 60 230) (random 60 230))
    )
    omniLight pos:[-200, -250, 350] castShadows:true
    local cam = Targetcamera fov:50 pos:[0, -480, 300] target:(targetObject pos:[0, 0, 0])
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1
    GPURender.setOption "noiseThreshold" 0
    GPURender.setOption "denoise" 0
    local cases = #(#("normal", "all", 0), #("queue", "all", 1), #("cpu", "all,cpu", 0), #("gpu0", "0", 1), #("gpu0cpu", "0,cpu", 0))
    for c in cases do
    (
        GPURender.setDevices c[2]
        GPURender.setOption "workQueue" c[3]
        local t0 = timeStamp()
        local bm = render camera:cam outputSize:[960, 540] vfb:false quiet:true
        local ms = timeStamp() - t0
        local img = out + "queue_" + c[1] + ".png"
        deleteFile img
        bm.filename = img; save bm; close bm
        format "% (devices %, workQueue %): % ms\n" c[1] (GPURender.getDevices()) c[3] ms to:f
        local lg = openFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt")
        while not eof lg do
        (
            local l = readLine lg
            if matchPattern l pattern:"Trace:*" or matchPattern l pattern:"Speed:*" or matchPattern l pattern:"Work queue:*" or matchPattern l pattern:"*fail*" do format "  %\n" l to:f
        )
        close lg
    )
    GPURender.setOption "workQueue" 0
    GPURender.setDevices old
    close f
    format "queue_check: done\n"
)
