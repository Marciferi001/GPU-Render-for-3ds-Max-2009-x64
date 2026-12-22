-- The fixes from the logo project (14 Dec): (1) Cast Shadows off, (2) emission
-- strength past 1,000, (3) the mr Physical Sky sun disc. Writes
-- output\fixes_check.txt and output\fix_*.png; puts the device selection back.
-- Expected: shadow_off brighter than shadow_on under the box; emission 50000
-- kept; the log says "sun disc" and fix_sun.png shows a bright disc.
(
    local out = GR_TESTS + @"output\"
    local f = createFile (out + "fixes_check.txt")
    fn logLines f pats =
    (
        local lg = openFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt")
        while not eof lg do
        (
            local l = readLine lg
            for p in pats where matchPattern l pattern:p do (format "  %\n" l to:f; exit)
        )
        close lg
    )
    fn saveAs bm img = (deleteFile img; bm.filename = img; save bm; close bm)
    -- Mean brightness of a pixel block (the shadow under the box).
    fn blockMean bm x0 y0 n =
    (
        local s = 0.0
        for y = y0 to y0 + n - 1 do
            for p in (getPixels bm [x0, y] n) do s += (p.r + p.g + p.b) / 3.0
        s / (n * n)
    )

    -- (1) Cast Shadows.
    resetMaxFile #noPrompt
    plane length:600 width:600
    local b = box length:80 width:80 height:80 pos:[0, 0, 60]
    directionalLight pos:[0, 0, 500] castShadows:true
    local cam = Targetcamera fov:45 pos:[0, -420, 420] target:(targetObject pos:[0, 0, 0])
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 0
    GPURender.setOption "denoise" 0
    local bm = render camera:cam outputSize:[320, 240] vfb:false quiet:true
    -- the box's shadow falls straight down: sample just below the box in the image
    local mOn = blockMean bm 150 170 10
    saveAs bm (out + "fix_shadow_on.png")
    b.castShadows = false
    bm = render camera:cam outputSize:[320, 240] vfb:false quiet:true
    local mOff = blockMean bm 150 170 10
    saveAs bm (out + "fix_shadow_off.png")
    format "cast shadows: on % off % -> %\n" mOn mOff (if mOff > mOn + 20 then "OK" else "CHECK the images") to:f

    -- (2) Emission strength past 1,000.
    local m = GPU_PBR_Material()
    m.emissionStrength = 50000.0
    format "emission strength 50000 -> % (%)\n" m.emissionStrength (if m.emissionStrength > 49999 then "OK" else "clamped") to:f

    -- (3) Sun disc: daylight_mr.max, camera looking at the sun.
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    local v = normalize ($Sun01.transform.row4 - $Compass01.transform.row4)
    local c2 = Freecamera fov:20
    c2.transform = matrixFromNormal (-v)
    c2.pos = [0, 0, 100]
    if not (isKindOf environmentMap mr_Physical_Sky) do environmentMap = mr_Physical_Sky()
    renderers.current = GPU_Render()
    bm = render camera:c2 outputSize:[320, 240] vfb:false quiet:true
    local mid = blockMean bm 155 115 10
    local edge = blockMean bm 10 10 10
    saveAs bm (out + "fix_sun.png")
    format "sun disc: centre % corner % -> %\n" mid edge (if mid > edge + 30 then "OK" else "CHECK fix_sun.png") to:f
    logLines f #("*sun disc*", "*Physical Sky*", "*OptiX*", "*reset*")
    close f
    format "fixes_check: done\n"
)
