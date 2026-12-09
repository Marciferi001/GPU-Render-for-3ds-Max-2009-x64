-- Bitmap sequence and node-dependent script controllers for the ActiveShade
-- cache (after activeshade_setup.ms). Writes four 64x64 frames (red, green,
-- blue, yellow) and an IFL holding each for 10 frames, mapped on box ASSeq.
-- Sphere ASMover is keyed x -80 (frame 0) -> 80 (frame 40). ASDepName follows
-- it by a Position_Script that names it ($ASMover, no dependency known to
-- Max); ASDepNode's height comes from a Float_Script with ASMover added as a
-- node variable (a real dependency).
(
    local dir = GR_TESTS + @"output\seq\"
    makeDir dir
    local cols = #(red, green, blue, yellow)
    local ifl = ""
    for i = 1 to 4 do
    (
        local fn0 = "as_seq000" + (i - 1) as string + ".png"
        deleteFile (dir + fn0)
        local b = bitmap 64 64 color:cols[i] filename:(dir + fn0)
        save b
        close b
        ifl += fn0 + " 10\n"
    )
    local f = createFile (dir + "as_seq.ifl")
    format "%" ifl to:f
    close f

    local bt = Bitmaptexture filename:(dir + "as_seq.ifl")
    local s = box name:"ASSeq" length:40 width:40 height:40 pos:[-60, 60, 0]
    s.material = StandardMaterial name:"AS Seq" diffuseMap:bt
    showTextureMap s.material bt true

    local m = sphere name:"ASMover" radius:12 pos:[-80, -70, 12]
    m.material = StandardMaterial name:"AS Green" diffuse:(color 60 200 80)
    with animate on
    (
        at time 0 m.pos = [-80, -70, 12]
        at time 40 m.pos = [80, -70, 12]
    )

    local a = box name:"ASDepName" length:20 width:20 height:20
    a.material = StandardMaterial name:"AS Blue" diffuse:(color 60 90 220)
    local ps = Position_Script()
    ps.script = "[$ASMover.pos.x, -20, 0]"
    a.pos.controller = ps

    local d = box name:"ASDepNode" length:20 width:20 height:20 pos:[60, 60, 0]
    d.material = StandardMaterial name:"AS Yellow" diffuse:(color 230 200 40)
    local fs = Float_Script()
    local ok = try (fs.AddNode "mv" m; true) catch false
    fs.script = if ok then "40 + mv.pos.x / 2" else "40 + $ASMover.pos.x / 2"
    d.baseObject.height.controller = fs

    max zoomext sel all
    sliderTime = 0
    format "activeshade_anim3: ready, node variable %\n" ok
)
