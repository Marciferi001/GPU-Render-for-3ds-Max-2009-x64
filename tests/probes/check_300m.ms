-- After the build of 27 Dec evening: hair with skin, ink, skin maps, Volume Fog; then all
-- atmospheres together against Scanline, and the full suite.
global MRWhich = #("gpu"), MROnly = #("ink*", "skin*", "sss*", "car*"), M3Last = false
fileIn (GR_TESTS + "probes\\hair_shade.ms")
fileIn (GR_TESTS + "probes\\mtl_refs.ms")
fileIn (GR_TESTS + "probes\\measure_300.ms")
fileIn (GR_TESTS + "probes\\vfog_full.ms")
fileIn (GR_TESTS + "probes\\atmo_last.ms")
global GR_TEX_DIR = GR_TESTS + @"data\cc0\", GR_HDR_FILE = GR_TESTS + @"data\cc0\sky.hdr", GRIsolate = true, GRWorkQueue = false
-- The suite on the other PC (internal testing): GR_REMOTE = the shared folder; switched off again after.
global GR_REMOTE
if GR_REMOTE != undefined do setINISetting ((getDir #plugcfg) + @"\gpurender.ini") "Remote" "folder" GR_REMOTE
try (fileIn (GR_TESTS + "run_all.ms")) catch (format "run_all: %\n" (getCurrentException()))
if GR_REMOTE != undefined do setINISetting ((getDir #plugcfg) + @"\gpurender.ini") "Remote" "folder" ""
format "check_300m: done\n"
