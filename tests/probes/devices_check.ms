-- GPU selection (GPURender.listDevices / setDevices / getDevices): renders
-- one GI frame with each single GPU and with all, saves
-- output\devices_<sel>.png and the log's Trace/Speed lines to
-- output\devices_check.txt, checks that bad selections are refused, and
-- puts the previous selection back.
(
    local out = GR_TESTS + @"output\"
    local f = createFile (out + "devices_check.txt")
    local old = GPURender.getDevices()
    format "devices:\n%" (GPURender.listDevices()) to:f
    format "selection before: %\n" old to:f
    for bad in #("x", "31", "", "0,,1") do
        format "setDevices \"%\" -> %, now %\n" bad (GPURender.setDevices bad) (GPURender.getDevices()) to:f
    GPURender.setDevices old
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
    local n = 0
    for l in filterString (GPURender.listDevices()) "\n" where l.count > 0 and l[1] >= "0" and l[1] <= "9" do n += 1
    local sels = for d = 0 to n - 1 collect (d as string)
    append sels "all"
    for s in sels do
    (
        format "setDevices \"%\" -> %\n" s (GPURender.setDevices s) to:f
        local t0 = timeStamp()
        local bm = render camera:cam outputSize:[960, 540] vfb:false quiet:true
        local ms = timeStamp() - t0
        local img = out + "devices_" + s + ".png"
        deleteFile img
        bm.filename = img; save bm; close bm
        local lg = openFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt")
        while not eof lg do
        (
            local l = readLine lg
            if matchPattern l pattern:"Trace:*" or matchPattern l pattern:"Speed:*" do format "  %\n" l to:f
        )
        close lg
        format "  render % ms\n" ms to:f
    )
    GPURender.setDevices old
    format "selection after: %\n" (GPURender.getDevices()) to:f
    close f
    format "devices_check: done\n"
)
