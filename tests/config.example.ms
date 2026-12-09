-- GPU Render test settings.
-- Copy this file to config.ms (same folder), edit the paths, and run it once
-- per Max session before the tests: fileIn @"<path>\tests\config.ms"
-- config.ms is ignored by git, so your own paths stay private.
global GR_TESTS    = @"C:\gpurender\tests\"     -- this tests folder, with a trailing \
-- The tests' own public-domain maps (data\cc0, made by data\cc0\make_assets.py);
-- point these elsewhere to test with your own brick maps and HDR sky.
global GR_TEX_DIR  = GR_TESTS + @"data\cc0\"     -- folder with brick01.jpg and brick01n.jpg (colour + normal map)
global GR_HDR_FILE = GR_TESTS + @"data\cc0\sky.hdr"   -- an equirectangular HDR sky
