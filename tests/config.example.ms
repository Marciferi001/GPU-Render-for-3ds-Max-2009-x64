-- GPU Render test settings.
-- Copy this file to config.ms (same folder), edit the paths, and run it once
-- per Max session before the tests: fileIn @"<path>\tests\config.ms"
-- config.ms is ignored by git, so your own paths stay private.
global GR_TESTS    = @"C:\gpurender\tests\"     -- this tests folder, with a trailing \
global GR_TEX_DIR  = @"C:\textures\"            -- folder with brick01.jpg and brick01n.jpg (colour + normal map)
global GR_HDR_FILE = @"C:\textures\sky.hdr"     -- any equirectangular HDR sky
