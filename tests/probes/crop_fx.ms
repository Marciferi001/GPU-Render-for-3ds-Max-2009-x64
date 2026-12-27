-- Lens distortion and fringe alone, bloom alone: the crop against the full picture; output\crop_fx.txt
global BHOnly = #("(none)"), bhScene, bhGi, bhSet, BHCam, BHOut
fileIn (GR_TESTS + "probes\\bug_hunt.ms")
(
    local lg = createFile (GR_TESTS + @"output\crop_fx.txt")
    for q in #(#("none", 0, 0, 0), #("lens", -0.1, 0.01, 0), #("bloom", 0, 0, 0.2)) do
    (
        bhScene(); bhSet "gi" 0; bhSet "denoise" 0; bhSet "antialiasing" 3; bhSet "distortion" 0
        bhSet "lensDistortion" q[2]; bhSet "chromaticAberration" q[3]; bhSet "bloom" q[4]
        viewport.setCamera BHCam
        local f = render outputSize:[320, 240] vfb:false quiet:true outputHDRbitmap:true, g = render outputSize:[320, 240] vfb:false quiet:true outputHDRbitmap:true renderType:#regionCrop region:#(80, 60, 239, 179)
        local s = 0.0, m = 0.0, n = 0
        for y = 8 to g.height - 9 by 2 do
        (
            local a = getPixels f [88, 60 + y] (g.width - 16), b = getPixels g [8, y] (g.width - 16)
            for i = 1 to a.count do ( local d = abs (a[i].g - b[i].g); s += d; n += 1; if d > m do m = d )
        )
        format "% mean % max %\n" q[1] (s / n) m to:lg
        close f; close g
    )
    format "done\n" to:lg; close lg; resetMaxFile #noPrompt
)
