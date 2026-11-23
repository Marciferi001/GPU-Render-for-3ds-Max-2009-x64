# GPU Render for 3ds Max 2009 x64

A CUDA-accelerated renderer for Autodesk 3ds Max 2009 (64-bit). It renders the whole image on NVIDIA GPUs (built and tested on 2 × Quadro 6000) with ray tracing and path-traced global illumination, and reads Max Standard materials, its own GPU PBR Material, and V-Ray 1.50 materials, lights and maps. If no usable GPU is found, the same code runs on the CPU.

![The test scene at 2560 × 1440 with global illumination (path tracing), rendered on 2 × Quadro 6000.](img/gi_1440p.jpg)

---

# How GPU Render works: ray tracing and path tracing

GPU Render is a **ray tracer** with **path-traced global illumination**. Both run on the GPUs (or on the CPU as a fallback), using the same code.

### Ray tracing (always on)
For every pixel, rays are shot from the camera into the scene:

- **Camera rays** find the surface seen through each pixel. Several per pixel (the Antialiasing setting) give smooth edges.
- **Shadow rays** go from each shaded point towards every light, to decide whether it is lit or in shadow. Area lights get several (Area light samples), which makes shadows soft.
- **Reflection and refraction rays** follow mirrors, glossy surfaces and glass, up to Max reflection/refraction depth bounces.
- The scene is stored in a **BVH** (bounding volume hierarchy) on each GPU, so each ray only tests the few triangles near its path. Rays from different pixels run in parallel on the GPU's hundreds of cores.

With **Global illumination off**, this is a classic ray tracer: direct light, shadows, reflections and refraction, like Max's Scanline with Raytrace maps, but with soft shadows and blurry reflections where materials ask for them.


![Global illumination off: direct light, soft shadows from a V-Ray plane light, mirror, glossy and glass materials — pure ray tracing.](img/gi_off_glossy.jpg)

### Path tracing (Global illumination on)
With **Global illumination** on, each sample also follows light as it **bounces** between surfaces: from a point, a random direction is chosen, the ray finds the next surface, that surface is lit, and so on, for Diffuse bounces bounces. This is what produces:

- light bouncing off walls and floors (colour bleeding, soft indirect light),
- lighting from the sky, Skylight, HDR environments and V-Ray domes,
- glowing objects lighting their surroundings,
- rough glass and rough metal reflecting their surroundings correctly.

Because the directions are random, each sample is an estimate. Averaging many samples (Antialiasing² × Paths per AA sample per pixel) converges to the correct image. Few samples look **grainy**, which is normal for path tracing. Several techniques keep the grain down:

- **Importance sampling:** HDR skies and glowing triangles are sampled where they are bright, combined with the bounce directions (multiple importance sampling).
- **Adaptive sampling:** pixels stop once they are clean (Noise threshold), so time goes to the noisy ones.
- **Firefly clamp:** rare extremely bright samples are limited.
- **The denoiser:** filters what grain remains after rendering.


![Global illumination on: the glowing sphere lights the floor and walls through bounce light — path tracing.](img/vray_materials.jpg)

