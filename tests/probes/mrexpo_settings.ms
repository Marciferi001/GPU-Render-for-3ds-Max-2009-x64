-- mr Photographic Exposure Control settings, mental ray against GPU Render:
-- daylight_mr.max (mr Sun and Sky, noon), coloured spheres on a grey
-- ground, final gather / GI off. Each case changes one setting from the
-- defaults (EV 15): default (gamma and gammaOnOff are read-only to MAXScript: set in the UI), saturation 0.5 and 1.5, vignetting
-- 2, 5 and 10, unitless physical scale, white point 4000 K. Saves
-- output\mrx_<case>_<mr|gpu>.png; compare with mrexpo_settings.py.
(
    local outDir = GR_TESTS + @"output\"
    loadMaxFile (GR_TESTS + @"scenes\daylight_mr.max") quiet:true
    local d = $Daylight01
    d.controller.Solar_Time = 12.0
    d.sky.Haze = 0.0
    d.sun.on = true
    local gr = plane length:4000 width:4000 pos:[0, 0, 0.5] -- above the scene's own ground (z-fighting)
    gr.material = StandardMaterial name:"MRX Ground" diffuse:(color 120 120 120) specularLevel:0
    local cols = #((color 200 40 40), (color 40 180 40), (color 40 60 200), (color 220 220 220), (color 200 170 60))
    for i = 1 to cols.count do
    (
        local s = sphere radius:30 segs:32 pos:[-160 + (i - 1) * 80, 0, 30]
        s.material = StandardMaterial diffuse:cols[i] specularLevel:0
    )
    local cam = Targetcamera fov:60 pos:[0, -330, 160] target:(targetObject pos:[0, 0, 20])
    local cases = #(#("default", ""), #("sat05", "saturation"), #("sat15", "saturation"),
                    #("vig2", "vignetting"), #("vig5", "vignetting"), #("vig10", "vignetting"), #("unitless", "physical_scale_mode"), #("wp4000", "whitepointKelvin"))
    local vals = #(undefined, 0.5, 1.5, 2.0, 5.0, 10.0, 1, 4000.0)
    local only = if MRXCases != undefined then MRXCases else #{1..cases.count}
    for c = 1 to cases.count where only[c] do
    (
        local ec = mr_Photographic_Exposure_Control exposure_value:15.0
        if vals[c] != undefined do
            try (setProperty ec (cases[c][2] as name) vals[c]) catch (format "mrexpo_settings: cannot set % (%)\n" cases[c][2] (getCurrentException()); continue)
        SceneExposureControl.exposureControl = ec
        for r in #(#mr, #gpu) do
        (
            if r == #gpu then ( renderers.current = GPU_Render(); GPURender.setOption "gi" 0 )
            else ( renderers.current = mental_ray_renderer(); renderers.current.FinalGatherEnable2 = false )
            local f = outDir + "mrx_" + cases[c][1] + "_" + r as string + ".png"
            deleteFile f
            local bm = render camera:cam outputSize:[480, 270] vfb:false quiet:true outputfile:f
            close bm
        )
    )
    format "mrexpo_settings: done\n"
)
