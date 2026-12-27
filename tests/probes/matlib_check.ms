-- Every material of scripts\GPURender_Materials.ms on a ball: output\matlib_<n>.png, 10 a picture,
-- and output\matlib.txt with the values read back.
(
    global GRMaterialsBatch = true, grMakeMaterial, grMaterialNames, grObjectSize, bhBase, bhStd, bhSet, bhRender, BHCam, BHOut, BHOnly = #("(none)")
    fileIn (GR_TESTS + "probes\\bug_hunt.ms")
    fileIn (GR_TESTS + "..\\scripts\\GPURender_Materials.ms")
    local out = createFile (GR_TESTS + @"output\matlib.txt"), all = #()
    for g in grMaterialNames() do join all g[2]
    format "% materials\n" all.count to:out
    for n = 0 to (all.count - 1) / 10 do try
    (
        bhBase(); BHCam.pos = [0, -330, 130]; BHCam.target.pos = [0, 10, 10]
        plane length:900 width:900 material:(StandardMaterial diffuseMap:(checker color1:(color 90 90 90) color2:(color 170 170 170)) specularLevel:0)
        omniLight pos:[-160, -220, 260] castShadows:true
        box length:60 width:120 height:2 pos:[60, -40, 200] material:(grMakeMaterial "Glow, daylight")
        for i = 1 to 10 where n * 10 + i <= all.count do
        (
            local b = sphere radius:17 segs:48 pos:[-92 + (mod (i - 1) 5) * 46, 45 - ((i - 1) / 5) * 65, 17]
            local m = grMakeMaterial all[n * 10 + i] size:(grObjectSize b)
            b.material = m
            format "%: rough % metal % trans % sss % absorb %\n" m.name m.roughness m.metallic m.transmission m.sssRadius m.absorptionDistance to:out
        )
        bhSet "gi" 1; bhSet "giPaths" 8; bhSet "antialiasing" 4; bhSet "denoise" 1
        bhRender ("..\\matlib_" + (n as integer) as string) [800, 480] BHCam
    ) catch (format "picture %: %\n" n (getCurrentException()) to:out)
    format "done\n" to:out
    close out
    GRMaterialsBatch = undefined
    format "matlib_check: done\n"
)
