if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- The bug hunt's third round: a stopped render continued after changes, the ocean and
-- converter scripts, Hair and Fur, Lens Effects, the last map slots. Results as in
-- bug_hunt.ms (output\bh, bug_hunt.txt).   global BH3Only = #("cont_*")
global BH3Only
global BHOnly = #("(none)")
fileIn (GR_TESTS + "probes\\bug_hunt.ms")
fn b3Pick p = ( local r = BH3Only == undefined; if not r do for q in BH3Only where matchPattern p pattern:q do r = true; r )
fn b3Mean f = ( local b = openBitMap f, m = 0.0, n = 0; for y = 0 to b.height - 1 by 4 do for p in (getPixels b [0, y] b.width) do ( m += p.value; n += 1 ); close b; m / n )
fn b3Diff f g = ( local a = openBitMap f, b = openBitMap g, m = 0.0, n = 0
    if a.width == b.width and a.height == b.height do for y = 0 to a.height - 1 by 2 do ( local p = getPixels a [0, y] a.width, q = getPixels b [0, y] b.width
        for x = 1 to p.count do ( m += abs (p[x].value - q[x].value); n += 1 ) )
    close a; close b; if n == 0 then -1 else m / n )
fn b3Run nm fun = if b3Pick nm do
(
    bhLog ("> " + nm)
    try ( fun nm ) catch ( bhLog ("  ERROR: " + (getCurrentException())) )
    bhLog ("  Max " + (((sysInfo.getMAXMemoryInfo())[3] / 1048576) as string) + " MB")
    gc light:true
)
fn b3Out s = BHOut + s + ".png"

-- Stopped after 2 s, one thing changed, continued: must equal a fresh render of the changed scene.
fn b3Slow = ( bhScene(); bhGi(); bhSet "giPaths" 32; bhSet "antialiasing" 6; bhSet "giBounces" 4 )
fn b3Change k =
(
    if k == 1 do $BHBall.pos.x -= 20
    if k == 2 do $BHLight.multiplier = 0.5
    if k == 3 do $BHBox.material.diffuse = color 230 200 40
    if k == 4 do BHCam.pos.x += 60
    if k == 5 do bhSet "exposure" 1.0
    if k == 6 do backgroundColor = color 160 60 60
    if k == 7 do $BHBox.isHidden = true
)
fn b3Cont nm =
(
    local k = (substring nm 6 -1) as integer
    b3Slow(); bhSet "continueRender" 1; bhSet "timeLimit" 2
    bhRender (nm + "_stopped") [640, 480] BHCam
    b3Change k; bhSet "timeLimit" 0
    local t = bhRender nm [640, 480] BHCam
    bhSet "continueRender" 0
    local t2 = bhRender (nm + "_ref") [640, 480] BHCam
    bhLog ("  continued " + t as string + " s, in one go " + t2 as string + " s, mean " + (b3Mean (b3Out nm)) as string + " / " + (b3Mean (b3Out (nm + "_ref"))) as string + ", difference " + (b3Diff (b3Out nm) (b3Out (nm + "_ref"))) as string)
)
for i = 0 to 7 do b3Run ("cont_" + i as string) b3Cont

-- Ocean: no wind, storm, animated, undone.
fn b3Ocean nm =
(
    fileIn (GR_TESTS + "..\\scripts\\GPURender_Ocean.ms")
    for w in #(0.0, 8.0, 60.0) do
    (
        bhBase()
        local n0 = objects.count
        undo "ocean" on ( grMakeOcean size:2000.0 segs:60 wind:w )
        local o = objects[objects.count], bb = o.max.z - o.min.z
        directionalLight pos:[300, -300, 400] target:(targetObject pos:[0, 0, 0])
        local c = targetCamera pos:[0, -900, 200] fov:45 target:(targetObject pos:[0, 0, 0])
        bhRender (nm + "_" + (w as integer) as string) [320, 240] c
        bhLog ("  wind " + w as string + ": " + o.name + ", height " + bb as string + ", mean " + (b3Mean (b3Out (nm + "_" + (w as integer) as string))) as string)
    )
)
b3Run "ocean" b3Ocean

