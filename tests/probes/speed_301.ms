-- Heavy scenes and benchmark saved again (fresh renderer), 2.1 against 3.0 on this PC: output\cmp_21_30.txt
fileIn (GR_TESTS + "config.ms"); resetMaxFile #noPrompt; renderers.current = GPU_Render()
global GR_SAVE_GRS = #("rs_interior_real", "rs_wax_real", "rs_drink_real", "rs_clouds_real")
try (fileIn (GR_TESTS + "scenes\\realism_test.ms")) catch (format "realism: %\n" (getCurrentException()))
GR_SAVE_GRS = undefined
try (fileIn (GR_TESTS + "probes\\make_bench.ms")) catch (format "bench: %\n" (getCurrentException()))
fileIn (GR_TESTS + "probes\\retest_300j.ms")
format "speed_301: done\n"
