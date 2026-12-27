-- After the 27 Dec evening build: plugin files, smoke settings with comma or point, fire light,
-- many fogs, Campfire and 360 demos. output\check_301.txt, then rows.txt, atmo_last.txt, demos.txt
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
(
    local lg = createFile (GR_TESTS + @"output\check_301.txt")
    for f in (getFiles ((getDir #maxroot) + "plugins\\gpurender*.*")) do format "% % %\n" (filenameFromPath f) (getFileSize f) (getFileModDate f) to:lg
    fn prop k v =
    (
        resetMaxFile #noPrompt; renderers.current = GPU_Render(); backgroundColor = black
        GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0; GPURender.setOption "antialiasing" 2
        omniLight enabled:false
        plane length:300 width:300 material:(StandardMaterial diffuse:(color 180 175 170) specularLevel:0)
        local b = box width:43 length:35 height:90; b.renderable = false
        setUserProp b "gr_volume" ("\"" + GR_TESTS + "data\\smoke_test_0003.grv\"")
        setUserProp b k v
        local c = targetCamera pos:[0, -200, 80] fov:45 target:(targetObject pos:[0, 0, 40])
        local r = render camera:c outputSize:[160, 120] vfb:false quiet:true
        local s = 0.0; for y = 0 to 119 do for p in (getPixels r [0, y] 160) do s += p.r + p.g + p.b
        close r; s / (160 * 120 * 3)
    )
    for k in #("gr_fire", "gr_density") do for v in #("1", "0.5", "0,5", "\"0.5\"", "\"0,5\"", 0.5, "2") do
        try (format "% = % (%): %\n" k v (classOf v) (prop k v) to:lg; flush lg) catch (format "% %: %\n" k v (getCurrentException()) to:lg)
    format "done\n" to:lg; close lg
)
global GR_ROWS2 = true, GR_DEMOS = #("Campfire", "360 degrees")
fileIn (GR_TESTS + "probes\\demos_check.ms")
fileIn (GR_TESTS + "probes\\rows_check.ms")
fileIn (GR_TESTS + "probes\\atmo_last.ms")
