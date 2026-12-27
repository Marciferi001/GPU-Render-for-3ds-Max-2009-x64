if GR_TESTS == undefined do throw "GPU Render tests: run tests\\config.ms first (see tests/README.md)"
-- The bug hunt's fourth round: the rows still open on 27 Dec. Results as in bug_hunt3.ms
-- (output\bh, log output\bh\bug_hunt4.txt).   global BH4Only = #("mem_*")
global BH4Only, BHCam, BHOut, bhBase, bhScene, bhGi, bhStd, bhPbr, bhSet, bhRender, bhWarnings, bhGlassBox, b3Diff, b3Mean
global BHOnly = #("(none)")
fileIn (GR_TESTS + "probes\\bug_hunt.ms")
fn b4Log s = ( local f = openFile (BHOut + "bug_hunt4.txt") mode:"a"; format "%\n" s to:f; close f )
close (createFile (BHOut + "bug_hunt4.txt"))
fn b3Mean f = ( local b = openBitMap f, m = 0.0, n = 0; for y = 0 to b.height - 1 by 2 do for p in (getPixels b [0, y] b.width) do ( m += p.value; n += 1 ); close b; m / n )
fn b3Diff f g = ( local a = openBitMap f, b = openBitMap g, m = 0.0, n = 0
    for y = 0 to a.height - 1 by 2 do ( local p = getPixels a [0, y] a.width, q = getPixels b [0, y] b.width; for x = 1 to p.count do ( m += abs (p[x].value - q[x].value); n += 1 ) )
    close a; close b; m / n )
fn b4P n = BHOut + n + ".png"
fn b4R n = ( local t = bhRender n [320, 240] BHCam; b4Log ("  " + n + ": " + t as string + " s, mean " + (try (b3Mean (b4P n)) catch ("?")) as string); t )
fn b4Scan n = ( renderers.current = Default_Scanline_Renderer(); b4R (n + "_scan"); b4Log ("  difference to Scanline " + (b3Diff (b4P n) (b4P (n + "_scan"))) as string) )
fn b4Run nm f = ( local go = BH4Only == undefined; if not go do for q in BH4Only where matchPattern nm pattern:q do go = true
    if go do ( b4Log ("> " + nm); try ( f nm ) catch ( b4Log ("  ERROR " + (getCurrentException())) ); b4Log ("  Max " + ((sysInfo.getMAXMemoryInfo())[3] / 1048576) as string + " MB"); gc light:true ) )

-- White things in an even white sky disappear (128 everywhere).
fn b4Furnace nm = ( bhBase(); bhGi(); bhSet "giBounces" 8; bhSet "giMaxBounces" 32; bhSet "giPaths" 32; backgroundColor = color 128 128 128
    omniLight enabled:false pos:[0, 0, 500]
    environmentMap = Gradient color1:(color 128 128 128) color2:(color 128 128 128) color3:(color 128 128 128)
    environmentMap.coordinates.mappingType = 1; environmentMap.coordinates.mapping = 0
    local ms = #(bhPbr white rough:1.0, bhPbr white metal:1.0 rough:0.05, bhPbr white metal:1.0 rough:0.7, bhPbr white rough:0.3, bhPbr white rough:0.0 trans:1.0)
    for i = 1 to 5 do sphere radius:20 segs:32 pos:[-96 + (i - 1) * 48, 0, 20] material:ms[i]
    b4R nm )
b4Run "furnace" b4Furnace

