-- Helpers for the scene tests: set GPU Render panel options (through the
-- plugin's GPURender interface) and put them back afterwards.
--   grSet "gi" 1        on/off options take 1 / 0
--   grRestore()         restores everything set since the last restore
--                       (including what a caller such as run_all.ms set)
-- GPURender.optionNames() lists the names.
global grSaved
if grSaved == undefined do grSaved = #()
fn grSet name val =
(
    append grSaved #(name, GPURender.getOption name)
    if not (GPURender.setOption name val) do
        format "GPU Render option % not set (renderer not GPU Render, or unknown name)\n" name
)
fn grRestore =
(
    for i = grSaved.count to 1 by -1 do GPURender.setOption grSaved[i][1] grSaved[i][2]
    grSaved = #()
)
