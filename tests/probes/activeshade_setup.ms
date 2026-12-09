-- ActiveShade test scene: a teapot on a floor with one shadowed light, the
-- perspective view framed on it, and GPU Render assigned as the ActiveShade
-- renderer (production renderer unchanged). Prints whether the assignment
-- took. Then open ActiveShade by hand (Rendering > ActiveShade Floater).
(
    resetMaxFile #noPrompt
    local tp = teapot name:"ASTeapot" radius:30 pos:[0, 0, 0]
    tp.material = StandardMaterial name:"AS Red" diffuse:(color 200 60 50)
    local fl = plane name:"ASFloor" length:400 width:400 pos:[0, 0, 0]
    fl.material = StandardMaterial name:"AS Grey" diffuse:(color 180 180 180)
    omniLight name:"ASLight" pos:[-100, -120, 160] castShadows:true
    renderers.activeShade = GPU_Render()
    format "activeshade_setup: ActiveShade renderer %\n" renderers.activeShade
    viewport.activeViewport = 4
    viewport.setType #view_persp_user
    max zoomext sel all
)
