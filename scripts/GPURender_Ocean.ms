-- GPU Render Ocean: an ocean surface from a wind-driven wave spectrum
-- (Tessendorf, "Simulating Ocean Water": Phillips spectrum, deep-water
-- dispersion, choppy waves). The waves are summed directly instead of by
-- FFT (MAXScript has no FFT), spread from Patch size (the longest wave)
-- down to four mesh cells, so more segments give finer chop.
-- MAXScript sums every wave at every vertex: 200 segments with Detail 16
-- takes about 3 minutes, 120 segments with Detail 12 about 25 seconds.
--
-- Run it once (MAXScript > Run Script); it opens a floating panel. Or call
--   grMakeOcean size:2000 segs:120 wind:8 ...   (returns the Editable Mesh)
-- from your own scripts. Units: give "Units per metre" for your scene
-- (1 = 1 unit is 1 m, 100 = centimetres); the wave height then follows the
-- wind speed as on the real sea (significant height ~ 0.21 x wind^2 / g).
-- For another moment of the same sea, create it again with the same seed
-- and a later Time (seconds).
(
    global grMakeOcean, grOceanWaves, GROceanRollout

    -- The waves: #(kx, ky, amplitude, phase, omega), in scene units.
    fn grOceanWaves patch:2000.0 wind:8.0 windDir:0.0 unitsPerMetre:1.0 grid:16 rseed:1 \
                    height:1.0 align:2.0 smallest:0.001 shortest:0.0 =
    (
        seed rseed
        local g = 9.81 * unitsPerMetre
        local V = wind * unitsPerMetre
        local L = V * V / g                         -- largest wave from this wind
        local lDamp = L * smallest                  -- damp waves shorter than this (MAXScript names ignore case: not 'l')
        local wd = [cos windDir, sin windDir]
        -- Wavelengths from the patch size down to 'shortest', spread evenly
        -- in octaves (so short chop gets as many waves as long swell), and
        -- random directions. Amplitude: spectrum x the area each wave
        -- stands for in k-space (k dk dtheta, dk ~ k on a log scale).
        local kmin = 2.0 * pi / patch, kmax = 2.0 * pi / (amax shortest (patch / 400.0))
        local n = grid * grid
        local waves = #()
        local sum2 = 0.0
        for i = 1 to n do
        (
            local k = kmin * (kmax / kmin) ^ ((i - 0.5 + (random -0.5 0.5)) / n)
            local th = random -180.0 180.0
            local kx = k * (cos (windDir + th)), ky = k * (sin (windDir + th))
            local c = cos th
            local P = (exp (-1.0 / ((k * L) ^ 2))) / (k ^ 4) * ((abs c) ^ align) * (exp (-((k * lDamp) ^ 2))) * k * k
            if c < 0 do P *= 0.07                   -- little energy against the wind
            -- Gaussian amplitude (Box-Muller) times the spectrum
            local r = sqrt (-2.0 * log (random 1e-6 1.0))
            local a = r * (sqrt P)
            if a > 0 do
            (
                append waves #(kx, ky, a, random 0.0 (2.0 * pi), sqrt (g * k))
                sum2 += a * a / 2.0
            )
        )
        -- Scale to the real sea's significant wave height (4 sigma).
        local hs = 0.21 * V * V / g * height
        local s = if sum2 > 0 then hs / (4.0 * sqrt sum2) else 0.0
        for w in waves do w[3] *= s
        waves
    )

    fn grOceanApply msh base waves time:0.0 choppy:1.0 =
    (
        local n = getNumVerts msh
        for v = 1 to n do
        (
            local p = base[v]
            local z = 0.0, dx = 0.0, dy = 0.0
            for w in waves do
            (
                local th = w[1] * p.x + w[2] * p.y - w[5] * time + w[4]
                z += w[3] * cos (radToDeg th)
                if choppy > 0 do
                (
                    local k = sqrt (w[1] * w[1] + w[2] * w[2])
                    local sn = w[3] * sin (radToDeg th) / k
                    dx -= w[1] * sn; dy -= w[2] * sn
                )
            )
            setVert msh v [p.x + choppy * dx, p.y + choppy * dy, p.z + z]
        )
        update msh
    )

    fn grMakeOcean size:2000.0 segs:120 patch:0 wind:8.0 windDir:0.0 unitsPerMetre:1.0 \
                   choppy:1.0 height:1.0 rseed:1 time:0.0 grid:16 name:"Ocean" =
    (
        -- Auto patch: about 20 x the wind's wave scale (V^2/g), so the
        -- 16 x 16 waves span swell down to short chop; not bigger than the mesh.
        if patch <= 0 do patch = amin size (40.0 * (wind * unitsPerMetre) ^ 2 / (9.81 * unitsPerMetre))
        -- Shortest wave: 4 mesh cells (shorter ones the mesh can't show).
        local waves = if wind < 0.05 then #() else   -- no wind: a flat sea
                                    grOceanWaves patch:patch wind:wind windDir:windDir unitsPerMetre:unitsPerMetre \
                                   grid:grid rseed:rseed height:height shortest:(4.0 * size / segs)
        local p = plane length:size width:size lengthsegs:segs widthsegs:segs name:(uniqueName name)
        convertToMesh p
        local base = for v = 1 to (getNumVerts p) collect (getVert p v)
        grOceanApply p base waves time:time choppy:choppy
        meshop.autoSmooth p #{1..(getNumFaces p)} 180.0
        format "GPU Render Ocean: % waves, significant height % units\n" waves.count \
               (0.21 * (wind * unitsPerMetre) ^ 2 / (9.81 * unitsPerMetre) * height)
        p
    )

    try (destroyDialog GROceanRollout) catch ()
    rollout GROceanRollout "GPU Render Ocean" width:230
    (
        group "Surface"
        (
            spinner spSize "Size:" range:[1, 1e7, 2000] type:#worldunits fieldwidth:70
            spinner spSegs "Segments:" range:[4, 400, 120] type:#integer fieldwidth:70
            spinner spPatch "Patch size (0 = auto):" range:[0, 1e7, 0] type:#worldunits fieldwidth:70
            spinner spUnits "Units per metre:" range:[0.001, 10000, 1] type:#float fieldwidth:70
        )
        group "Wind and waves"
        (
            spinner spWind "Wind speed (m/s):" range:[0.5, 40, 8] type:#float fieldwidth:55
            spinner spDir "Wind direction (deg):" range:[-360, 360, 0] type:#float fieldwidth:55
            spinner spHeight "Height x:" range:[0, 10, 1] type:#float fieldwidth:55
            spinner spChop "Choppiness:" range:[0, 3, 1] type:#float fieldwidth:55
            spinner spGrid "Detail (waves per side):" range:[4, 32, 16] type:#integer fieldwidth:55
            spinner spSeed "Seed:" range:[0, 99999, 1] type:#integer fieldwidth:55
        )
        group "Time"
        (
            spinner spTime "Time (s):" range:[0, 1e5, 0] type:#float fieldwidth:55
        )
        button btMake "Create ocean" width:200 height:26
        label lbInfo "" width:200
        on btMake pressed do
        (
            local t0 = timeStamp()
            local o = grMakeOcean size:spSize.value segs:spSegs.value patch:spPatch.value \
                        wind:spWind.value windDir:spDir.value unitsPerMetre:spUnits.value \
                        choppy:spChop.value height:spHeight.value rseed:spSeed.value \
                        time:spTime.value grid:spGrid.value
            select o
            lbInfo.text = o.name + " in " + ((timeStamp() - t0) / 1000.0) as string + " s"
        )
    )
    if not (GROceanBatch == true) do createDialog GROceanRollout
)
