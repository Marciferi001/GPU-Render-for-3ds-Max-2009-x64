-- Render-time meshes (GetRenderMesh): GPU Render against Scanline.
--  - a plane with a Disp Approx modifier and a Standard material whose
--    Displacement map is a Checker (raised squares);
--  - a box with TurboSmooth set to 0 iterations in the viewport and 2 at
--    render time (Render Iters): should render smooth;
--  - a circle spline with Enable In Renderer on, 6 units thick: should
--    render as a tube.
-- Saves output\disp_gpu.png and disp_scan.png (640 x 360) and the GPU log.
(
    resetMaxFile #noPrompt
    SceneExposureControl.exposureControl = undefined
    local fl = plane length:600 width:600 lengthsegs:1 widthsegs:1 pos:[0, 0, -1]
    fl.material = StandardMaterial diffuse:(color 150 150 150)
    local p = plane name:"DispPlane" length:160 width:160 lengthsegs:4 widthsegs:4 pos:[-120, 0, 0]
    local dm = StandardMaterial name:"Disp" diffuse:(color 200 120 80)
    local ck = Checker()
    ck.coords.U_Tiling = 3; ck.coords.V_Tiling = 3
    dm.displacementMap = ck
    dm.displacementMapEnable = true
    dm.displacementMapAmount = 20
    p.material = dm
    addModifier p (Disp_Approx())
    local b = box name:"SmoothBox" length:70 width:70 height:70 pos:[70, 0, 0]
    b.material = StandardMaterial diffuse:(color 90 160 220)
    local ts = TurboSmooth iterations:0
    ts.useRenderIterations = true
    ts.renderIterations = 2
    addModifier b ts
    local c = circle name:"TubeSpline" radius:40 pos:[190, 0, 30]
    c.render_renderable = true
    c.render_thickness = 6
    c.material = StandardMaterial diffuse:(color 120 200 90)
    omniLight pos:[-200, -300, 400] castShadows:true
    local cam = Targetcamera fov:50 pos:[30, -420, 260] target:(targetObject pos:[30, 0, 10])
    local out = GR_TESTS + @"output\"
    for r in #(#gpu, #scan) do
    (
        renderers.current = if r == #gpu then GPU_Render() else Default_Scanline_Renderer()
        local bm = render camera:cam outputSize:[640, 360] vfb:false quiet:true
        local f = out + "disp_" + r as string + ".png"
        deleteFile f
        bm.filename = f
        save bm
        close bm
    )
    local lg = out + "disp_gpu_log.txt"
    deleteFile lg
    copyFile ((systemTools.getEnvVariable "TEMP") + @"\gpurender_log.txt") lg
    format "displacement_check: done\n"
)
