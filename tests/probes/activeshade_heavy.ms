-- ActiveShade load test: GPU Render with GI on as the ActiveShade renderer
-- (shares the production renderer's settings), plus 400 teapots (about
-- 400k triangles) around the test scene. Reopen ActiveShade afterwards.
-- ASLogCopy "<name>": copies the last GPU Render log to output\as_<name>_log.txt.
(
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 1
    renderers.activeShade = renderers.current
    for i = 0 to 19 do for j = 0 to 19 do
    (
        local t = teapot radius:6 segments:8 pos:[-190 + i * 20, -190 + j * 20, 0]
        t.material = $ASTeapot.material
    )
    format "activeshade_heavy: % objects\n" objects.count
)
