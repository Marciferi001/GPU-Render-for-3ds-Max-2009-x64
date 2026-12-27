-- All checks of the last 3.0 features in one go: new pictures of test_300k, the materials of
-- mtl_refs.ms (GPU only), Volume Fog, the crop effects, units and the southern sun.
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
global MRWhich = #("gpu"), MROnly = undefined, M3Last = false
fileIn (GR_TESTS + "probes\\test_300k.ms")
fileIn (GR_TESTS + "probes\\mtl_refs.ms")
fileIn (GR_TESTS + "probes\\measure_300.ms")
fileIn (GR_TESTS + "probes\\vfog_full.ms")
fileIn (GR_TESTS + "probes\\units_test.ms")
format "check_300k: done\n"
