-- ActiveShade, more cases: GI off, a textured floor (brick colour map from
-- config.ms, an HDR sky as the environment), and a teapot with a modifier
-- stack (Bend + TurboSmooth). GPU Render (GI off) as production and
-- ActiveShade renderer. Run config.ms first. Then open ActiveShade on the
-- perspective viewport and try:
--   $ASTeapot.modifiers[#Bend].angle = 60     -- modifier edit
--   viewport.setTM (viewport.getTM() * transMatrix [30, 0, 0])   -- pan
(
    resetMaxFile #noPrompt
    local tp = teapot name:"ASTeapot" radius:30 segments:4 pos:[0, 0, 0]
    tp.material = StandardMaterial name:"AS Red" diffuse:(color 200 60 50)
    addModifier tp (Bend angle:0 direction:0 axis:2)
    addModifier tp (TurboSmooth iterations:2)
    local fl = plane name:"ASFloor" length:400 width:400 pos:[0, 0, 0]
    local bmp = Bitmaptexture fileName:(GR_TEX_DIR + "brick01.jpg")
    bmp.coords.U_Tiling = 4; bmp.coords.V_Tiling = 4
    fl.material = StandardMaterial name:"AS Brick" diffuseMap:bmp
    omniLight name:"ASLight" pos:[-100, -120, 160] castShadows:true
    environmentMap = Bitmaptexture fileName:GR_HDR_FILE
    environmentMap.coords.mapping = 0   -- spherical environment
    renderers.current = GPU_Render()
    GPURender.setOption "gi" 0
    renderers.activeShade = renderers.current
    viewport.activeViewport = 4
    viewport.setType #view_persp_user
    max zoomext sel all
    local b = openBitmap (GR_TEX_DIR + "brick01.jpg")
    format "activeshade_more: brick map % x %, % triangles on the teapot\n" b.width b.height (getPolygonCount tp)[1]
    close b
)