-- The converter on every material type, and undo.
fn b3Convert nm =
(
    fileIn (GR_TESTS + "..\\scripts\\GPURender_ConvertMaterials.ms")
    with undo off ( bhScene() )
    local mats = #(StandardMaterial(), MultiMaterial numsubs:3, Blend(), DoubleSided(), TopBottom(), Shellac(), CompositeMaterial(), RaytraceMaterial(), MatteShadow(), Architectural(), GPUPBRMaterial())
    try (append mats (Arch___Design__mi())) catch ()
    local objs = #()
    with undo off
    (
        for i = 1 to mats.count do append objs (sphere radius:10 segs:12 pos:[-150 + i * 25, 60, 10] material:mats[i])
        append objs (sphere radius:10 segs:12 pos:[150, 60, 10])
    )
    undo "convert" on ( grConvertObjects objs quiet:true )
    bhLog ("  converted: " + (for o in objs collect (classOf o.material) as string) as string)
    bhRender nm [320, 240] BHCam
    max undo
    bhLog ("  after undo: " + (for o in objs collect (classOf o.material) as string) as string)
)
b3Run "convert" b3Convert

-- Hair as geometry: one, two and an instanced hairy ball, hidden hair.
fn b3Hair nm =
(
    bhBase()
    plane length:600 width:600 material:(bhStd (color 100 130 90))
    omniLight pos:[-120, -160, 200] castShadows:true
    local s = sphere name:"BHBall" radius:25 segs:24 pos:[-45, 0, 25] material:(bhStd (color 190 120 80)), h = HairMod()
    addModifier s h; try (h.HairCount = 1500) catch ()
    select s; max modify mode; completeRedraw(); max create mode; clearSelection()
    if nm == "hair_two" do ( local s2 = copy s; s2.pos.x = 45 )
    if nm == "hair_instance" do ( local s2 = instance s; s2.pos.x = 45 )
    if nm == "hair_hidden" do ( local s2 = copy s; s2.pos.x = 45; s2.isHidden = true )
    if numEffects == 0 do addEffect (HairEffect())
    (getEffect 1).hairMode = 2
    bhRender nm [320, 240] BHCam
    renderers.current = Default_Scanline_Renderer()
    bhRender (nm + "_scan") [320, 240] BHCam
    bhLog ("  difference to Scanline " + (b3Diff (b3Out nm) (b3Out (nm + "_scan"))) as string)
    while numEffects > 0 do deleteEffect 1
)
for n in #("hair_one", "hair_two", "hair_instance", "hair_hidden") do b3Run n b3Hair

-- Changed maps and lights during an animation, one frame after the other in one go.
fn b3Anim nm =
(
    bhScene(); animationRange = interval 0 9
    with animate on ( at time 9 ( $BHBall.radius = 40; $BHBox.pos.z = 60; $BHBox.material.diffuse = color 240 220 60 ) )
    $BHBox.visibility = bezier_float(); 
    with animate on ( at time 4 $BHBox.visibility = true; at time 5 $BHBox.visibility = false )
    render camera:BHCam outputSize:[320, 240] vfb:false quiet:true fromFrame:0 toFrame:9 outputFile:(BHOut + nm + "_.png")
    local worst = 0.0
    for t in #(9, 5, 3, 0) do
    (
        sliderTime = t; local r = nm + "_single" + t as string; bhRender r [320, 240] BHCam
        local num = "000" + t as string, d = b3Diff (b3Out r) (BHOut + nm + "_" + num + ".png")
        bhLog ("  frame " + t as string + ": difference to the animation " + d as string)
    )
    sliderTime = 0
)
b3Run "anim_cache" b3Anim
bhLog "round 3 done"
format "bug_hunt3: done\n"
