-- After check_300k.ms: maps in mental ray's skin materials, units and sun, the heavy scenes and
-- the benchmark saved again for grtest.exe, and 2.1 against 3.0 on this PC.
fileIn (GR_TESTS + "probes\\sss_maps.ms")
fileIn (GR_TESTS + "probes\\units_test.ms")
global GR_SAVE_GRS = #("rs_interior_real", "rs_wax_real", "rs_drink_real", "rs_clouds_real")
try (fileIn (GR_TESTS + "scenes\\realism_test.ms")) catch (format "realism: %\n" (getCurrentException()))
GR_SAVE_GRS = undefined
try (fileIn (GR_TESTS + "probes\\make_bench.ms")) catch (format "bench: %\n" (getCurrentException()))
fileIn (GR_TESTS + "probes\\retest_300j.ms")
format "check_300k2: done\n"
