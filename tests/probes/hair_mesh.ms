-- What the geometry-mode hair mesh carries (map channels, vertex alpha and
-- colour ranges, material) during a render. Run after hair_check.ms
-- (HFMethod = 2): output\hair_mesh.txt.
global HMFile
fn hmNote =
(
    local m = snapshotAsMesh $HairBall
    format "faces % verts % material %\n" m.numfaces m.numverts $HairBall.material to:HMFile
    for ch = -2 to 3 do
        if meshop.getMapSupport m ch do
        (
            local n = meshop.getNumMapVerts m ch, lo = [1e9, 1e9, 1e9], hi = -lo
            for i = 1 to n do ( local v = meshop.getMapVert m ch i; lo.x = amin lo.x v.x; lo.y = amin lo.y v.y; lo.z = amin lo.z v.z; hi.x = amax hi.x v.x; hi.y = amax hi.y v.y; hi.z = amax hi.z v.z )
            format "  channel %: % map verts, min % max %\n" ch n lo hi to:HMFile
            -- the first hair's verts (after the sphere's 528 faces)
            local f = meshop.getMapFace m ch 600
            format "    face 600 map verts % : % % %\n" f (meshop.getMapVert m ch f.x) (meshop.getMapVert m ch f.y) (meshop.getMapVert m ch f.z) to:HMFile
        )
    local mid = for i in #(1, 528, 529, 600, 120528) collect (getFaceMatID m i)
    format "  matIDs of faces 1/528/529/600/last: %\n" mid to:HMFile
    flush HMFile
)
(
    HMFile = createFile (GR_TESTS + @"output\hair_mesh.txt")
    callbacks.removeScripts id:#hairMesh
    callbacks.addScript #preRenderFrame "hmNote()" id:#hairMesh
    renderers.current = Default_Scanline_Renderer()
    local cam = for c in cameras where superclassOf c == camera collect c
    local bm = render camera:cam[1] outputSize:[160, 120] vfb:false quiet:true
    close bm
    callbacks.removeScripts id:#hairMesh
    close HMFile
    format "hair_mesh: done\n"
)