fn b4Inst nm = ( bhBase(); BHCam.pos = [150, -200, 160]; BHCam.target.pos = [150, 200, 0]; local s = sphere radius:1.2 segs:12 pos:[0, 0, 1.2] material:(bhStd (color 190 120 60)); plane length:600 width:600 material:(bhStd (color 120 130 140)); omniLight pos:[-120, -160, 200] castShadows:true
    local t0 = timeStamp(); local row = #(s)
    with undo off with redraw off
    (
        for i = 1 to 99 do ( local c = instance s; c.pos = [i * 3, 0, 1.2]; append row c )
        for k = 1 to 29 do ( local nn; maxOps.cloneNodes row offset:[0, k * 5, 0] cloneType:#instance newNodes:&nn )
    )
    b4Log ("  3,000 copies made in " + ((timeStamp() - t0) / 1000.0) as string + " s"); for k = 1 to 3 do b4R (nm + "_" + k as string)
    completeRedraw(); b4R (nm + "_redrawn"); renderers.current = Default_Scanline_Renderer(); for k = 1 to 3 do b4R (nm + "_scan" + k as string)
    deleteFile (BHOut + "inst_log.txt"); copyFile (sysInfo.tempdir + "gpurender_log.txt") (BHOut + "inst_log.txt") )

fn b4LightsAnim nm = ( bhScene(); $BHLight.multiplier = 0.05; for i = 1 to 60 do omniLight pos:[(random -200 200), (random -200 200), (random 60 200)] multiplier:0.02 castShadows:true
    local v = #(); for t = 0 to 5 do ( sliderTime = t; b4R (nm + "_" + t as string); append v (b3Mean (b4P (nm + "_" + t as string))) ); sliderTime = 0
    b4Log ("  brightness by frame: " + v as string) )
b4Run "lights_anim" b4LightsAnim

fn b4Fog nm = ( bhScene(); local g = SphereGizmo radius:70 pos:[0, 20, 20]; local v = Volume_Fog(); addAtmospheric v; appendGizmo v g; v.Density = 20; v.Step_Size = 4; try (v.Noise_Type = 1; v.Size = 20) catch (b4Log ("  " + (getPropNames v) as string)); b4R nm; b4Scan nm )
b4Run "volfog" b4Fog

fn b4Pbr nm = ( for hi in #(0, 1) do ( bhBase(); bhGi(); omniLight pos:[-120, -160, 200] castShadows:true; plane length:600 width:600 material:(bhStd (color 150 150 150))
        local ps = #(#metallic, #roughness, #normalStrength, #emissionStrength, #opacity, #transmission, #ior, #absorptionDistance, #translucency, #anisotropy, #sheen, #coat, #sssRadius, #dispersion, #priority)
        for i = 1 to ps.count do ( local m = bhPbr (color 180 110 70); try (setProperty m ps[i] (if hi == 0 then -1000 else 1000)) catch (b4Log ("  can't set " + ps[i] as string))
            sphere radius:9 segs:20 pos:[-92 + (mod (i - 1) 8) * 26, 30 - ((i - 1) / 8) * 45, 9] material:m )
        b4R (nm + (if hi == 0 then "_low" else "_high")) ) )
