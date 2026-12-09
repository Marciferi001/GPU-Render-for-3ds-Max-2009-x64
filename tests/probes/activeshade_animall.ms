-- All the animation cases for the ActiveShade cache in one scene (no 400
-- teapots): activeshade_cases.ms, the mirrored teapot lifted, the Bend keyed
-- 0 -> 90 over frames 0-50, then activeshade_anim.ms and activeshade_anim2.ms.
(
    fileIn (GR_TESTS + @"probes\activeshade_cases.ms")
    $ASMirror.pos.z = 45
    with animate on at time 50 $ASTeapot.modifiers[#Bend].angle = 90
    fileIn (GR_TESTS + @"probes\activeshade_anim.ms")
    fileIn (GR_TESTS + @"probes\activeshade_anim2.ms")
    sliderTime = 0
    format "activeshade_animall: ready\n"
)
