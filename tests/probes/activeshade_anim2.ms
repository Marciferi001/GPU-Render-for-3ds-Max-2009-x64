-- Script controller and animated maps for the ActiveShade cache (after
-- activeshade_anim.ms): a box whose width comes from a script controller
-- (grows with the frame), a Checker map on ASBox with colour 2 keyed from
-- red (frame 0) to blue (frame 50), and the noise sphere's Noise phase keyed
-- from 0 to 5.
(
    local b = box name:"ASScript" length:20 width:20 height:20 pos:[60, 90, 0]
    b.material = StandardMaterial name:"AS White" diffuse:(color 230 230 230)
    local sc = Float_Script()
    sc.script = "20 + (currentTime as float) / TicksPerFrame"
    b.baseObject.width.controller = sc
    local ck = Checker color1:white color2:red
    ck.coords.U_Tiling = 4; ck.coords.V_Tiling = 4
    $ASBox.material.diffuseMap = ck
    local nz = $ASNoise.material.diffuseMap
    with animate on
    (
        at time 0 ( ck.color2 = red; nz.phase = 0.0 )
        at time 50 ( ck.color2 = blue; nz.phase = 5.0 )
    )
    format "activeshade_anim2: ready\n"
)
