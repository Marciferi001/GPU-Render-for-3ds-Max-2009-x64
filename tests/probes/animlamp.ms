-- One lamp dimming in an animation (temporal denoising check): two grey
-- boxes on a grey ground, each lit by its own omni (far attenuation keeps
-- them apart); the right lamp's multiplier is keyed 1, 0.8, 0.6, 0.45, 0.3
-- on frames 0-4. GPU Render with GI renders frames 0-4 as one animation and
-- again one frame at a time; each frame's left and right half averages (green)
-- go to output\animlamp.txt. The two should agree: the animation must not lag.
(
    local outDir = GR_TESTS + @"output\"
    resetMaxFile #noPrompt
    local f = createFile (outDir + "animlamp.txt")
    try
    (
        local grey = StandardMaterial name:"AL Grey" diffuse:(color 180 180 180) specularLevel:0
        for x in #(-150, 150) do ( local b = box width:80 length:80 height:80 pos:[x, 0, 0]; b.material = grey )
        local gr = plane length:400 width:700 pos:[0, 0, 0]; gr.material = grey
        local la = omnilight pos:[-150, 0, 200] multiplier:1.0 useFarAtten:true farAttenStart:200 farAttenEnd:330
        local lb = omnilight pos:[150, 0, 200] multiplier:1.0 useFarAtten:true farAttenStart:200 farAttenEnd:330
        local vals = #(1.0, 0.8, 0.6, 0.45, 0.3)
        with animate on ( for i = 0 to 4 do at time i lb.multiplier = vals[i + 1] )
        local cam = Targetcamera fov:60 pos:[0, -1, 600] target:(targetObject pos:[0, 0, 0])
        renderers.current = GPU_Render(); GPURender.setOption "gi" 1
        render camera:cam fromframe:0 toframe:4 outputSize:[128, 64] outputFile:(outDir + "animlamp_anim_.tga") vfb:false quiet:true
        for i = 0 to 4 do render camera:cam frame:i outputSize:[128, 64] outputFile:(outDir + "animlamp_one_000" + i as string + ".tga") vfb:false quiet:true
        for i = 0 to 4 do
        (
            format "frame % lamp % " i vals[i + 1] to:f
            for m in #("anim", "one") do
            (
                local bm = openBitmap (outDir + "animlamp_" + m + "_000" + i as string + ".tga")
                local sl = 0.0, sr = 0.0
                for y = 0 to 63 do ( local row = getPixels bm [0, y] 128; for x = 1 to 128 do if x <= 64 then sl += row[x].g else sr += row[x].g )
                format "% left % right % " m (sl / 4096) (sr / 4096) to:f
                close bm
            )
            format "\n" to:f
        )
    )
    catch ( format "animlamp: %\n" (getCurrentException()) to:f; format "animlamp: %\n" (getCurrentException()) )
    close f
)
