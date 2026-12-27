-- Maps in the skin material, and the corrected materials again, for after the next build:
-- fileIn (GR_TESTS + "probes\\check_300l.ms")
global MRWhich = #("scan", "mr", "gpu"), MROnly = #("ink*", "skin*", "sss*", "car*", "ad_aniso*", "ad_frost", "ad_glass"), GR_SUNONLY = false, M3Last = false
fileIn (GR_TESTS + "probes\\mtl_refs.ms")
fileIn (GR_TESTS + "probes\\measure_300.ms")
fileIn (GR_TESTS + "probes\\vfog_full.ms")
fileIn (GR_TESTS + "probes\\test_300k.ms")
format "check_300l: done\n"
