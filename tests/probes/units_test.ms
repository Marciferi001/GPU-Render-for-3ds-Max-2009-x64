-- Photometric lights in centimetres, inches and metres, and the sun in the southern half,
-- against Scanline. The system unit is set back at the end. output\units_test.txt
if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
global GR_SUNONLY
(
    local lg = createFile (GR_TESTS + @"output\units_test.txt")
    fn pic c nm =
    (
        local r = #()
        for w in #("scan", "gpu") do
        (
            renderers.current = if w == "scan" then Default_Scanline_Renderer() else GPU_Render()
            if w == "gpu" do ( GPURender.setOption "gi" 0; GPURender.setOption "denoise" 0; GPURender.setOption "antialiasing" 3 )
            local f = GR_TESTS + @"output\bh\u_" + nm + "_" + w + ".png"
            if doesFileExist f do deleteFile f
            local b = render camera:c outputSize:[160, 120] vfb:false quiet:true outputHDRbitmap:true outputfile:f
            local s = 0.0, n = 0
            for y = 0 to 119 by 3 do for p in (getPixels b [0, y] 160) do ( s += p.g; n += 1 )
            append r (s / n); close b
        )
        r
    )
    resetMaxFile #noPrompt
    local oldT = units.systemType, oldS = units.systemScale
    for u in (if GR_SUNONLY == true then #() else #(#(#inches, 1.0, 39.3701), #(#centimeters, 1.0, 100.0), #(#millimeters, 1.0, 1000.0), #(#meters, 1.0, 1.0), #(#centimeters, 2.0, 50.0))) do try
    (
        units.systemType = u[1]; units.systemScale = u[2]
        resetMaxFile #noPrompt
        units.systemType = u[1]; units.systemScale = u[2]
        local k = u[3]     -- scene units per metre
        backgroundColor = black
        plane length:(10 * k) width:(10 * k) material:(StandardMaterial diffuse:(color 180 180 180) specularLevel:0)
        box length:k width:k height:k pos:[k, 0, 0] material:(StandardMaterial diffuse:(color 200 80 60) specularLevel:0)
        local l = Free_Light pos:[-k, -k, 2.5 * k] castShadows:true
        l.shadowGenerator = raytraceShadow()
        l.intensityType = 1; l.intensity = 12000.0
        local c = targetCamera pos:[0, -7 * k, 4 * k] fov:45 target:(targetObject pos:[0, 0, 0.3 * k])
        local r = pic c ("unit_" + (u[1] as string) + (u[2] as integer) as string)
        format "% x% scan % gpu %\n" u[1] u[2] r[1] r[2] to:lg; flush lg
    ) catch (format "% %\n" u (getCurrentException()) to:lg)
    units.systemType = oldT; units.systemScale = oldS
    resetMaxFile #noPrompt
    units.systemType = oldT; units.systemScale = oldS
    format "units back: % x%\n" units.systemType units.systemScale to:lg
    try
    (
        loadMaxFile (GR_TESTS + @"scenes\daylight_ies.max") quiet:true useFileUnits:true
        local d = $Daylight01
        format "controller % %\n" d.controller (getPropNames d.controller) to:lg
        delete geometry
        plane length:400 width:400 material:(StandardMaterial diffuse:(color 180 180 180) specularLevel:0)
        box length:40 width:40 height:60 material:(StandardMaterial diffuse:(color 200 80 60) specularLevel:0)
        d.sky.on = false; format "sun % on % mult %\n" (classOf d.sun) d.sun.on d.sun.multiplier to:lg
        SceneExposureControl.exposureControl = undefined; SceneRadiosity.radiosity = undefined
        -- (its own sun's brightness is locked by the system: a free IES Sun in the same place)
        local free = IES_Sun(); free.multiplier = 1000.0; free.castShadows = true
        local c = targetCamera pos:[0, -250, 300] fov:45 target:(targetObject pos:[0, 0, 0])
        for la in #(47.0, 0.0, -35.0, -70.0) do for tm in #(9.0, 12.0, 16.0) do
        (
            d.controller.latitude = la; d.controller.Solar_Time = tm; free.transform = d.transform
            local r = pic c ("sun" + ((la as integer) as string) + "_" + ((tm as integer) as string))
            format "latitude % time % sun from % scan % gpu %\n" la tm (d.transform.row3) r[1] r[2] to:lg; format "   sun mult %\n" free.multiplier to:lg; flush lg
        )
    ) catch (format "sun: %\n" (getCurrentException()) to:lg)
    resetMaxFile #noPrompt
    units.systemType = oldT; units.systemScale = oldS
    format "units now: % x%\ndone\n" units.systemType units.systemScale to:lg
    close lg
)
