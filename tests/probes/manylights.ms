-- Many-light sampling: 48 shadowed omni lights of mixed colours and
-- strengths (6 x 8 grid, decay inverse square) over a floor with teapots and
-- boxes, 320x240, GI off. Renders with every light shadow-tested
-- (manyLightPicks 0) and with the default 8 picks, saves both as PNG in
-- tests/output and prints times and the mean difference. Optional globals:
-- MLPicks (default 8), MLAA (antialiasing, default 4), MLKind (#omni,
-- #spot: free spots aimed down, #area: photometric 20x20 rectangles facing
-- down, #trans: omnis, every other one under a translucent floor, #nodecay:
-- dim omnis without decay, so every light reaches every point), MLTag
-- (file name suffix), MLGI (true: GI on, 8 paths), MLGrid ([nx, ny] lights,
-- default [8, 6]; dimmer as the count grows), MLElements (true: Specular and
-- Diffuse elements saved as manylights<tag>_<picks>_<element>.hdr).
(
    resetMaxFile #noPrompt
    seed 7
    local kind = if MLKind != undefined then MLKind else #omni
    local tag = if MLTag != undefined then MLTag else ""
    local fl = plane length:800 width:800 pos:[0, 0, 0]
    fl.material = StandardMaterial name:"ML Grey" diffuse:(color 180 180 180)
    if kind == #trans do
    (
        fl.material.shaderByName = "Translucent Shader"
        fl.material.translucentColor = color 200 200 200
    )
    for i = 1 to 12 do
    (
        local o = if mod i 2 == 0 then teapot radius:18 else box length:30 width:30 height:40
        o.pos = [random -250 250, random -250 250, 0]
        o.material = StandardMaterial diffuse:(color (random 80 230) (random 80 230) (random 80 230))
    )
    local grid = if MLGrid != undefined then MLGrid else [8, 6]
    local nx = grid.x as integer, ny = grid.y as integer
    local dim = 48.0 / (nx * ny)
    for x = 0 to nx - 1 do for y = 0 to ny - 1 do
    (
        local p = [-360 + (x + 0.5) * 720.0 / nx, -270 + (y + 0.5) * 540.0 / ny, random 40 90]
        if kind == #trans and mod (x + y) 2 == 1 do p.z = -p.z
        local c = color (random 100 255) (random 100 255) (random 100 255)
        local m = (random 0.2 2.0) * dim
        case kind of
        (
            #spot: (
                local l = freeSpot pos:p castShadows:true rgb:c multiplier:m
                l.rotation = eulerAngles (random -30 30) (random -30 30) 0
                l.hotspot = 40; l.falloff = 60
                l.attenDecay = 3; l.decayRadius = 40 )
            #area: (
                local l = Free_Light pos:p castShadows:true rgb:c
                try (l.type = #Free_Area) catch (format "manylights: cannot set the area type\n")
                l.light_length = 20; l.light_width = 20
                l.intensity = m * 400 )
            #nodecay: (
                local l = omniLight pos:p castShadows:true rgb:c multiplier:(m * 0.04) )
            default: (
                local l = omniLight pos:p castShadows:true rgb:c multiplier:m
                l.attenDecay = 3     -- inverse square
                l.decayRadius = 40 )
        )
    )
    local cam = Targetcamera fov:60 pos:[0, -520, 380] target:(targetObject pos:[0, 0, 0])
    renderers.current = GPU_Render()
    GPURender.setOption "gi" (if MLGI == true then 1 else 0)
    GPURender.setOption "giPaths" 8
    local re = maxOps.GetCurRenderElementMgr()
    local added = #()
    if MLElements == true do
    (
        for o in geometry do ( o.material.specularLevel = 80; o.material.glossiness = 30 )
        for c in #("Specular", "Diffuse") do
            for rc in RenderElement.classes where stricmp (rc as string) c == 0 do
            ( local e = rc elementName:("ML_" + c); re.AddRenderElement e; append added e )
        re.SetElementsActive true
    )
    GPURender.setOption "antialiasing" (if MLAA != undefined then MLAA else 4)
    GPURender.setOption "noiseThreshold" 0
    GPURender.setOption "denoise" 0
    local out = GR_TESTS + @"output\"
    local bms = #()
    for picks in #(0, (if MLPicks != undefined then MLPicks else 8)) do
    (
        GPURender.setOption "manyLightPicks" picks
        local t0 = timeStamp()
        local ebm = #()
        local bm = if added.count > 0 then render camera:cam outputSize:[320, 240] vfb:false quiet:true renderElements:true renderElementBitmaps:&ebm \
                   else render camera:cam outputSize:[320, 240] vfb:false quiet:true
        for i = 1 to ebm.count where ebm[i] != undefined do
        (
            -- Element images belong to Max: save them as they are.
            local ef = out + "manylights" + tag + "_" + picks as string + "_" + (re.GetRenderElement (i - 1)).elementName + ".hdr"
            deleteFile ef
            ebm[i].filename = ef
            save ebm[i]
        )
        local ms = timeStamp() - t0
        local fname = out + "manylights" + tag + "_" + picks as string + ".png"
        deleteFile fname
        bm.filename = fname
        save bm
        append bms (copy bm)
        close bm
        format "manylights: picks % took % ms\n" picks ms
    )
    local diff = 0.0, mean = 0.0
    for y = 0 to 239 do
    (
        local a = getPixels bms[1] [0, y] 320
        local b = getPixels bms[2] [0, y] 320
        for k = 1 to 320 do
        (
            diff += (b[k].r - a[k].r) + (b[k].g - a[k].g) + (b[k].b - a[k].b)
            mean += a[k].r + a[k].g + a[k].b
        )
    )
    format "manylights: mean all-lights % , mean difference (picks - all) % (% \%)\n" (mean / (320 * 240 * 3)) (diff / (320 * 240 * 3)) (100.0 * diff / mean)
    for b in bms do close b
    GPURender.setOption "manyLightPicks" 8
    for e in added do try (re.RemoveRenderElement e) catch ()
)
