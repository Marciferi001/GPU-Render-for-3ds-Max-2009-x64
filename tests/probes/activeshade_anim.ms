-- More animation for the ActiveShade object cache (run after
-- activeshade_cases.ms with the animated Bend): the noise sphere's radius
-- from an expression controller (grows with the frame), a box whose height
-- is wired to the teapot's Bend angle, and the floor's colour keyed from
-- grey (frame 0) to blue (frame 50).
(
    local c = Float_Expression()
    c.setExpression "20 + F * 0.4"
    $ASNoise.baseObject.radius.controller = c
    local b = box name:"ASBox" length:30 width:30 height:10 pos:[-60, 80, 0]
    b.material = StandardMaterial name:"AS Green" diffuse:(color 60 200 80)
    paramWire.connect $ASTeapot.modifiers[#Bend][#angle] b.baseObject[#height] "angle"
    with animate on
    (
        at time 0 $ASFloor.material.diffuse = color 180 180 180
        at time 50 $ASFloor.material.diffuse = color 60 90 200
    )
    format "activeshade_anim: ready\n"
)
