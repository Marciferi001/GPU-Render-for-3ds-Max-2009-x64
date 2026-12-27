-- How Scanline frames an orthographic camera: the width in pixels of a 40 unit box at
-- several view angles, distances and sizes. output\ortho_fit.txt
(
    local out = createFile (GR_TESTS + @"output\ortho_fit.txt")
    for c in #(#(45, 200, 320, 240), #(90, 200, 320, 240), #(20, 200, 320, 240), #(45, 400, 320, 240), #(45, 200, 640, 240), #(45, 200, 320, 480), #(45, 200, 640, 480)) do
    (
        resetMaxFile #noPrompt
        renderers.current = Default_Scanline_Renderer()
        backgroundColor = black
        box length:40 width:40 height:40 pos:[0, 0, -20] material:(StandardMaterial diffuse:white selfIllumAmount:100)
        local cam = targetCamera pos:[0, -c[2], 0] fov:c[1] target:(targetObject pos:[0, 0, 0])
        cam.orthoProjection = true
        renderWidth = c[3]; renderHeight = c[4]
        local b = render camera:cam outputSize:[c[3], c[4]] vfb:false quiet:true, n = 0, m = 0
        for x = 0 to c[3] - 1 do if (getPixels b [x, c[4] / 2] 1)[1].r > 100 do n += 1
        for y = 0 to c[4] - 1 do if (getPixels b [c[3] / 2, y] 1)[1].r > 100 do m += 1
        close b
        format "fov % dist % size % x %: box % x % pixels\n" c[1] c[2] c[3] c[4] n m to:out
    )
    local l = targetSpot(); l.shadowGenerator = raytraceShadow()
    format "raytraceShadow: %\nshadowMap: %\nareaShadows: %\n" (try (l.shadowGenerator.twoSidedShadows) catch "?") (try ((shadowMap()).twoSidedShadows) catch "?") (try ((Area_Shadows()).twoSidedShadows) catch "?") to:out
    for s in #(raytraceShadow(), shadowMap(), Area_Shadows(), Adv__Ray_Traced(), mental_ray_Shadow_Map()) do ( format "%: %\n" s ((getPropNames s) as string) to:out )
    resetMaxFile #noPrompt
    close out
)
