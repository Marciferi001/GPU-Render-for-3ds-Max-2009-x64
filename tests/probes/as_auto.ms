-- ActiveShade by script: starts it in viewport 1 (activeshade_cases.ms), then changes
-- the scene step by step from a timer (watch the window; nothing is saved).
fileIn (GR_TESTS + "probes\\activeshade_cases.ms")
$ASMirror.scale = [-1, 1, 1]
clearUndoBuffer()
global ASAStep = 0, ASARoll
rollout ASARoll "ActiveShade test"
(
    timer tm interval:6000
    on tm tick do
    (
        try
        (
            case ASAStep of
            (
                0: ( $ASTeapot.modifiers[1].angle = 45 )
                1: ( $ASMirror.pos.y += 40; $ASMirror.isHidden = false )
                2: ( $ASNoise.isHidden = true )
                3: ( $ASNoise.isHidden = false; $ASNoise.material = GPUPBRMaterial baseColor:(color 240 200 60) metallic:1.0 roughness:0.2 )
                4: ( $ASLight.multiplier = 0.5; $ASLight.pos.x = 100 )
                5: with undo off ( box name:"ASBox" length:20 width:20 height:60 pos:[0, -70, 0] material:(StandardMaterial diffuse:green) )
                6: ( $ASMirror.isHidden = true )
                7: ( $ASMirror.isHidden = false )      -- (undo from a timer breaks MAXScript itself: try Ctrl+Z by hand)
                8: ( $ASCam3.pos.x = 80 )
                9: ( $ASTeapot.material.diffuse = color 40 200 60 )
            )
            format "as_auto step %\n" ASAStep
        ) catch (format "as_auto step % ERROR %\n" ASAStep (getCurrentException()))
        ASAStep += 1
        if ASAStep > 11 do tm.active = false
    )
)
format "as_auto: start ActiveShade in viewport 1, then: createDialog ASARoll\n"
