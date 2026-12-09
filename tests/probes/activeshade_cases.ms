-- ActiveShade special cases for the BVH cache: a teapot with a Bend (shape
-- changes), a mirrored teapot (scale -1: exported as world triangles) and a
-- sphere with a 3D Noise map (evaluated per vertex: world triangles), seen
-- from camera ASCam3 in viewport 1. GPU Render (GI off) as production and
-- (a separate instance) as ActiveShade renderer. Open ActiveShade on
-- viewport 1, change things, and compare with ASProd "<name>": a normal
-- render of the same camera to output\as_case_<name>.png.
(
    resetMaxFile #noPrompt
    local tp = teapot name:"ASTeapot" radius:25 segments:8 pos:[0, 0, 0]
    tp.material = StandardMaterial name:"AS Red" diffuse:(color 200 60 50)
    addModifier tp (Bend angle:0 direction:0 axis:2)
    local mt = teapot name:"ASMirror" radius:25 segments:8 pos:[80, 0, 0]
    mt.material = StandardMaterial name:"AS Blue" diffuse:(color 40 120 220)
    mt.scale = [-1, 1, 1]
    local sp = sphere name:"ASNoise" radius:25 segs:32 pos:[-80, 0, 25]
    sp.material = StandardMaterial name:"AS Noise" diffuseMap:(Noise size:10 color1:(color 20 20 20) color2:(color 240 220 120))
    local fl = plane name:"ASFloor" length:400 width:400 pos:[0, 0, 0]
    fl.material = StandardMaterial name:"AS Grey" diffuse:(color 180 180 180)
    omniLight name:"ASLight" pos:[-100, -120, 160] castShadows:true
    local c = Targetcamera name:"ASCam3" fov:45 pos:[0, -300, 160] target:(targetObject pos:[0, 0, 20])
    viewport.activeViewport = 1
    viewport.setCamera c
    renderers.current = GPU_Render()
    renderers.activeShade = GPU_Render()
    format "activeshade_cases: ready\n"
)
