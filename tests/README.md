# GPU Render test scripts

MAXScript tests used during development. Run them in 3ds Max on the render
machine (MAXScript listener, or the mini listener at the bottom left), e.g.

    fileIn @"C:\gpurender\tests\config.ms"
    fileIn @"C:\gpurender\tests\scenes\vray_materials_test.ms"

## Setup

Copy `config.example.ms` to `config.ms` and set three paths: this `tests` folder,
a folder with a brick colour map and normal map (`brick01.jpg`, `brick01n.jpg`),
and an HDR sky. Run `config.ms` once per Max session. `config.ms` is not
published (see `.gitignore`). The textures and the HDR sky are not included,
because they come from commercial libraries; any similar maps will do.

## Folders

- `scenes/`  render tests. Each builds its test objects, renders with the current
  renderer (GPU Render) and writes the image and `gpurender_log.txt` to `output/`.
- `probes/`  small scripts that list parameter names of Max / V-Ray classes or
  files on the render machine (used while writing the exporter).
- `data/`    test assets: `spot60.ies` (a 60-degree downlight profile, made for these tests).
- `output/`  renders written by the scripts (the logs are not published).

## Order

`vray_materials_test.ms` creates the shared test scene (floor, wall, light and the
camera `VRTestCam`). Run it first; most other scene tests reuse that camera.
`pbr_test.ms` expects a floor called `Plane01` with a texture (Testing.max).

| Script | Tests |
|---|---|
| vray_materials_test.ms | VRayMtl, wrapper, normal map, VRayLightMtl, VRayLight |
| vray_sun_hdri_test.ms | VRaySun + VRaySky, VRayHDRI |
| vray_ies_dome_test.ms | VRayIES (uniform), V-Ray dome light |
| pbr_test.ms | GPU PBR Material |
| normal_map_hdr_test.ms / normal_map_top_light_test.ms | normal maps, Flip Green, HDR sky |
| region_crop_blowup_test.ms | Region, Crop, Blowup |
| buckets_4k_test.ms | 3840 x 2160 (turn on "Always render in buckets" to test bucket mode) |
| procedural_maps_test.ms | Noise, Checker, Gradient, Mix, Falloff on the GPU vs Scanline |
| falloff_gradient_test.ms | Falloff types and a tiled Gradient |
| exposure_ies_blend_maps_test.ms | physical camera, IES profile, glowing objects, VRayBlendMtl, Wood/Dent/Marble/Smoke/Cellular, denoiser |
