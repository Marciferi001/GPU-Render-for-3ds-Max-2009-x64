-- ActiveShade framing check: renders the active viewport with GPU Render as
-- a production render (Max supplies the view) to output\as_view_prod.png,
-- and prints the viewport's world width, FOV and type (as ActiveShade reads them).
(
    local old = renderers.current
    renderers.current = GPU_Render()
    local bm = render outputSize:[640, 480] vfb:false quiet:true
    bm.filename = GR_TESTS + @"output\as_view_prod.png"; save bm; close bm
    renderers.current = old
    format "activeshade_view: type % fov % worldWidth(origin) % ortho %\n" (viewport.getType()) (viewport.getFOV()) (getViewSize()) (not (viewport.IsPerspView()))
)
