-- Tiles on the GPU against Scanline: a self-illuminated plane whose colour
-- is a Tiles map, seen from above (full view) and close up (a mortar
-- corner), for each case in TGCases (#(name, property/value pairs...)).
-- Writes output\tilesgpu_<renderer>_<case>_full.tga and _close.tga.
-- Renderer: Scanline, or GPU Render when TGUseGPU = true.
(
    local outDir = GR_TESTS + @"output\"
    local useGpu = TGUseGPU == true
    local cases = TGCases
    if cases == undefined do cases = #(
        #("default", #Horizontal_Count, 4.0, #Line_Shift, 0.5),
        #("rand", #Brick_Color, (color 200 120 80), #Fade_Variance, 0.3, #Color_Variance, 0.5, #Random_Shift, 0.3, #Holes, 10, #Line_Shift, 0.5),
        #("fine", #Horizontal_Count, 12.0, #Vertical_Count, 24.0, #Horizontal_Gap, 0.2, #Vertical_Gap, 0.2, #Line_Shift, 0.25),
        #("rowedit", #Use_Row_Edit, 1, #Per_Row, 2, #Change_Row, 0.5, #Line_Shift, 0.5),
        #("rough", #Edge_Roughness, 0.5, #Line_Shift, 0.5),
        #("tiling", #Line_Shift, 0.5, #UTiling, 3.0, #VTiling, 2.0))
    resetMaxFile #noPrompt
    renderers.current = if useGpu then GPU_Render() else Default_Scanline_Renderer()
    if useGpu do GPURender.setOption "gi" 0
    local pl = plane length:200 width:200 pos:[0, 0, 0] lengthsegs:1 widthsegs:1
    local camFull = Targetcamera fov:45 pos:[0, 0, 241.4] target:(targetObject pos:[0, 0, 0])
    local camClose = Targetcamera fov:3 pos:[-50, -50, 120] target:(targetObject pos:[-50, -50, 0])
    local tag = if useGpu then "gpu" else "scan"
    for c in cases do
    (
        local tl = Tiles Random_Seed:12345   -- new maps get a random seed: fix it so both renderers see one pattern
        for k = 2 to c.count by 2 do
        (
            if c[k] == #UTiling then tl.coords.U_Tiling = c[k + 1]
            else if c[k] == #VTiling then tl.coords.V_Tiling = c[k + 1]
            else if c[k] == #WAngle then tl.coords.W_Angle = c[k + 1]
            else setProperty tl c[k] c[k + 1]
        )
        local m = StandardMaterial name:("TG " + c[1]) selfIllumAmount:100 specularLevel:0 diffuseMap:tl
        pl.material = m
        local bm = render camera:camFull outputSize:[512, 512] vfb:false quiet:true
        bm.filename = outDir + "tilesgpu_" + tag + "_" + c[1] + "_full.tga"; save bm; close bm
        bm = render camera:camClose outputSize:[256, 256] vfb:false quiet:true
        bm.filename = outDir + "tilesgpu_" + tag + "_" + c[1] + "_close.tga"; save bm; close bm
        if useGpu do ( local lg = outDir + "tilesgpu_log_" + c[1] + ".txt"; deleteFile lg; copyFile (sysInfo.tempdir + "gpurender_log.txt") lg )
    )
)