b4Run "pbr_ends" b4Pbr
fn b4PbrMaps nm = ( bhBase(); omniLight pos:[-120, -160, 200] castShadows:true; plane length:600 width:600 material:(bhStd (color 150 150 150))
    local ps = #(#baseColorMap, #metallicMap, #roughnessMap, #normalMap, #emissionMap, #opacityMap, #translucencyMap)
    for i = 1 to ps.count do ( local m = bhPbr (color 180 110 70); m.translucency = 0.5; if ps[i] == #emissionMap do ( m.emissionColor = white; m.emissionStrength = 1.0 )
        setProperty m ps[i] (if ps[i] == #normalMap then bitmaptexture filename:(GR_TESTS + @"data\cc0\brick01n.jpg") else checker()); sphere radius:14 segs:32 mapcoords:true pos:[-105 + (i - 1) * 35, 0, 14] material:m )
    b4R nm; local ob = for o in objects where superClassOf o == GeometryClass and classOf o.material == GPUPBRMaterial collect o
    for o in ob do ( local c = copy o.material; o.material = c ); b4R (nm + "_copied"); b4Log ("  copied materials: difference " + (b3Diff (b4P nm) (b4P (nm + "_copied"))) as string) )
b4Run "pbr_maps" b4PbrMaps

fn b4Ao nm = ( for d in #(0.0, 0.001, 30.0, 1000000.0) do ( bhScene(); bhSet "aoDistance" d; bhSet "clay" 1; local c = instance $BHBall; c.pos.x = 0; c.pos.y = 60; b4R (nm + "_" + (if d == 0 then "0" else if d < 1 then "tiny" else if d < 100 then "30" else "huge")) ) )
b4Run "ao_clay" b4Ao

fn b4Tex nm = ( bhScene(); local fs = #("brick01.jpg", "brick01n.jpg", "sky.hdr"), b = bitmap 37 13 color:(color 200 90 40); for x = 0 to 36 by 3 do setPixels b [x, 5] #(blue); b.filename = BHOut + "odd.png"; save b; close b
    for k in #(0, 1) do ( bhSet "compressTextures" k
        $BHFloor.material.diffuseMap = bitmaptexture filename:(BHOut + "odd.png"); $BHBox.material.diffuseMap = bitmaptexture filename:(GR_TESTS + @"data\cc0\" + fs[1]); $BHBox.material.bumpMap = Normal_Bump normal_map:(bitmaptexture filename:(GR_TESTS + @"data\cc0\" + fs[2])); $BHBall.material.diffuseMap = bitmaptexture filename:(GR_TESTS + @"data\cc0\" + fs[3])
        b4R (nm + "_" + k as string) ); b4Log ("  compressed against not: " + (b3Diff (b4P (nm + "_0")) (b4P (nm + "_1"))) as string) )
b4Run "tex_odd" b4Tex

fn b4Ies nm = ( local f = createFile (BHOut + "bad.ies"); format "IESNA91\nTILT=NONE\n1 1000 1 5 1 1 2 0 0 0\n1 1 100\n0 20 banana\n" to:f; close f
    bhBase(); plane length:600 width:600 material:(bhStd (color 180 180 180)); local l = Free_Light pos:[0, 0, 120]; l.distribution = 1; try (l.webFile = BHOut + "bad.ies") catch (b4Log ("  Max: " + (getCurrentException())))
    b4R nm; bhWarnings() )
b4Run "ies_damaged" b4Ies

fn b4Glass nm = ( bhScene(); bhSet "maxDepth" 16; for i = 0 to 5 do box length:0.6 width:60 height:70 pos:[0, -60 + i * 6, 0] material:(bhPbr white rough:0.0 trans:1.0)
    local m = bhPbr white rough:0.0 trans:1.0; m.opacityMap = checker(); box length:1 width:50 height:50 pos:[-80, -50, 0] material:m
    local c = bhPbr white rough:0.0 trans:1.0; c.absorptionColor = color 200 60 40; c.absorptionDistance = 1.0; box length:2 width:40 height:50 pos:[85, -40, 0] material:c; b4R nm )
b4Run "glass_stack" b4Glass

fn b4MoveL nm = ( bhScene(); animationRange = interval 0 10; with animate on ( at time 0 $BHLight.pos = [-160, -160, 200]; at time 10 $BHLight.pos = [160, -160, 200] )
    sliderTime = 5; bhSet "motionBlur" 1; bhSet "shutter" 1.0; bhSet "antialiasing" 8; b4R nm; bhSet "motionBlur" 0; bhSet "antialiasing" 2
    -- the average of 16 still pictures over the same shutter
    local w = 320, h = 240, acc = #(); acc[w * h * 3] = 0.0; for i = 1 to acc.count do acc[i] = 0.0
    for k = 0 to 15 do ( sliderTime = 0; local x = -160 + 32.0 * (4.5 + (k + 0.5) / 16.0); local l = $BHLight; deleteKeys l.pos.controller #allKeys; l.pos = [x, -160, 200]
        local b = render camera:BHCam outputSize:[w, h] vfb:false quiet:true
        for y = 0 to h - 1 do ( local p = getPixels b [0, y] w; for i = 1 to w do ( local a = (y * w + i - 1) * 3; acc[a + 1] += p[i].r; acc[a + 2] += p[i].g; acc[a + 3] += p[i].b ) ); close b )
    local r = bitmap w h; for y = 0 to h - 1 do setPixels r [0, y] (for i = 1 to w collect ( local a = (y * w + i - 1) * 3; color (acc[a + 1] / 16) (acc[a + 2] / 16) (acc[a + 3] / 16) ))
    r.filename = b4P (nm + "_avg"); save r; close r; b4Log ("  against the average of 16 pictures: " + (b3Diff (b4P nm) (b4P (nm + "_avg"))) as string) )
b4Run "moving_light" b4MoveL

fn b4Ink nm = ( bhScene(); teapot radius:18 segs:8 pos:[0, 70, 0] material:(bhStd (color 230 200 60)); bhSet "antialiasing" 4; bhSet "outlines" 1; for w in #(0.5, 2, 6) do ( bhSet "outlineWidth" w; b4R (nm + "_" + (w as integer) as string) ); bhSet "outlineWidth" 2; bhGi(); bhSet "outlines" 1; BHCam.orthoProjection = true; b4R (nm + "_ortho") )
b4Run "outlines" b4Ink

fn b4MB nm = ( bhScene(); animationRange = interval 0 10; $BHBox.parent = $BHBall; with animate on ( at time 10 ( $BHBall.pos.x = 60 ) ); bhSet "motionBlur" 1
    sliderTime = 0; b4R (nm + "_first"); sliderTime = 5; b4R (nm + "_linked"); sliderTime = 10; b4R (nm + "_last") )
b4Run "mblur_linked" b4MB

fn b4Sky nm = ( local f = BHOut + "own_sky.png", b = bitmap 64 32 color:(color 200 60 40); b.filename = f; save b; close b
    bhScene(); bhGi(); delete $BHLight; omniLight enabled:false; environmentMap = bitmaptexture filename:f; environmentMap.coords.mappingType = 1; environmentMap.coords.mapping = 0; b4R (nm + "_red")
    sleep 2; b = bitmap 64 32 color:(color 40 60 200); b.filename = f; save b; close b; environmentMap.reload(); b4R (nm + "_blue") )
b4Run "sky_changed" b4Sky

fn b4Mem nm = ( bhScene(); animationRange = interval 0 299; with animate on at time 299 $BHBall.pos.x = 100; bhGi(); bhSet "giPaths" 1; bhSet "antialiasing" 1
    for k = 0 to 2 do ( render camera:BHCam outputSize:[160, 120] vfb:false quiet:true fromFrame:(k * 100) toFrame:(k * 100 + 99) outputFile:(BHOut + "mem_.jpg"); gc light:true; b4Log ("  " + ((k + 1) * 100) as string + " frames: Max " + ((sysInfo.getMAXMemoryInfo())[3] / 1048576) as string + " MB") )
    for f in getFiles (BHOut + "mem_*.jpg") do deleteFile f; animationRange = interval 0 100 )
b4Run "mem_300" b4Mem
b4Run "inst_3000" b4Inst
resetMaxFile #noPrompt
b4Log "round 4 done"
format "bug_hunt4: done\n"
