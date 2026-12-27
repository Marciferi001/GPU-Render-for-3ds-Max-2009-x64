-- After check_301.ms: the Campfire picture, heavy scenes and benchmark saved again, 2.1 against 3.0
-- on this PC (output\cmp_21_30.txt), then the full suite.
global GR_DEMOS = #("Campfire")
fileIn (GR_TESTS + "probes\\demos_check.ms")
fileIn (GR_TESTS + "probes\\speed_301.ms")
global GR_TEX_DIR = GR_TESTS + @"data\cc0\", GR_HDR_FILE = GR_TESTS + @"data\cc0\sky.hdr", GRIsolate = true, GRWorkQueue = false
fileIn (GR_TESTS + "run_all.ms")