### Which setting controls what
| Effect | Settings |
|---|---|
| Edge smoothness | Antialiasing |
| Soft shadows | Area light samples (and the light's size) |
| Mirrors and glass | Max reflection/refraction depth |
| Bounce light, sky lighting | Global illumination, Diffuse bounces, Sky light multiplier |
| Grain | Paths per AA sample, Antialiasing, Noise threshold, Denoise |

---

# 1. Changelog

### Step 12 — Open-source release
- Published under the MIT licence, with contributor guidelines (`CONTRIBUTING.md`) and third-party notices (`NOTICE.md`).
- Wood, Dent and Marble are now GPU Render's own code. They keep Max's parameters and a very similar look, but no longer match Max's maps pixel for pixel.
- Noise octaves rewritten (same results).
- Test scripts read their paths from `tests/config.ms`; test textures are no longer included.
- The plugin and the CUDA DLL must be rebuilt together (interface version 8).

### Step 11 — Denoiser

- New **Denoise** option (on by default) with a **strength** setting. An edge-aware wavelet filter removes path-tracing grain while keeping edges, shadows and texture detail. It is guided by each pixel's surface normal, depth and texture colour, and it looks through mirrors and clear glass so their contents are filtered correctly.
- The filter runs on the GPU (about 0.15 s at 1280 × 720), with an automatic CPU fallback for very large images.
- Cancelled renders are not denoised.

![Top: 16 paths per pixel without denoising. Bottom: the same render denoised (0.6 s). Bottom-row spheres also show the Step 10 maps.](img/denoise_before_after.jpg)

### Step 10 — Exposure, lights and more maps

- **Exposure control:** V-Ray Physical Camera support (f-number, shutter speed, ISO, white balance, vignetting), calibrated so the V-Ray sun and sky look right at V-Ray's defaults (f/8, 1/200 s, ISO 100). New **Exposure (stops)** setting for any camera.
- **Glowing objects as lights:** with GI on, self-illuminated and emissive surfaces (Standard self-illumination, PBR emission, VRayLightMtl) are sampled directly as light sources, which greatly reduces noise in the light they cast.
- **IES profiles:** VRayIES lights now use their .ies file's beam shape, scaled to the light's power. Files are read correctly whatever the Windows number format.
- **VRayBlendMtl:** base material plus up to 4 coats, with blend colours and blend maps.
- **More procedural maps on the GPU:** Wood, Dent, Marble, Smoke and Cellular.
- The Render Setup info line now updates after renders started from MAXScript.

![V-Ray Physical Camera at V-Ray's defaults (f/8, 1/200 s, ISO 100) with VRaySun and VRaySky at full strength. Spheres: VRayBlendMtl, Wood, Dent, Marble, Smoke, Cellular.](img/physcam_day.jpg)

![Night: physical camera at f/4, 1/30 s, ISO 1600; a VRayIES downlight with a 60° IES profile, and a glowing VRayLightMtl sphere lighting its surroundings.](img/night_ies_glow.jpg)

![Top: GPU Render (before the denoiser). Bottom: Max Scanline. Wood and Dent match exactly; Marble is near-identical. Scanline cannot render the VRayBlendMtl (left).](img/maps2_vs_scanline.jpg)

### Step 9b — Procedural maps on the GPU

- Noise, Checker, Gradient, Mix and Falloff are evaluated per pixel on the GPU, in any material slot, nested inside each other, and as bump maps.
- Each compiled map is checked against Max's own result at 64 test points before it is used; if it differs, the old method is used and the log says why.
- Bump from procedural maps uses Max's own formula, so bump amounts behave as in Scanline.

![Top: GPU Render. Bottom: Max Scanline. Noise, Noise bump, Checker with Noise inside, Gradient, Mix with a Checker mask, Fresnel Falloff.](img/proc_vs_scanline.jpg)

![Falloff types (front row: Towards/Away, Perpendicular/Parallel, Fresnel) and a tiled Gradient, all on the GPU.](img/proc_final.jpg)

### Step 9 — High resolution, buckets and regions

- **Bucket mode:** very large images are rendered in row bands that the GPUs take in turn, so GPU memory depends on the band, not the whole image. Option **Always render in buckets**.
- **Max texture size** setting, plus automatic downsizing of the largest textures when a scene would not fit in GPU memory.
- **Region, Crop and Blowup** rendering (Max's "Area to Render" options).
- GPU memory report in the panel and log.
- A V-Ray dome light without a map is visible to the camera and in reflections.

![Full frame, Region, Crop (shown enlarged) and Blowup of the same rectangle.](img/regions.jpg)

![3840 × 2160 rendered in bucket mode with textures limited to 256 pixels.](img/buckets_4k.jpg)

### Step 8 — V-Ray support

- **VRayMtl:** diffuse, reflection (colour, glossiness, Fresnel, IOR), refraction (colour, glossiness, IOR, fog colour), "Affect shadows", opacity and bump, with their maps and amounts. V-Ray glossiness is converted with V-Ray's own curve.
- **Other materials:** VRayLightMtl, VRayMtlWrapper, VRayOverrideMtl, VRay2SidedMtl.
- **Normal maps:** VRayNormalMap and Max's Normal Bump (including Flip Green), also in Standard materials.
- **Lights:** VRayLight (plane, sphere, dome; colour or temperature; intensity units), VRaySun, VRayIES, and VRayShadow area shadows on standard lights.
- **Environment:** VRaySky, VRayHDRI, and VRayMap in Standard reflection/refraction slots.
- Glossy reflections and refractions get several paths per sample even with GI off.

![VRayMtl chrome, plastic (in a VRayMtlWrapper), fogged glass, frosted glass, brick with a normal map, and a VRayLightMtl, lit by a VRayLight plane light.](img/vray_materials.jpg)

![VRaySun with VRaySky.](img/vray_sun.jpg)

![VRayHDRI environment.](img/vray_hdri.jpg)

![V-Ray dome light lighting the scene with GI on.](img/vray_dome.jpg)

### Step 7 — GPU PBR Material

- New **GPU PBR Material** (metal/roughness): base colour, metallic, roughness, normal map (with Flip Green), emission, opacity, transmission (glass) and IOR, each with a map slot.
- Physically based GGX reflections with energy compensation for rough metals, and rough glass.
- Material Editor and Scanline preview.

![GPU PBR Material: chrome, brushed metal, red plastic, glass and a textured material.](img/pbr.jpg)

### Step 6 — Speed

- **Adaptive sampling:** each pixel stops when its noise is below the threshold.
- **Progressive rendering:** a quick preview of the whole frame first, refined pass by pass.
- GPU launches sized to stay inside the Windows display-driver time limit.
- Faster scene export: baked maps and environments are cached between renders.

### Step 5 — Lighting and settings

- **Reflections and refraction:** Raytrace, Reflect/Refract and Flat Mirror maps in Standard materials.
- **Global illumination:** path-traced bounce light, Max Skylight, and lighting from the environment.
- **Soft shadows and area lights:** photometric light shapes (line, rectangle, disc, sphere) and Area Shadows on standard lights.
- **HDR skybox:** HDR environment maps light the scene, with importance sampling.
- **Render Setup rollup** with all settings saved in the scene.

![Reflections, refraction (glass) and procedural maps on the GPU.](img/gpu_glass.jpg)

### Step 4 — GPU rendering

- CUDA back end running on every CUDA GPU in the machine.
- Automatic fall-back to the CPU if no GPU or driver is available.

![Environment map, Checker and bump maps (Step 3), rendered on the GPU.](img/env_bump.jpg)

### Steps 1–3 — Foundations

- Ray-traced rendering of Max geometry, cameras, Standard materials and Max lights with shadows.
- Bitmap textures with mip-mapping, maps in the diffuse, opacity, specular level and bump slots, procedural maps, and background/environment maps.

![The plugin's very first output: a test pattern proving the renderer is wired into Max.](img/first_output.jpg)

![Step 1: the first ray-traced scene with Max lights and shadows.](img/step1.jpg)

![Step 2: bitmap textures.](img/textures.jpg)

---

# 2. Installation and requirements

### Requirements

- 3ds Max 2009 **64-bit**.
- An NVIDIA GPU with CUDA support (Fermi / compute capability 2.0 or newer, e.g. Quadro 6000) and a driver supporting CUDA 8 (e.g. R375 / 377.83). Without one, GPU Render renders on the CPU.
- Leave **SLI off**: GPU Render uses each GPU separately.

### Installing

1. Close 3ds Max.
2. Copy **gpurender.dlr** and **gpurender_cuda.dll** into the Max **plugins** folder (e.g. `C:\Program Files\Autodesk\3ds Max 2009\plugins`). Always copy both together — they must be from the same build.
3. Start Max, open **Rendering > Render Setup** (F10), and under **Common > Assign Renderer** choose **GPU Render** as the Production renderer.
4. The **GPU Render** rollup on the Renderer tab shows which GPUs were found, e.g. "GPU: 2 x Quadro 6000".

### Building from source

- Plugin: Visual Studio 2005 **SP1** (compiler 14.00.50727.762) and the 3ds Max 2009 SDK. Run `build.bat` (or open `GPURender.sln`). `build.bat install` also copies the plugin into Max's plugins folder.
- CUDA back end: CUDA 8.0 and Visual Studio 2015. Run `build_cuda.bat`.
- Build logs: `build.log` and `build_cuda.log` next to the scripts.
- See `CONTRIBUTING.md` for how to contribute changes.

---

# 3. Render Setup reference

All settings are on **Render Setup > Renderer > GPU Render** and are saved with the scene.

| Setting | What it does | Typical values |
|---|---|---|
| Render on CPU (for comparison) | Renders with the CPU instead of the GPU. | Off |
| Antialiasing (samples per side) | Grid of samples per pixel (2 = 2 × 2). Also multiplies with Paths. | 2 for previews, 3–4 for finals |
| Max reflection/refraction depth | How many mirror/glass bounces are followed. | 6; 8–10 for lots of glass |
| Area light samples | Shadow samples per area light per shading point. | 4; more for very soft shadows |
| Global illumination | Path-traced bounce light, sky and environment lighting. | On for realistic lighting |
| Diffuse bounces | How many times light bounces between surfaces. | 2–3 |
| Paths per AA sample | Paths traced per antialiasing sample (more = less noise). Also used for glossy reflections with GI off. | 4 previews, 8–16 finals |
| Sky light multiplier | Brightness of the sky/environment lighting. | 1.0 |
| Noise threshold | Adaptive sampling: a pixel stops when it is this clean. 0 = always take all samples. | 0.02; 0.01 for finals |
| Max texture size | Largest texture side in pixels; 0 = full size. Larger textures are shrunk to save GPU memory. | 0 (or 2048 for huge scenes) |
| Always render in buckets | Renders in row bands even when the image fits in memory. | Off (it switches on automatically when needed) |
| Exposure (stops) | Brightens (+) or darkens (−) the image, on top of a physical camera. | 0 |
| Denoise, strength | Removes grain after rendering; strength 0–1. | On, 1.0 |

**Samples per pixel** = Antialiasing² × Paths per AA sample. For example, AA 2 and Paths 4 give 16; AA 4 and Paths 8 give 128.

The info area at the bottom of the rollup shows the last render: object, triangle, material and map counts, export and trace times, the device used, GPU memory, and any errors.

---

# 4. How to use each feature

### Rendering a frame

1. Set GPU Render as the Production renderer (see Installation).
2. Press **Render** (Shift+Q or F9). The image appears progressively: a quick full-frame preview, then refinement.
3. Press **Cancel** in the progress dialog to stop early (no denoising is applied to a cancelled render).

### Getting a clean image

1. Turn on **Global illumination** for realistic lighting.
2. Start with **Antialiasing 2** and **Paths 4** for previews.
3. For finals, use **Antialiasing 4** and **Paths 8** (128 samples per pixel) and **Noise threshold 0.01**.
4. Keep **Denoise** on. Lower its strength (e.g. 0.6) if you want to keep some fine grain.
5. Very dark areas and glossy surfaces reflecting small bright lights need the most samples.

### Reflections and glass (Standard material)

1. Put a **Raytrace**, **Reflect/Refract** or **Flat Mirror** map in the Reflection or Refraction slot.
2. The map amount sets the strength; for refraction the material's IOR is used.
3. Raise **Max reflection/refraction depth** if glass looks dark where rays run out.

### Soft shadows and area lights

- **Photometric lights:** pick a shape (line, rectangle, disc, sphere) in the light's Shape/Area Shadows rollout; its size controls shadow softness.
- **Standard lights:** set the shadow type to **Area Shadows** and set its length and width.
- **Area light samples** controls how smooth the soft shadows are.

### HDR sky lighting

1. **Rendering > Environment**, click the Environment Map button and choose **Bitmap**, then pick your .hdr file.
2. Drag the map into the Material Editor (as Instance). In **Coordinates** choose **Environ** and mapping **Spherical Environment**. (Max sets new environment maps to *Screen*, which only shows the image behind the scene.)
3. Turn on **Global illumination**. The HDR now lights the scene; adjust **Sky light multiplier** for its strength.
4. A VRayHDRI map in the environment slot also works.

![An HDR sky (789-hdri-skies-com.hdr) lighting the scene.](img/hdr_sky.jpg)

### Max Skylight
Create a **Skylight**; with GI on its colour and multiplier light the scene from all directions.

### GPU PBR Material

1. In the Material Editor choose **GPU PBR Material**.
2. Set **Base Color** (or a map), **Metallic** (0 = plastic/wood, 1 = metal) and **Roughness** (0 = mirror, 1 = matte).
3. **Normal map:** load a tangent-space normal map; tick **Flip green** for DirectX-style maps (e.g. Total Textures).
4. **Transmission** 1 + **IOR** 1.5 makes glass; roughness makes it frosted.
5. **Emission** colour/strength makes it glow (with GI on it lights the scene).

### Normal maps in Standard and V-Ray materials
Put Max's **Normal Bump** (or **VRayNormalMap**) in the bump slot and the normal map inside it. Use Normal Bump's **Flip Green** for DirectX-style maps. The bump amount scales the effect.

![No normal map, Flip Green off, Flip Green on (correct for Total Textures maps), lit from above.](img/normal_maps.jpg)

### V-Ray scenes

- Switch the renderer to GPU Render; V-Ray materials, lights, sun, sky, HDRI and physical camera are read automatically.
- **VRayLight:** plane, sphere and dome lights are supported; brightness and falloff follow V-Ray's. A dome without a map is visible in the background and reflections unless set to invisible.
- **VRaySun + VRaySky:** render through a **VRayPhysicalCamera** (exposure on) for correct brightness, or lower the sun's intensity multiplier (about 0.02) with a normal camera.
- **VRayBlendMtl:** up to 4 coats are used; additive mode is rendered as normal blending.
- Check `gpurender_log.txt` for anything skipped.

### Physical camera and exposure

1. Create a **VRayPhysicalCamera** and render through it (camera viewport or `render camera:`).
2. With its **exposure** on, its f-number, shutter speed and ISO set the brightness, as in V-Ray. Its white balance and vignetting are applied too.
3. Use **Exposure (stops)** in the GPU Render panel to brighten (+1 = twice as bright) or darken any camera.

### IES lights

1. Create a **VRayIES** light and load an **.ies** file in its settings.
2. Its **power** (lumens) sets the brightness; the profile sets the beam shape.
3. IES lights are physically scaled: indoors or at night you will usually need a physical camera or a positive **Exposure** to see them well.

### Glowing objects as lights
Give an object a self-illuminated Standard material, a GPU PBR Material with emission, or a **VRayLightMtl**. With **Global illumination** on, it lights its surroundings with little noise (sampled directly). Glossy reflections of small glowing objects still need more samples.

### Procedural maps

- **On the GPU per pixel:** Noise, Checker, Gradient, Mix, Falloff (Towards/Away, Perpendicular/Parallel, Fresnel), Wood, Dent, Marble, Smoke, Cellular — in any slot, nested, and as bump.
- **Exact match with Max:** Checker, Gradient, Mix, Falloff (except Fresnel, which cannot be checked outside a render).
- **Same look, not identical:** Noise, Wood, Dent, Marble, Smoke, Cellular, Gradient's noise option (GPU Render uses its own noise functions).
- **Approximations:** Smoke, Cellular.
- Other 2D maps are baked into images automatically; a map tree containing an unsupported 3D map uses the older per-vertex method. The log names every map and how it was handled.

### Region, Crop and Blowup

1. In the Render toolbar or Render Setup set **Area to Render** to Region, Crop or Blowup and draw the rectangle in the active viewport.
2. Render as usual. Only the rectangle is rendered — useful for test renders of a part of a high-resolution frame.
3. Region renders must be started from the active viewport (a camera viewport works).

### High-resolution renders and buckets

- Large images switch to bucket mode automatically when the frame buffers would not fit in GPU memory. Tick **Always render in buckets** to force it.
- If a scene's textures are too big for the GPU, the largest are shrunk automatically (listed in the log). Set **Max texture size** to limit them yourself.
- The panel shows GPU memory used by the scene and image buffers.

### Denoiser

- On by default. **Strength** 1.0 = fully denoised, 0 = off.
- Works best with at least 16 samples per pixel; very low sample counts can leave soft blotches in dark areas.
- Runs on the GPU; very large images automatically use the CPU.

![Denoiser test: 16 samples per pixel, denoised, and a 1,024-sample reference.](img/denoise_test.jpg)

---

# 5. Supported features and limits

### Materials
| Supported | Notes |
|---|---|
| Standard | Diffuse, specular, self-illumination, opacity, bump, raytraced reflection/refraction maps |
| Multi/Sub-Object | By material ID |
| GPU PBR Material | Full |
| VRayMtl | Translucency and anisotropy are ignored; fog colour is a simple tint |
| VRayLightMtl, VRayMtlWrapper, VRayOverrideMtl, VRay2SidedMtl | Base/front material used for the wrappers |
| VRayBlendMtl | Base + up to 4 coats; additive mode as normal blending |

### Lights
Omni, spot and direct lights (with decay, attenuation, area shadows), photometric lights (shapes), Skylight, VRayLight (plane, sphere, dome; mesh lights render as a plane), VRaySun, VRayIES (with profile), VRayShadow area shadows. Non-invisible VRayLights are not shown as visible shapes.

### Environment
Bitmap (HDR or LDR, spherical or screen), VRaySky, VRayHDRI, and other maps (baked).

---

# 6. Troubleshooting

### The log file
Every render writes `%TEMP%\gpurender_log.txt`: each object, material and map and how it was handled, lights, environment, exposure, GPU memory, adaptive sampling, speed, denoising and timings. Check it first when something looks wrong.

### Common messages
| Message | Meaning / fix |
|---|---|
| CPU (gpurender_cuda.dll not found) | Copy gpurender_cuda.dll next to gpurender.dlr. |
| CPU (CUDA DLL is the wrong version) | The two files are from different builds; copy both from the same build. |
| CPU (no CUDA device / driver too old) | Install an NVIDIA driver with CUDA 8 support. |
| GPU failed, used CPU: … | The GPU hit an error (e.g. out of memory); the CPU finished the image. |
| Scene needs … MB of GPU memory | Set Max texture size (e.g. 2048) or reduce textures. |
| map …: not on the GPU (…) | The map tree uses something not yet supported; the older method is used. |
| IES file …: using a uniform light | The .ies file could not be read; check the path and file. |

### The image is noisy
Increase Antialiasing and Paths, lower the Noise threshold, and keep Denoise on. See "Getting a clean image".

### Display driver stopped responding
GPU Render keeps each GPU task short, so this should not happen. If it does, update the driver; optionally raise Windows' `TdrDelay` registry value.

![The Windows message seen during early development, before GPU work was split into short tasks.](img/tdr.jpg)

### Environment shows a stretched picture instead of a sky
Set the environment bitmap's Coordinates to **Environ / Spherical Environment** (see HDR sky lighting).
