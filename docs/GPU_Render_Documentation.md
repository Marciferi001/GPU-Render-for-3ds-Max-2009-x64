# GPU Render 3.0 for 3ds Max 2009 x64

A CUDA-accelerated renderer for Autodesk 3ds Max 2009 (64-bit). It renders the whole image on NVIDIA GPUs (built and tested on 2 × Quadro 6000) with ray tracing and path-traced global illumination, for Max's Standard materials, lights and maps and its own GPU PBR Material. If no usable GPU is found, the same code runs on the CPU. Since version 2.0 it does ray tracing and path tracing only: V-Ray support (version 1.0) has been removed. Version 2.1 adds the realism options (bloom, haze, clouds, subsurface scattering and more) and support for newer NVIDIA cards; version 3.0 adds smoke and fire, fast rendering with thousands of lights, many more of Max's own materials, toon rendering, 360 degree pictures and continuing a stopped render.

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


![Global illumination off: direct light with soft shadows, mirror, glossy and glass materials — pure ray tracing.](img/gi_off_glossy.jpg)

### Path tracing (Global illumination on)
With **Global illumination** on, each sample also follows light as it **bounces** between surfaces: from a point, a random direction is chosen, the ray finds the next surface, that surface is lit, and so on, for Diffuse bounces bounces. This is what produces:

- light bouncing off walls and floors (colour bleeding, soft indirect light),
- lighting from the sky, Skylight and HDR environments,
- glowing objects lighting their surroundings,
- rough glass and rough metal reflecting their surroundings correctly.

Because the directions are random, each sample is an estimate. Averaging many samples (Antialiasing² × Paths per AA sample per pixel) converges to the correct image. Few samples look **grainy**, which is normal for path tracing. Several techniques keep the grain down:

- **Importance sampling:** HDR skies and glowing triangles are sampled where they are bright, combined with the bounce directions (multiple importance sampling).
- **Adaptive sampling:** pixels stop once they are clean (Noise threshold), so time goes to the noisy ones.
- **Firefly clamp:** rare extremely bright samples are limited.
- **The denoiser:** filters what grain remains after rendering.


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

### Version 3.0 — Smoke and fire, faster, tidier
- **Smoke and fire (voxel volumes):** real three-dimensional smoke that light passes through, casts soft shadows and glows where it burns. Two sources: files exported from Blender (`scripts\GPURender_Blender_Smoke.py`), and Max's own particles (Particle Flow, Super Spray, PArray and the others). `scripts\GPURender_Smoke.ms` sets both up. See *Smoke and fire* in chapter 4.
- **Material library** (`scripts\GPURender_Materials.ms`): over 50 ready-made GPU PBR Materials - metals, glass and liquids, car paint, stone, wax and skin, cloth, hair, soap bubbles, glowing lights. Pick one and put it on the selection or into the Material Editor.
- **Smaller GPU programs:** the GPU program is now built in three sizes, and each render uses the smallest one that has everything the scene needs. Scenes without the realism options no longer pay for them: on the Quadro 6000 the benchmark scene takes 1.21 s instead of 1.41 s in 2.1, with a bit-identical image. The log's "GPU program" line says which was used. Heavy scenes with the realism options are faster too, 2.1 against 3.0 on two Quadro 6000 cards: a room with Global Illumination 37.7 and 22.1 s, wax 48.8 and 12.6 s, a glass of drink 140.7 and 77.8 s. On an RTX 5080 wax takes 0.73 s instead of 1.28 s, but the room (1.40 instead of 1.07 s) and the drink (3.7 instead of 3.2 s) are slower than in 2.1.
- **Hundreds or thousands of lights:** from 512 lights on, GPU Render sorts them into a tree and finds the ones that matter for each point without looking at all of them. Measured on the CPU with 2,000 lights: 0.17 s, against 4.55 s with every light and 1.69 s with the 2.1 method, at the same average brightness but with more noise per sample. On 2 x Quadro 6000 a scene with 3,000 shadowed lights takes 5.6 s; testing every light takes 25.9 s with only 500 of them.
- **Continue a stopped render** (check box, `continueRender`): a render ended by Stop, Esc or the time limit is kept, also when Max is closed. Rendering the same scene and view again goes on where it stopped.
- **Glass shadows:** clear glass now casts a proper shadow without Caustics: light is lost by reflection, and curved glass (balls, tumblers) is darker towards the edge. Flat panes stay clear. **Images with curved glass change**: they get somewhat darker.
- **Clouds** now cast shadows on the ground and on objects, and the smooth bright arcs at some cloud rims are gone. Images with clouds change.
- **Output colour curves and Color Correction's Advanced lightness** now run on the GPU per pixel.
- **Environment photos** are converted once and kept on disk (`%TEMP%\gpurender_sky_*.bin`, the last four), so the first render after starting Max no longer waits for them (0.2 s instead of about 11 s).
- **More of Max's materials:** Arch & Design, Architectural, Raytrace, Blend, Double Sided, Top/Bottom, Composite, Shellac, Shell and Matte/Shadow. See *Max's other materials* in chapter 4.
- **Outlines** (toon lines) around objects and along creases, with width, colour and angle.
- **Arch & Design, the rest:** round corners, ambient occlusion, distance falloff, rough diffuse, thin-walled, "Skip reflections on inside", and maps for reflection colour and glossiness, transparency colour and glossiness, translucency and additional colour.
- **Ink 'n Paint**, mental ray's **Car Paint** and its **SSS Fast, Fast Skin and Physical** materials.
- **GPU PBR Material:** metal flakes, thin film (soap bubbles, oil) and hair shading (soft or realistic).
- **360 degree pictures**, single or one per eye for VR glasses.
- **Demo scenes** (`scripts\GPURender_Demos.ms`): materials, a campfire, a toon scene and a 360 degree room, built with one click.
- **Subsurface scattering** (wax, skin) renders much faster: the light's steps inside the object no longer go through the whole scene.
- **Volume Fog's noise** now has Scanline's size, contrast and density.
- **Fire lights the scene:** the fire of smoke volumes and Max's Fire Effect is also a light, as bright as the fire looks, with GI on or off. **Scenes with fire change**; brightness 0 gives the old look.
- **Light mixer:** render once, then change every light's brightness without tracing again.
- **Shadow and Velocity** render elements; **moving lights** in motion blur.
- **Fixes from a long bug hunt** (some 200 awkward scenes compared with Scanline): lights now follow their Exclude / Include lists, Affect Diffuse / Specular, Projector Map, shadow colour and density and 2-Sided Shadows (without GI); cameras their Clipping Planes; orthographic cameras show the right part; Standard materials follow Wire, Faceted, Face Map, Falloff opacity and 2-Sided; Max's Render Effects (Blur, Lens Effects, ...) are applied to the picture; ActiveShade follows hiding, undo and the background colour, and stays stable when a script deletes objects without undo; Noise in the Bump slot follows its Size with UV coordinates too; the Metal shader matches Scanline; the ocean script works with no wind; bitmaps follow Cropping / Placement; maps in the Self-Illumination, Specular Color and Glossiness slots work; Checker, Gradient, Tiles and other 2D maps bump the right way round (they were inverted) with sharp edges; see-through Standard surfaces keep their highlights; objects without mapping coordinates get them when a map needs them, as in Scanline; empty Multi/Sub-Object slots are black; the Top view shows scenes above the ground; a scene whose lights are all off is dark. **Single-sided surfaces seen from behind are now invisible, as in Max**: switch on the material's 2-Sided to see them.
- **ActiveShade** uses TurboSmooth and MeshSmooth's render iterations.
- **Source:** `gpurender.cpp` and `export.cpp` are split into smaller files (see README).
- The plugin and the `gpurender_cuda*.dll` files must be replaced together; scene files (`.grs`) from 2.1 do not load.

### Version 2.1 — Realism
- **Image effects** on the finished image (all off by default, set with `GPURender.setOption`, saved with the scene): `bloom` (0–0.5) and `bloomSize`, `glare` (0–0.5) with `glareSpikes` and `glareAngle` (star spikes on bright points), `chromaticAberration` (±0.05), `lensDistortion` (±0.5; − = barrel), `filmGrain` (0–1), `filmic` 1 (ACES-like highlight roll-off; only when no exposure control is set).
- **Longer light paths:** `giMaxBounces` (0–32): past GI Bounces, paths go on at random (Russian roulette) up to this many bounces — brighter, more correct interiors at little extra time. 0 = off.
- **Aerial perspective:** `aerialDistance`: camera rays fade towards the sky colour with distance, 63% at this distance (scene units). 0 = off.
- **Scattering medium (sun shafts, haze; needs GI):** `mediumDensity` (per unit; 1/density is the average distance light goes before scattering), `mediumAlbedo` (0–1), `mediumAnisotropy` (−0.95..0.95; + = forward, the bright glow around the sun), `mediumDistance` (how far it reaches along rays that leave the scene to the sky; 0 = not at all, right for interiors where the outside should stay clear; set it for outdoor haze). Lights that cast shadows give shafts.
- **GPU PBR Material:** Sheen (velvet, cloth rim), Clear coat and coat roughness (car paint, varnish), SSS dist (subsurface scattering: wax, skin, soap, marble — the mean distance light travels inside, in scene units; the Base Color sets the colour), Dispersion (IOR spread from red to blue: 0.044 for diamond; needs Transmission).
- **Ocean:** `scripts\GPURender_Ocean.ms` makes an ocean mesh from a wind-driven wave spectrum (Tessendorf): wind speed and direction, choppiness, units per metre, seed and time.
- **Slow scenes keep the GPU full:** the one-kernel mode sized each GPU launch to about 50 ms; when a scene got slow the launches shrank to one row of pixels, most of the GPU sat idle, and the measured speed fell further. Launches now grow until they fill the GPU. Measured before the fix on 2 x Quadro 6000 (960 x 540), one-kernel / wavefront: haze + 12 bounces 66.8 / 14.7 s, subsurface wax 160 / 22 s, 12 bounces without haze 15.1 / 12.2 s. After the fix (22 Dec, same images): 27.1 s, 22.3 s and 13.5 s with one kernel; wavefront mode is still faster for the hazy room. On an RTX 5080 (22 Dec) normal mode is the faster one in both: room 0.96 / 1.83 s, wax 1.17 / 3.06 s; bench unchanged (0.18 s at AA 2, 0.51 s at AA 6).
- **Material Editor preview:** with GPU Render as the production renderer (and the Material Editor locked to it, Max's default) the sample slots are traced by GPU Render and show every effect. The Scanline preview now also shows Sheen, Clear coat and a stand-in for SSS (not dispersion).
- **Environment photos** are converted once to a 4096 x 2048 sky, about 11 s; later renders of the same map reuse it.
- **Render Setup > GPU Render: Realism** (second rollup): all of these options with check boxes and spinners. Bloom, glare, grain, fringe, distortion and cloud cover are in percent; haze is per 1000 units (MAXScript keeps its own values: `bloom` 0.05 = 5 %).
- **Low-noise sampling** (`lowNoiseSampling` 1): spreads each pixel's samples evenly (Owen-scrambled (0,2)-sequence) instead of at random. Measured on the CPU at equal samples: 36 % less noise on the benchmark scene (better than doubling the samples), 12 % in the hazy room, 8 % on subsurface wax. The noise pattern changes, the average image does not.
- **Firefly clamp on bounce light only** (`clampBounceOnly` 1): bright highlights, lamps and mirrored suns keep their full brightness (glare and bloom get more to work with); only bounce light is limited.
- **Nesting priority (GPU PBR Material):** for glass, liquids and ice that touch. Let the objects overlap a little (water 0.5-1 mm into the glass wall) and give each a number; where they overlap the higher one is what is really there, e.g. glass 3, ice 2, water 1. Reflections and bending then use the real pair of materials (glass to water, not glass to air). 0 = off. The objects need closed meshes and different materials.
- **Clouds** (`cloudCover` 0-1, `cloudBase` / `cloudTop` / `cloudSize` in metres, `cloudDensity`, `cloudSeed`): cumulus clouds in the sky, lit by the brightest directional light (or mr Sun) and the sky; also in mirrors and water. They do not dim the sunlight on the ground. Heights use the system unit scale. Some cloud rims can look like smooth bright arcs; another `cloudSeed` moves them.
- **Total internal reflection** in GPU PBR glass: light that meets the inside of the glass at a flat angle is now reflected instead of lost, so prisms, gems and glass blocks are no longer dark. Images with such glass change.
- **Speed on Fermi cards:** on 2 x Quadro 6000 most test scenes take about 5-20 % longer than in the build before these last additions, also with the options off (the GPU program is larger).
- **RTX 5080:** the four released-build scenes (room with haze, wax, drink, clouds) match the Quadro 6000 images: same average brightness, at most 0.1 % of the pixels visibly different. Times with 2 x Quadro 6000 / RTX 5080: 19.2 / 1.1 s, 24.9 / 1.3 s, 71.1 / 3.1 s, 1.6 / 0.3 s.
- New tests: `tests\scenes\realism_test.ms` (nine real-scenario scenes, each without and with the new features) and `tests\probes\realism_values.ms` (the typical values in chapter 3, low and high).

### Version 2.1 — Several CUDA back ends, choosing GPUs
- **Back ends for every NVIDIA generation from Fermi to Blackwell:** besides the CUDA 8 back end (now `gpurender_cuda8.dll`: Fermi to Maxwell, Pascal through the driver's compiler), `gpurender_cuda11.dll` (CUDA 11.4: Kepler 3.5 to Ampere, runs on Windows 7 drivers R470+) and `gpurender_cuda12.dll` (CUDA 12.9: Maxwell to Blackwell, Windows 10/11). GPU Render loads every one it finds next to the plugin and gives each GPU to the newest one with native code for it; GPUs on different back ends render one image together through the work queue (below). `GPURender.listDevices()` shows which back end each GPU uses, and why a back end is not used. A back end built with a different scene layout than the plugin is refused (checked at load).
- **Which GPUs render** is now a choice per machine: `GPURender.listDevices()` lists the installed GPUs (number, name, compute capability, memory, used or not), `GPURender.setDevices "0,2"` or `"all"` picks them, `GPURender.getDevices()` reads the choice. It is saved in Max's plugcfg folder (`gpurender.ini`), not with the scene, because scenes move between PCs with different cards, and applies to production renders and ActiveShade. The panel and the log's Trace line name the GPUs used. GPU denoising runs on the first GPU.
- **GPUs and CPU together (work queue):** add `cpu` to the list (`GPURender.setDevices "all,cpu"`) and the CPU renders part of the image alongside the GPUs: the GPUs take the next band of rows (about a sixteenth of the image) and the CPU's threads the next single row whenever they are free, so the faster takes more and the CPU never holds up the end with a band of its own. The CPU renders on the cores left after one per GPU in use (each GPU needs a core to feed it); with none left - e.g. 2 cores and 2 GPUs - it stays out and the log says so. The image then fills in band by band instead of all at once. The CPU takes every sample (no adaptive sampling) and ignores the time limit. The log's "Work queue:" lines say how many bands the GPUs and how many rows the CPU took. `GPURender.setOption "workQueue" 1` (not saved) sends a GPU-only render through the same queue, for testing.
- **Device report:** `GPURender.deviceReport()` returns (and saves to %TEMP%\gpurender_report.txt) the Windows version, the CUDA version the driver supports, every GPU with its back end, and a short benchmark: `gpurender_bench.grs` (installed next to the plugin) rendered on each GPU alone, with its time, mean brightness and an image checksum (equal on the same card type and back end). Paste it into bug reports.
- **GPUs... button** in the GPU Render rollup: a menu with a tick per GPU (and its back end) and "CPU joins the GPUs" - the same per-machine choice as `GPURender.setDevices`.
- **OptiX back end (experimental, not in the release):** `gpurender_optix.dll` (CUDA 12.9 + OptiX 9.0), built only with `build_optix.bat`; if it is put in the plugins folder it takes Turing and newer GPUs. On an RTX 5080 it made wavefront mode ~25-30% faster, but wavefront mode is ~3x slower than the normal mode there, so it brings no speed-up in practice and is kept for later work only. In wavefront mode it finds each ray's closest hit on the RT cores (the one-kernel mode runs as in CUDA 12; on the small bench scene the one-kernel mode was faster on an RTX 5080); shading and shadow rays still run in the CUDA code (shadow rays on the RT cores are next). Motion-blurred scenes use the CUDA hit search. Needs driver R570+; when OptiX can't start the log says why and the CUDA search is used. The log's "OptiX:" line says which happened.
- **Per-generation tuning:** `grtest scene.grs --sweep [--gpu N]` renders the scene with each thread-block shape and prints the times and the fastest; results for a card go into the tuning table in gpukernel.cu. `GR_BLOCK=32x2` (environment) overrides the table for testing.
- **G-buffer for render effects:** GPU Render now fills Max's G-buffer channels (Object ID, Material ID, Z, and coverage when asked) on the rendered image whenever an active render effect needs them, so Lens Effects (Glow, Star, Streak...) set to an Object ID or Material ID work, as do other effects that pick by ID or depth. The values come from the centre of each pixel, as with Scanline. The log says which channels were filled.
- **Fixes from the logo project (14 Dec):** the mr Physical Sky's sun disc is drawn (its Sun Disk Scale and Intensity) for camera rays and in mirror-smooth reflections and refraction, so a low sun shows in the sky and in calm water; rougher surfaces show it as the sun light's highlight as before; **Cast Shadows** off in Object Properties is honoured (shadow rays pass the object; it still shows and reflects); the GPU PBR Material's **emission strength** goes up to 1,000,000 (glowing signs under mr Photographic exposure need tens of thousands); after a GPU failure (e.g. a driver reset, "0 MB free") the next render resets the GPU and uses it again instead of falling back to the CPU until Max restarts; GPUs that also drive a screen get shorter passes to stay clear of the Windows time-out.
- **Scene files and grtest.exe:** `GPURender.saveScene "<file>.grs"` makes the next render also write its exported scene and settings to that file. `grtest.exe` (in the plugins folder) renders such a file with any back end, without Max: `grtest scene.grs [--dll gpurender_cuda12.dll] [--gpu N] [--out image.ppm] [--wavefront | --megakernel] [--aa N]`; `grtest --report` prints the same device report as Max, for every back end. Scene files only load in the GPU Render build that wrote them.

### Version 2.0 update — Fixes from testing (8–9 Dec)
- **Render elements under the mr Photographic Exposure Control** stay in the scene's physical units (physical scale / pi brighter than the exposed main image, 477 times at the default 1500), as mental ray's own elements do: measured within 1% of mental ray (tests\probes\mrexpo_elements2.ms). Only the main image is exposed.
- **Caustics in animations:** the photons are now sent with the same random pattern every frame, so caustics of objects that don't move stay still instead of shimmering (with a new pattern per frame, a still scene changed by 0.7 levels on average from frame to frame, up to 70 levels in the caustics).
- **mr Sky colour:** the sky now follows mental ray across Haze (0 to 15) and sun heights (35 to 75 degrees, measured; outside that range the nearest is used). Measured on a grey box lit by the mr Sky alone (final gather), the sky had been up to 15% too blue at haze 5 to 7, up to 12% too red with a low sun and haze, and 8% too blue at haze 0 with the sun 35 degrees up; a correction measured per channel, haze and sun height removes this (the box then within about 3% of mental ray everywhere). The mr Sun's own colour was not measured.
- **mr Photographic: Saturation and Vignetting** now work (they were ignored), matched to mental ray: saturation mixes each colour with its luminance before the gamma, vignetting darkens towards the image edges by the angle from the view axis (tests\probes\mrexpo_settings.ms). The Unitless physical-scale mode and the white point already matched.
- **Wavefront mode** (experimental) measured on 2 x Quadro 6000: the same images as the normal mode, but about 1.5 times slower (GI on: 3.2 s against 2.1 s for a 1280 x 720 frame; it was 7 times slower until its work segments were made to fill the GPU, 9 Dec). Leave it off.
- **Hair and Fur** renders in its geometry mode (Hair and Fur render effect: Hairs = geometry): GPU Render now sends Max's render notifications (pre-render, pre-evaluation each frame, post-render) as Max's renderers do, and Hair and Fur builds the hairs into the object's mesh then (120,000 triangles for a 3,000-hair sphere). Buffer mode is drawn by the render effect itself and does not reach GPU Render. Hair also shows in ActiveShade and follows changes. MAXScript pre- and post-render callbacks now run with GPU Render too. Hairs thinner than a pixel look grainy at antialiasing 2; antialiasing 4 gives smooth, fading strands like Scanline's. Note for 3ds Max 2009 x64 on Windows 7: Hair and Fur needs write access to Max's hair folder (C:\Program Files\Autodesk\3ds Max 2009\hair), otherwise it reports "Error creating file" and no renderer shows hair - run Max as administrator or give your account write access to that folder.
- **Animation:** the BVH step for objects reused from the previous frame is about a third faster (measured outside Max: 6.5 million triangles in 400 objects, 1.35 s to 0.90 s a frame), and building a BVH from scratch about a fifth faster (2.55 s to 2.04 s): the output is sized up front instead of growing as objects are added.

### Version 2.0 update — Caustics
- **Caustics:** light from the scene's lights focused or reflected by glass and mirrors - the bright spot under a glass ball, the light pattern from a curved mirror - with `GPURender.setOption "caustics" 1` (saved with the scene; off by default). Before tracing, GPU Render sends photons from each light towards the glass and mirror objects (Raytrace reflection or refraction, smooth GPU PBR metal or glass), follows them through reflection, refraction and absorption, and keeps where they land on a diffuse surface; shading adds their light there (seen from the camera, directly or through glass and mirrors). With caustics on, glass no longer lets the shadow rays of the scene's lights through: their light arrives focused, as photons, instead of straight. Lights with shadows off send no photons (their light already passes the glass), and sky, glowing objects and volume light still shine through glass as before. `causticPhotons` (default 1,000,000 per frame; more = smoother) and `causticRadius` (0 = 2% of the size of the glass and mirror objects; larger = smoother but softer) tune it. The photons are traced on the CPU (all cores) - a million take a fraction of a second - and work with the GPU and CPU renderers. The log's "Caustics:" line says how many got through. Light from glowing objects and the sky already makes caustics through GI (noisier).
- The plugin and the CUDA DLL must be rebuilt together (interface version 30).

### Version 2.0 update — Displacement and render-time meshes
- **Objects are exported with the mesh they render with** (Max's GetRenderMesh, as Scanline uses), not the viewport mesh. So these now render as in Scanline: **displacement mapping** - a Standard material's Displacement map on an object with a Disp Approx modifier (or an Editable Mesh / Poly with Displacement Approximation on); **render-only subdivision** - TurboSmooth or MeshSmooth with Render Iters; and **renderable splines** - shapes with Enable In Renderer on, at their render thickness. Note that a scene with render iterations or displacement may now have many more triangles than its viewport shows.
- **Render state:** like Max's own renderers, GPU Render now calls RenderBegin on the whole scene before a render and RenderEnd after it, so objects and modifiers switch to their render settings (TurboSmooth / MeshSmooth render iterations, particle render counts, and possibly Hair and Fur's geometry mode). ActiveShade does not (it would make every object re-evaluate on each update): it shows the viewport settings.
- Objects with a Displacement map are re-read on every export (not taken from ActiveShade's or an animation's scene cache), since the map can change without the object changing. With displacement that depends on the view, ActiveShade keeps the subdivision of the view it last exported until the object is re-read.

### Version 2.0 update — Wavefront mode (experimental)
- **Wavefront path tracing on the GPU, as an option:** `GPURender.setOption "wavefront" 1` (MAXScript; not saved with the scene, off by default). Instead of one big kernel that follows each sample through all its bounces, the GPU runs small kernels per stage - make camera rays, find the nearest hits, shade them (lighting, and the rays the path goes on as) - with queues of rays in GPU memory between them. The tracing then no longer shares a thread with the shading code, which on Fermi cards uses every register and spills to memory. The shading is the same code as the one-kernel mode, so the image is the same on average (with GI off, exactly the same); only the noise pattern differs. Uses about 150 MB more GPU memory per card. The log's Trace line says "(wavefront)".
- The plugin and the CUDA DLL must be rebuilt together (interface version 29).

### Version 2.0 update — Animation workflow
- **Animations reuse unchanged objects between frames:** from the second frame of an animation render, each object whose shape hasn't changed (Max's own validity tells which) keeps its triangles and BVH from the previous frame, as in ActiveShade; moving objects, lights, materials and the camera are still read every frame, and objects whose shape is animated are re-read. Every object is exported as an instance for this (tracing is a few percent slower, exporting much faster in heavy scenes). The cache is freed when the render ends. A single-frame render is unchanged.
- **Per-frame time report:** every render adds a line to %TEMP%\gpurender_frames.txt (frame, export, trace and total seconds, objects reused); an animation starts a new file and ends it with a summary (frames, total and average time, the slowest frame). The render log's "Scene cache" line says how many objects were reused.

### Version 2.0 update — Compact scene data
- **Less GPU memory per triangle:** shading normals are packed into 32 bits each (within 0.05 degrees), so a triangle's shading data takes 20 bytes instead of 44, and the BVH the GPU traverses stores each node's two boxes as 8-bit steps (40 bytes a node instead of 64), always rounded outward so nothing is missed (on average a box grows by 0.3% of its node's size). The builder and ActiveShade's cache still work with full-precision boxes; the compact copy is made when the BVH is built. Measured with 13 million triangles: scene memory on the GPU 1581 MB before, 1193 MB after (25% less), and the images match the previous version (mean difference 0.2 levels of 255; 0.001% of pixels differ by more than 10, from slightly different GI noise). Motion blur, shape-changing objects and ActiveShade (moving, a new modifier, changing the time) checked with the compact BVH.

### Version 2.0 update — Many lights
- **Scenes with many lights render faster:** with more than 16 lights GPU Render no longer sends a shadow ray to every light from every shaded point. It estimates how bright each light is there (unshadowed, from the light's centre), skips lights that cannot reach the point at all (outside a spotlight's cone or a light's range, behind the surface), and shadow-tests 8 of the rest, chosen in proportion to their brightness (10% of the choice spread over all of them, so no light is ever left out). Each chosen light counts for its share, so the image is the same on average and only slightly noisier; antialiasing and paths smooth it out. The number is the MAXScript option `manyLightPicks` (default 8; 0 = test every light, as before), saved with the scene. The log says when it is used. Measured with 48 shadowed lights (omni, spot, photometric rectangle and a translucent floor lit from both sides): the average brightness matches testing every light within 0.02%, tracing is 1.7 times faster (8.9 s to 5.1 s at 1280 x 960, 4 x 4 antialiasing), and the extra noise is about 2 levels (of 255) per pixel at 4 x 4 antialiasing. ActiveShade's quick pass uses it too.
- **ActiveShade animation, checked:** a bitmap sequence (IFL) shows the right frame at each time, and a script controller that uses another object as a node variable follows that object at once. A script controller that names another object directly (`$Box01.pos`) is not known to Max as depending on it, so moving that object without changing the time leaves it where it was - in Max's own viewports and node transform too; use a node variable instead.

### Version 2.0 update — ActiveShade
- **GPU Render works as Max's ActiveShade renderer** (interactive preview in a viewport or the ActiveShade window). Assign it in Render Setup > Common > Assign Renderer > ActiveShade. While ActiveShade is open GPU Render follows the scene: moving or editing objects, modifiers, materials and lights, adding or deleting objects, changing the time or moving the viewport's view re-renders it - first a quick pass (one sample per pixel, denoised), then, once nothing changes, a pass with the ActiveShade renderer's own settings. Changes in the Environment dialog (background, exposure control, fog) and in render settings are not followed: press ActiveShade's render button after those. **Scene cache:** ActiveShade keeps each object's triangles and BVH between updates and exports again only what changed: moving objects or changing materials, lights or the view reuses every object; a modifier or other shape change re-reads that object only; changing the time re-reads only objects whose shape is animated (Max's own validity tells which); adding or deleting objects re-reads all of them (their BVHs are still reused when unchanged). The full pass reuses the quick pass's export and starts half a second after the quick pass is shown. Max waits while a pass runs (keys and clicks made meanwhile are carried out afterwards; ActiveShade shows no progress line and an update cannot be cancelled). Measured with 400 teapots (1.6 million triangles): moving an object or changing a material shows a quick pass after 2.6 s (it was 9-10 s without the cache) and the full pass under a second later; small scenes update in well under a second. The first update with a large HDR environment bakes it once (about 30 s for 4096 x 2048). Mirrored objects and objects whose 3D maps are evaluated per vertex are re-read every time. %TEMP%\gpurender_activeshade.txt logs what caused each update and how long each pass took.

- **Mirrored objects** (a negative scale): their faces are now taken in reverse order, as Max does, so they face outwards (checked against Scanline).

### Version 2.0 update — Tiles on the GPU
- **The Tiles map runs on the GPU** instead of being baked into an image: GPU Render reads the layout from Max's own map (each row, each tile's exact edges and its colour, including Holes, Random Shift and a light Fade Variance) and checks it against Max at 4096 points. The mortar stays sharp at any distance and the map takes almost no memory. Tiles whose colours vary strongly (Fade or Color Variance making tiles differ by more than 12%: Scanline shades those differently from the map's own values), and Tiles with maps inside, are still baked (the log says why). All the Preset Types and row and column edits run on the GPU (checked through the Material Editor against Scanline). Edge Roughness is not reproduced: edges stay straight (in Max 2009 it only roughens the edges slightly - at Rough 2 it changes about 2% of a close-up's pixels).

### Version 2.0 update — mr Sun and mr Sky
- **mr Sun, mr Sky and the mr Physical Sky environment** (mental ray's physical sun and sky, as in a Daylight system set to mr Sun / mr Sky) now render as in mental ray, instead of being skipped. GPU Render has its own version of mental ray's model, measured against mental ray renders of Max 2009: the sky's brightness and colour in every direction follow the sun's height and the **Haze**, the sun's brightness and colour follow its height and the haze, and **Multiplier**, **Red/Blue Tint** and **Saturation** work as in mental ray. With mr Physical Sky as the environment the camera sees the sky, and below the horizon the **Ground Color**, lit by the sun and sky. Use **Global illumination** for the sky's light (mental ray: Final Gather).
- Not done: the sun disc drawn in the background (its light is there), the Horizon Height and Blur settings, the Perez / CIE sky models of the mr Sky, and the faint night sky (dark instead).
- **Daylight with GI fixed:** the firefly clamp (which limits rare very bright samples) was a fixed value, so bright physical daylight - mr Sky, mr Sun - was cut along with the fireflies, and the sky's light came out at 30-65% of mental ray's. The clamp now follows the scene's light level (the log gives it). mr Sky lighting is now within about 1-7% of mental ray with Final Gather, at different times of day and hazes, with the sun on or off.
- **mr Photographic Exposure Control** now works (Max passes it to other renderers unchanged - mental ray applies it itself). GPU Render applies mental ray's curve, measured from mental ray renders: Exposure Value or Shutter / Aperture / Film speed, Highlights (Burn), Midtones, Shadows, Gamma and the Whitepoint. mr Sun, mr Sky and photometric lights count in physical units and other light (standard lights, self-illumination, backgrounds) through the **Physical scale**, as in mental ray (measured: mr Sun / mr Sky and standard lights within 1%, photometric lights within 2%). Not supported: Saturation (other than 1) and Vignetting (the log says so).

### Version 2.0 update — Daylight: Max's IES Sky
- **IES Sky now lights the scene as Max's does** (it was a uniform sky of colour x multiplier, far too dark): its brightness follows the sun's height and the sky cover with the IESNA daylight formulas Max uses, and its shape is the CIE clear sky (sky cover below 0.35), Max's partly cloudy sky (0.35 to 0.75) or its overcast sky (above 0.75) - Max switches between the three rather than blending - all measured against Scanline with Light Tracer in a Daylight system (walls facing each direction within 2% of Max's). The sky follows the IES Sun's position even when the sun is switched off; once the sun is below the horizon the sky gives no light, as in Max (no twilight glow). It lights the scene (turn global illumination on); the camera still sees the background. With an environment map, the map lights the scene instead, as before.
- Interface version 27 (sky-only environment).

### Version 2.0 update — Particles, material converter, Stop
- **Particle Flow renders:** particles were missing before; now each particle is an instance of its shape, so thousands of particles sharing a shape take the memory of one (Shape Instance, standard shapes). Other particle systems that report their particles' shapes work the same way. Particle motion blur is not supported yet.
- **Material converter** (scripts\GPURender_ConvertMaterials.ms): turns Standard materials into GPU PBR Materials on the selected objects or the whole scene, inside Multi/Sub-Object materials too, keeping shared materials shared; Undo restores them. Plain bump maps are not carried over (the PBR material takes normal maps) and are listed.
- **Stop:** pressing Cancel after every pixel has had at least one pass still denoises, tone maps and writes the render elements of the image so far; before that, the image is left as it is.
- Max's Scatter compound object is still exported as one merged mesh (Max does not expose its copies); the GPU Render Scatter script places real instances instead.

### Version 2.0 update — Atmosphere: Max's Fog
- **Fog (Environment > Atmosphere > Fog)** renders on the GPU: Standard fog (linear or exponential, over the camera's Environment Ranges, Fog Background on or off) and Layered fog (top, bottom, density, falloff top / bottom / none). Several Fog effects stack in the Environment's order. All atmosphere effects together (Fog, Volume Fog, Volume Light, Fire): up to 32 per scene, and up to 2 gizmos for each; the log names the ones left out.
- Matches Scanline: the formulas were measured from Scanline renders. Standard fog matches them to 0.0001; layered fog matches except within a few pixels of the horizon, where GPU Render's antialiasing averages the fast change in fog (up to 0.2 there, under 0.01 elsewhere).
- Fog applies to camera rays and to reflections and refractions (a lake reflects hazy hills), not to light bouncing between surfaces. As in Scanline, Fog Background off leaves the background itself clear but still fogs the sky seen in reflections.
- **Fog's Environment Color Map and Opacity Map:** baked like the environment (screen-mapped maps per pixel, others by direction); the colour map gives the fog's colour; the opacity map scales standard fog's amount and layered fog's density, as Scanline does (both measured to match).
- **Layered fog Horizon Noise:** the fog thins towards the horizon within about the noise angle, as measured in Scanline (its amount fades as (elevation / angle)^2), with a wavering edge; as in Scanline, Phase does not change it. The noise pattern itself is GPU Render's own, not Max's.
- **Volume Fog:** fills the scene, or the inside of up to 2 sphere, box or cylinder gizmos (Soften Gizmo Edges); density, step size, max steps, exponential, uniformity, noise type, size, levels, phase, thresholds, invert and wind. Steps and density match Scanline; the noise has the same character as Max's but not the same pattern. With gizmos, only the stretch of each ray inside them is stepped, as in Scanline. Phase, as in Scanline, does not change the noise itself: it moves the fog with the wind, by Wind Strength x Phase units, away from the side the Wind Direction names (wind from the left moves the fog right).
- **Atmosphere Shadows:** a light with Atmosphere Shadows on (Shadow Parameters rollout; on by default for lights made in MAXScript) is dimmed by Volume Fog and Fire Effect between the surface and the light, scaled by its Atmosphere Opacity, as in Scanline; for a directional light the fog counts as far as it steps, so thick enough fog blocks the sun. Atmosphere Colour Amount has no effect on Volume Fog in Scanline, and none here.
- **MAXScript:** `GPURender.setFogMap <fog index> <1 colour | 2 opacity> <map>` assigns Fog's maps, which MAXScript itself cannot.
- **Volume Light:** glowing beams for spot, directional and omni lights, as measured in Scanline: glow builds up with Density along the beam (Density / 500 per unit of light), linear or exponential, times the fog colour and the light's colour, capped at Max Light; Min Light glows everywhere; Atten Start / End scale the light's far attenuation for the glow; noise as Volume Fog's. Lights with Shadow Map shadows cast shadows into the beam; ray-traced shadows do not, as in Max. Attenuation Color is not supported yet.
- **Fire Effect:** fire in sphere, box and cylinder gizmos, tendril or fireball, with Stretch, Regularity, Flame Size, Flame Detail, Density, Phase, Drift, Explosion and Smoke and the three colours. Its brightness, colours and how far it fills the gizmo were fitted to Scanline; the flame pattern is GPU Render's own (Max's fire noise is not public).
- **Noise and Smoke maps closer to Scanline:** the Noise map's contrast is now Max's (it was about 1.6 times stronger; turbulence was brighter), and Phase changes the pattern at Max's rate (measured). Smoke was about 2.7 times too bright; its brightness, contrast and phase rate now match Scanline's (measured at exponents 1, 1.5 and 3). Noise, Smoke, Cellular and Dent used as bump maps are as strong as in Scanline close up (at a distance GPU Render's antialiasing smooths very fine bumps, where Scanline keeps them grainy). The Dent map was too fine and too dark; its dent size and the spread of its values now match Scanline's (fitted at 1, 2 and 6 iterations and strengths 5 to 60).
- **Standard materials closer to Scanline:** Self-Illumination as an amount now replaces that share of the lighting with the diffuse colour (its map included), as in Max, instead of adding a glow on top; ray-traced reflections are tinted by the specular colour, as Max does.
- The plugin and the CUDA DLL must be rebuilt together (interface version 26).

### Version 2.0 update — Smarter adaptive sampling, time limit, faster BVH build
- **Adaptive sampling per 8 x 8 tile:** a pixel that looks clean waits for its tile; the tile stops only when all its pixels are clean, so a pixel whose first samples happened to miss a rare bright light keeps sampling.
- **Time limit** (GPU Render panel, seconds, 0 = none): the render stops after the pass in which the time runs out; every pixel has had at least one pass. The log says when it stopped early.
- **BVH built on all CPU cores:** after the top three levels, the rest of the tree is built in parallel. A scene of 2,000 copied trees builds in 3.0 s instead of 4.5 s on the test machine, into the same tree.
- Map baking (environment, 2D maps) stays on one thread: Max evaluates maps one at a time internally, and more threads made it twice as slow. The log now shows the environment bake time.
- Fixed: a bitmap with transparency inside a GPU map (for example a PNG in a Mix) brightened its transparent areas; a map's transparent areas now show the slot's base colour in every slot, as in Max, also for maps that are baked (alpha is ignored when a bitmap's Alpha Source is None), including the translucent colour slot and the GPU PBR Material's Base Color and Emission maps.
- Bitmap map settings now render as in Max: Alpha Source RGB Intensity, Premultiplied Alpha off, RGB Channel Output "Alpha as RGB", Mono Channel Output "Alpha" (opacity and specular level), and the bitmap's own Output rollout (RGB level, offset, invert and so on).
- Standard material opacity and specular level maps read the map's intensity (R+G+B)/3, as Max does (before: luminance, which made coloured opacity maps up to 40% too opaque).
- **MAXScript access to the GPU Render panel:** `GPURender.setOption "gi" 1`, `GPURender.getOption "fStop"`, `GPURender.optionNames()`. Works on the current renderer when it is GPU Render; on/off options take 1 / 0; values are kept within the panel's limits, and an open panel updates.
- The plugin and the CUDA DLL must be rebuilt together (interface version 21).

### Version 2.0 update — Photometric units, daylight, temporal denoising
- **Photometric lights in real units:** a light's candelas (with its dimmer, filter and Kelvin colour) fall off with the square of the distance in metres, as in Max. A 100 cd light 1 m above a white floor matches Scanline within 0.2%. IES web files scale to the same candelas.
- **Area lights fall off with distance across their shape:** each point of a rectangle, disc or line lights what is near it. A 1 m panel 0.5 m above a floor gives the physically exact brightness (Scanline's approximation is about 14% darker there).
- **Daylight system:** the IES Sun is used as Max gives it (matches Scanline); the IES Sky becomes a uniform sky of its colour × multiplier (used with GI). mr Sun and mr Sky are skipped, with a log message.
- **Temporal denoising for animation:** from the second frame of an animation render, each pixel is blended with what the previous frame saw at the same surface (about 90% of pixels during a camera pan). When the camera moves each frame gets its own noise pattern, which the blending averages out; with a still camera the pattern stays fixed so still areas don't flicker. When the scene's light changes between frames (animated time of day, a dimming light), the previous frame is brightened or darkened to match first, area by area, so the image doesn't lag behind - also when only one lamp changes; where the light jumps by more than 2× (sunrise, a light switched on) those pixels start afresh. A pixel that differs from its previous-frame value by more than about 30% (a shadow or edge that moved across it) uses the previous frame less, down to not at all, so moving shadows leave no ghost. The log reports the share of pixels blended.
- The plugin and the CUDA DLL must be rebuilt together (interface version 18).

### Version 2.0 update — Anisotropy and more procedural maps
- **Anisotropy** (GPU PBR Material: **Anisotropy** and **rotation**): stretched highlights for brushed metal, along the UVs' U direction, turned by the rotation.
- **More maps on the GPU, matching Max exactly:** Output, RGB Tint, Color Correction (Standard lightness), Composite (all blend modes, masks, opacity) and Waves. They can now contain 3D maps (for example Output around Noise), which previously fell back to the slow per-vertex path.
- **Same look as Max, not identical:** Speckle and Stucco (Max's own noise function is not public).
- **Ambient occlusion map:** mental ray's **Ambient/Reflective Occlusion (3dsmax)** map is traced by GPU Render (dark/bright colours, spread, max distance; up to 8 rays per point) for dirt in corners and contact areas.
- Maps with alpha below 1 (Composite, Output amount) now lie over the material's base colour, as in Max.
- The plugin and the CUDA DLL must be rebuilt together (interface version 17).

![Left: the new maps on GPU Render (top: Output, Output, RGB Tint, Color Correction; middle: Color Correction mono, Composite, Waves, Waves 2D; bottom: Speckle, Stucco, Output around Noise, ambient occlusion map). Right: Scanline (no AO map). Below: GPU PBR metal with anisotropy 0, 0.9 and 0.9 turned 90°.](img/v2_maps_aniso.jpg)

### Version 2.0 update — Translucency maps, glossy glow, area lights, exposure controls, bokeh
- **Translucency maps:** the GPU PBR Material has a **Translucency Map** (next to the tint), and the Standard material's **Translucent Shader** now uses its translucent colour map.
- **Glowing objects in glossy reflections:** with GI on, rough GPU PBR surfaces sample glowing objects directly, as diffuse surfaces already did. A shiny floor under neon is about 25–60% less noisy at the same samples (most on rougher floors).
- **Area lights:** photometric lights with the **Uniform Diffuse** distribution are brightest straight ahead and fall off with the angle; rectangles and discs light one side only.
- **Max's exposure controls** (Rendering > Environment > Exposure Control) are applied to the image: Logarithmic, Automatic, Linear and others. Automatic and Linear measure the finished render.
- **Bokeh and per-camera f-stop:** new **Aperture blades** setting for polygon-shaped out-of-focus highlights; a camera's **Depth of Field (mental ray)** multi-pass effect sets that camera's f-stop.
- Fixed: instanced glowing objects were dimmed when bounce light found them.
- The plugin and the CUDA DLL must be rebuilt together (interface version 16).

![Top: translucency maps lit from behind (GPU PBR left, Translucent Shader right) and a glowing bar on rough metal. Middle: the same with Automatic exposure control, and a photometric rectangle light. Bottom: six-bladed bokeh through a camera's mental ray depth of field effect.](img/v2_s_items.jpg)

### Version 2.0 update — Changing shapes, ambient occlusion and clay
- **Motion blur for changing shapes:** objects whose mesh changes during the shutter (Skin, Morpher, animated Bend or other modifiers, animated object parameters) are now blurred too. The log marks them "changes shape (motion blur)".
- **Ambient occlusion element:** add mental ray's **Ambient Occlusion** render element (Render Elements > Add > mr A&D Raw: Ambient Occlusion) to get a white-to-black pass of how open each point is. The ray length is set by **AO element distance** (0 = 5% of the scene's size).
- **Clay render** (GPU Render panel): every material is replaced by matt grey for checking lighting and modelling. Cut-out (opacity) maps are kept.
- The plugin and the CUDA DLL must be rebuilt together (interface version 15).

![Left: a bending tube and a growing sphere with motion blur. Middle: the ambient occlusion element. Right: the same scene with Clay render.](img/v2_ao_clay.jpg)

### Version 2.0 update — Faster BVH and compressed textures
- **Spatial splits in the BVH:** large or long thin triangles (walls, terrain, big ground planes) can be split between BVH nodes, so their boxes stay tight. Rays test far fewer triangles in such scenes: about 3.7x faster with large tilted walls, about 14% faster on a forest of copied trees, unchanged on simple objects. Building the BVH takes about 1.5x longer (the log shows the time). Only opaque, non-glowing triangles are split, with at most 30% extra triangle references; the log shows how many were made.
- BVH nodes are stored depth first, so a node's children are near it in memory.
- **Compressed textures** (GPU Render panel: **Compress textures**): bitmaps are stored block-compressed on the GPU (BC1, or BC3 with transparency): 8x / 4x less memory, at about 40 dB image quality. Normal and bump maps are kept uncompressed. Without the option, textures are compressed automatically when they would otherwise be shrunk to fit GPU memory.
- The plugin and the CUDA DLL must be rebuilt together (interface version 14).

### Version 2.0 update — Motion blur
- **Motion blur** (GPU Render panel: **Motion blur, shutter (frames)**): moving objects and a moving camera are blurred over a shutter centred on the frame. Each sample sees the scene at a random moment while the shutter is open.
- Objects are found automatically by comparing their position at shutter open, middle and close; rotation is interpolated properly, so fast spins (up to a full turn per shutter) blur as arcs.
- Untick **Object Properties → Motion Blur → Enabled** to keep an object sharp; it is then treated as standing still.
- Moving objects use the instancing system: no extra memory for their geometry.
- The plugin and the CUDA DLL must be rebuilt together (interface version 13).

![Left: a ball sliding right, a box spinning fast, a still ball and a moving ball with motion blur turned off. Right: the same through a camera sliding sideways.](img/v2_motion_blur.jpg)

### Version 2.0 update — Render elements
- GPU Render now fills in Max's own **render elements** (Render Setup → Render Elements): Diffuse (lit, or plain colour with its Lighting box off), Specular, Reflection, Refraction, Self-Illumination, Background, Lighting, Z Depth, Alpha, Object ID and Material ID.
- Diffuse, Specular, Reflection, Refraction, Self-Illumination and Background add up to the rendered image. With the denoiser on they are denoised too, and then add up to within a fraction of a percent.
- Elements GPU Render cannot make (Matte, Atmosphere, Blend, Ink, Paint; before 3.0 also Shadow and Velocity) are greyed out, listed in the log and in Check scene, and left empty.
- No cost when no elements are used. With path-traced elements, each pixel needs 84 more bytes of GPU memory.
- The plugin and the CUDA DLL must be rebuilt together (interface version 12).

![Render elements from GPU Render: image, Diffuse, Specular, Reflection, Refraction, Self-Illumination, Background, Lighting, Diffuse without lighting, Z Depth, Alpha, Object ID, Material ID and the unsupported Shadow element (empty).](img/v2_elements.jpg)

### Version 2.0 update — Translucency
- **Translucency** in the GPU PBR Material: light from behind a thin surface (leaves, grass, paper, curtains, lampshades) shows through on the side you look at, coloured by the base colour (or its map) and a tint. The amount is taken from the ordinary diffuse light, so a surface never gets brighter overall.
- Standard materials with Max's **Translucent Shader** now render its translucent colour. With GI off they match Scanline.
- Works with Max lights, the sky, glowing objects and bounce light.
- The plugin and the CUDA DLL must be rebuilt together (interface version 11).

![Lit from behind by a low sun: GPU PBR at translucency 0, 0.5 and 0.8 (yellow tint), a Standard Blinn material, and a Standard material with the Translucent Shader.](img/v2_translucency.jpg)

### Version 2.0 update — Instancing
- **Instancing:** objects that share a mesh and material (Max instances, and copies made with the scatter tool) are stored once on the GPU and placed by a transform each. 2000 trees: scene memory 0 MB instead of 80 MB, export 0.05 s instead of 3.6 s; the images are the same. Tracing is a little slower than with plain copies (4.9 s vs 3.1 s in that test) because each instance is entered separately.
- **Scatter tool** (`scripts/GPURender_Scatter.ms`): places instances of one object over a surface (or its selected faces), with height and slope limits, random rotation and scale, and alignment to the surface. Each scatter goes on its own layer and can be removed with one button.
- Mirrored instances and meshes with per-vertex 3D-map colours are exported as ordinary triangles.
- The plugin and the CUDA DLL must be rebuilt together (interface version 10).

![200 instances of a glowing sphere scattered over the floor with the scatter tool.](img/v2_scatter.jpg)

### Version 2.0 — Ray tracing and path tracing only
- **V-Ray support removed.** GPU Render now works only with Max's own materials, lights, cameras and maps and its GPU PBR Material. In old scenes, V-Ray materials render grey and V-Ray lights, maps, shadows and objects are skipped; each one is listed in the log and in **Check scene**. Version 1.0, which reads V-Ray, stays available as a release.
- **Absorption** in the GPU PBR Material: transmissive materials (water, tinted glass) take an absorption colour and distance; light fades with how far it travels inside, so shallow water is clear and deep water murky. Shadows through such objects fade with depth too.
- **Depth of field:** from a Max camera's Depth of Field multi-pass effect, or the new **Depth of field, f-stop** setting (focus at the camera's target).
- **Stochastic opacity:** with GI on, partly transparent surfaces are passed or hit at random with the right odds, so stacks of leaf and grass cards no longer turn dark.
- **Draft / Preview / Final** buttons set the quality settings in one click.
- **Check scene** button: object and triangle counts, the GPU memory the scene needs, and every unsupported item, without rendering.
- **IES profiles** now come from photometric lights with a **Web** distribution.
- Exposure is the **Exposure (stops)** setting only (the physical camera is gone).
- The plugin and the CUDA DLL must be rebuilt together (interface version 9).

![GPU Render 2.0 on 2 × Quadro 6000: GPU PBR chrome, plastic, glass with blue absorption, frosted glass, a Standard brick material with a normal map, and a glowing sphere.](img/v2_base_scene.jpg)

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

### Step 10 — Exposure, lights and more maps (V-Ray parts removed in 2.0)

- **Exposure control:** V-Ray Physical Camera support (f-number, shutter speed, ISO, white balance, vignetting), calibrated so the V-Ray sun and sky look right at V-Ray's defaults (f/8, 1/200 s, ISO 100). New **Exposure (stops)** setting for any camera.
- **Glowing objects as lights:** with GI on, self-illuminated and emissive surfaces (Standard self-illumination, PBR emission, VRayLightMtl) are sampled directly as light sources, which greatly reduces noise in the light they cast.
- **IES profiles:** VRayIES lights now use their .ies file's beam shape, scaled to the light's power. Files are read correctly whatever the Windows number format.
- **VRayBlendMtl:** base material plus up to 4 coats, with blend colours and blend maps.
- **More procedural maps on the GPU:** Wood, Dent, Marble, Smoke and Cellular.
- The Render Setup info line now updates after renders started from MAXScript.

![Top: GPU Render (before the denoiser). Bottom: Max Scanline. At step 10, Wood and Dent still used the Max SDK sample code and matched exactly; since step 12 they use GPU Render's own code and look very similar. Scanline cannot render the VRayBlendMtl (left).](img/maps2_vs_scanline.jpg)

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

### Step 8 — V-Ray support (removed in 2.0)

- **VRayMtl:** diffuse, reflection (colour, glossiness, Fresnel, IOR), refraction (colour, glossiness, IOR, fog colour), "Affect shadows", opacity and bump, with their maps and amounts. V-Ray glossiness is converted with V-Ray's own curve.
- **Other materials:** VRayLightMtl, VRayMtlWrapper, VRayOverrideMtl, VRay2SidedMtl.
- **Normal maps:** VRayNormalMap and Max's Normal Bump (including Flip Green), also in Standard materials.
- **Lights:** VRayLight (plane, sphere, dome; colour or temperature; intensity units), VRaySun, VRayIES, and VRayShadow area shadows on standard lights.
- **Environment:** VRaySky, VRayHDRI, and VRayMap in Standard reflection/refraction slots.
- Glossy reflections and refractions get several paths per sample even with GI off.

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
- An NVIDIA GPU (Fermi / compute capability 2.0 or newer) and a driver for the back end that serves it - without one, GPU Render renders on the CPU:

| GPU generation (compute capability) | Back end used | Driver needed | Windows |
|---|---|---|---|
| Fermi 2.x (Quadro 6000, GTX 400/500) | gpurender_cuda8.dll | R375+ (CUDA 8), last Fermi driver R390 | 7 |
| Kepler 3.0 (GTX 650 Ti, GTX 680) | gpurender_cuda8.dll | R375+ | 7, 10 |
| Kepler 3.5/3.7 (GT 710, Tesla K40/K80) | gpurender_cuda11.dll | R470+ (CUDA 11.4); last Kepler driver R470 | 7, 10, 11 |
| Maxwell 5.x (GTX 950M, GTX 980) | gpurender_cuda12.dll if installed, else cuda11 / cuda8 | R575+ for CUDA 12.9 (cuda11: R470+) | 10, 11 (7: cuda11) |
| Pascal 6.x (Tesla P100, GTX 1080) | gpurender_cuda12.dll, else cuda11 | as Maxwell | as Maxwell |
| Volta 7.0 | gpurender_cuda12.dll, else cuda11 | R575+ | 10, 11 |
| Turing 7.5 to Blackwell 12.0 (RTX 20 to RTX 50) | gpurender_cuda12.dll | R575+ | 10, 11 |

  `GPURender.listDevices()` shows which back end each GPU got and why a back end is not used. With an older driver than a back end needs, the next older back end that runs takes the card.
- Leave **SLI off**: GPU Render uses each GPU separately.

### Installing

1. Close 3ds Max.
2. Copy **gpurender.dlr**, the **gpurender_cuda*.dll** files (CUDA 8, and CUDA 11 / 12 when included) and **grtest.exe** / **gpurender_bench.grs** into the Max **plugins** folder (e.g. `C:\Program Files\Autodesk\3ds Max 2009\plugins`). Always copy them together — they must be from the same build.
3. Start Max, open **Rendering > Render Setup** (F10), and under **Common > Assign Renderer** choose **GPU Render** as the Production renderer.
4. The **GPU Render** rollup on the Renderer tab shows which GPUs were found, e.g. "GPU: 2 x Quadro 6000". **GPUs...** next to it picks which GPUs render on this PC and whether the CPU joins them.
5. A leftover `gpurender_cuda.dll` from 2.0 can be deleted once `gpurender_cuda8.dll` is there.

### Building from source

- Plugin: Visual Studio 2005 **SP1** (compiler 14.00.50727.762) and the 3ds Max 2009 SDK. Run `build.bat` (or open `GPURender.sln`). `build.bat install` also copies the plugin into Max's plugins folder.
- CUDA back ends: `build_cuda.bat` (CUDA 8.0 + Visual Studio 2015; also builds grtest.exe), `build_cuda11.bat` (CUDA 11.4 + VS 2019), `build_cuda12.bat` (CUDA 12.9 + VS 2022). Experimental, not released: `build_optix.bat` (CUDA 12.9 + VS 2022 + OptiX SDK 9.0 in C:\SDK\optix-sdk-9.0.0, or set OPTIX_SDK).
- Build logs: `build.log`, `build_cuda.log`, `build_cuda11.log`, `build_cuda12.log`, `build_optix.log` next to the scripts.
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
| Many-light picks (MAXScript `manyLightPicks`) | With more than twice this many lights, only this many are shadow-tested per shading point, chosen by brightness. 0 = all. From 512 lights on this is the number tried per point in the light tree (0 = 8). | 8 |
| Continue a stopped render (`continueRender`) | Keeps a stopped render; rendering the same scene and view again goes on with it. | On for long stills |
| Global illumination | Path-traced bounce light, sky and environment lighting. | On for realistic lighting |
| Diffuse bounces | How many times light bounces between surfaces. | 2–3 |
| Paths per AA sample | Paths traced per antialiasing sample (more = less noise). Also used for glossy reflections with GI off. | 4 previews, 8–16 finals |
| Sky light multiplier | Brightness of the sky/environment lighting. | 1.0 |
| Noise threshold | Adaptive sampling: an 8 x 8 tile stops when all its pixels are this clean. 0 = always take all samples. | 0.02; 0.01 for finals |
| Time limit | Seconds of tracing (GPU); then every pixel stops after the current pass. 0 = no limit. | 0; e.g. 60 for previews |
| Max texture size | Largest texture side in pixels; 0 = full size. Larger textures are shrunk to save GPU memory. | 0 (or 2048 for huge scenes) |
| Always render in buckets | Renders in row bands even when the image fits in memory. | Off (it switches on automatically when needed) |
| Exposure (stops) | Brightens (+) or darkens (−) the image; +1 = twice as bright. | 0 |
| Denoise, strength | Removes grain after rendering; strength 0–1. | On, 1.0 |
| Motion blur, shutter (frames) | Blurs moving objects, changing shapes and a moving camera over this many frames. | Off; 0.5 |
| Clay render | Replaces every material with matt grey (cut-outs kept). | Off |
| AO element distance | Ray length for the Ambient Occlusion element; 0 = 5% of the scene's size. | 0 |
| Aperture blades | Shape of out-of-focus highlights: 0 = round, 3–16 = polygon with that many sides. | 0; 6 for a classic lens |
| Depth of field, f-stop | Blurs what is nearer or farther than the camera's target; a lower f-stop gives more blur. A camera's own Depth of Field multi-pass effect takes priority. | Off; f/2.8 |
| Draft / Preview / Final | Set antialiasing, paths, bounces, light samples and noise threshold at once (Final: AA 4, 8 paths, 3 bounces, 0.01). | — |
| Check scene | Reports counts, GPU memory and unsupported items without rendering. | — |

**Samples per pixel** = Antialiasing² × Paths per AA sample. For example, AA 2 and Paths 4 give 16; AA 4 and Paths 8 give 128.

The info area at the bottom of the rollup shows the last render: object, triangle, material and map counts, export and trace times, the device used, GPU memory, and any errors.

### GPU Render: Realism

The second rollup on the same tab (closed at first). Everything here is off by default and saved with the scene. The MAXScript name is for `GPURender.setOption`; its values are not in percent (bloom 5 % = 0.05), and `mediumDensity` is per unit instead of per 1000 units.

| Setting | MAXScript | What it does | Typical values |
|---|---|---|---|
| Filmic highlights | `filmic` | Bright areas roll off softly instead of clipping. Only when no exposure control is set. The whole image gets darker and softer in colour: raise Exposure (stops) by 0.5-1. | On for very bright scenes |
| Bloom %, size | `bloom`, `bloomSize` | Soft glow around bright areas. | 3-10 %, size 1 |
| Glare %, spikes, angle | `glare`, `glareSpikes`, `glareAngle` | Star spikes on bright points. Turn on *Firefly clamp on bounce light only* with it, or the spikes stay faint. | 5-10 %, 6 spikes |
| Grain % | `filmGrain` | Film grain. | 5-15 % |
| Colour fringe % | `chromaticAberration` | Colour edges towards the corners, as from a simple lens. | 0.3-0.6 % |
| Distort % | `lensDistortion` | Bends the image; negative = barrel (wide-angle lens). | -5 to 5 % |
| Low-noise sampling | `lowNoiseSampling` | Spreads the samples evenly: less noise in the same time (12 % less in a sunny test scene on the GPU). | On |
| Firefly clamp on bounce light only | `clampBounceOnly` | Highlights and lamps keep their full brightness; only bounce light is limited. | On with bloom or glare |
| Caustics | `caustics` | Bright patterns of light focused by glass and shiny metal, with the exact shadow of the glass around them. | Off; on for glass close-ups |
| Max bounces | `giMaxBounces` | Light paths may go on past Diffuse bounces, up to this many. 0 = off. | 8-12 for interiors |
| Fade dist | `aerialDistance` | Far objects fade towards the sky colour; 63 % at this distance (scene units). 0 = off. | About the distance to the farthest objects |
| Haze (/1000) | `mediumDensity` | Haze or dust that scatters light (sun shafts), per 1000 units. Needs Global illumination. | 1-4 for a 6 m room in centimetres; 0.1-0.3 for a view 4000 units deep |
| Brightness | `mediumAlbedo` | How much of the light the haze passes on; lower = darker, sooty (0.5 is smoke). | 0.9; 1 for clean mist |
| Haze forward | `mediumAnisotropy` | Above 0: brighter when looking towards the light. 0 = the same from all sides. | 0-0.6 for visible shafts from the side; 0.85 for a glow around the window |
| Sky reach | `mediumDistance` | How far haze goes along rays that end in the sky. 0 = none. | 0 indoors; outdoors the depth of the scene |
| Clouds %, density | `cloudCover`, `cloudDensity` | Cumulus clouds: how much of the sky, how thick. 0 % = none. | 10-25 %, density 1; from 50 % overcast |
| Base, top, puff size (m) | `cloudBase`, `cloudTop`, `cloudSize` | Heights and size of the clouds in metres. | 1200, 3000, 1500 |
| Seed | `cloudSeed` | Another arrangement of the clouds. | Any |

---

# 4. How to use each feature

### Rendering a frame

1. Set GPU Render as the Production renderer (see Installation).
2. Press **Render** (Shift+Q or F9). The image appears progressively: a quick full-frame preview, then refinement.
3. Press **Cancel** in the progress dialog to stop early (no denoising is applied to a cancelled render).

### ActiveShade (interactive preview)

1. Render Setup > Common > Assign Renderer: click the **...** button next to **ActiveShade** and choose GPU Render. Its settings are separate from the Production renderer's (lower them for a faster preview).
2. Open ActiveShade (Rendering > ActiveShade Floater, or right-click a viewport label > Views > ActiveShade).
3. Edit the scene: each change shows first as a quick, denoised pass, then at the full settings once you stop. After changing the Environment or exposure control, press ActiveShade's render button.

### Daylight system

Create Max's **Daylight** system with **IES Sun** and **IES Sky**. The sun works as in Scanline. The sky lights the scene as Max's does with **Global illumination** on: its brightness follows the sun's height and the sky cover, and it is brighter towards the sun (clear) or overhead (overcast). The camera still sees the background, not the sky. A Daylight system with **mr Sun** and **mr Sky** (and mr Physical Sky as the environment) renders as in mental ray; turn **Global illumination** on for the sky's light. Use an exposure control (Logarithmic with **Exterior daylight**) as you would with Scanline.

### Max's exposure controls

Choose one in **Rendering > Environment > Exposure Control** (Logarithmic, Automatic, Linear, Pseudo Color, mr Photographic). GPU Render applies it to the finished image, after **Exposure (stops)**. mr Photographic is GPU Render's own version of mental ray's, Saturation and Vignetting included; with mr Sun and mr Sky it is the natural choice, as in mental ray (EV 15 for a sunny day). Automatic and Linear look at the finished render to set the exposure; **Process Background** decides whether the background is mapped too. The log names the control. Render elements are not exposure-controlled. Automatic and Linear measure the picture their own way, so it can come out some 10 levels (of 255) darker than Scanline's; raise Brightness or use Logarithmic.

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

- **Photometric lights:** pick a shape (line, rectangle, disc, sphere) in the light's Shape/Area Shadows rollout; its size controls shadow softness. With the **Uniform Diffuse** distribution the light is brightest straight ahead and fades with the angle, so a rectangle or disc lights only the side it faces (like a ceiling panel). Photometric lights use real units: candelas falling off with the square of the distance in metres, and each point of a shape lights what is near it. Real-unit scenes usually need an exposure control (see Max's exposure controls) to look right.
- **Standard lights:** set the shadow type to **Area Shadows** and set its length and width.
- **Area light samples** controls how smooth the soft shadows are.

### HDR sky lighting

1. **Rendering > Environment**, click the Environment Map button and choose **Bitmap**, then pick your .hdr file.
2. Drag the map into the Material Editor (as Instance). In **Coordinates** choose **Environ** and mapping **Spherical Environment**. (Max sets new environment maps to *Screen*, which only shows the image behind the scene.)
3. Turn on **Global illumination**. The HDR now lights the scene; adjust **Sky light multiplier** for its strength.

![An HDR sky (789-hdri-skies-com.hdr) lighting the scene.](img/hdr_sky.jpg)

### Max Skylight
Create a **Skylight**; with GI on its colour and multiplier light the scene from all directions.

### GPU PBR Material

1. In the Material Editor choose **GPU PBR Material**.
2. Set **Base Color** (or a map), **Metallic** (0 = plastic/wood, 1 = metal) and **Roughness** (0 = mirror, 1 = matte).
3. **Normal map:** load a tangent-space normal map; tick **Flip green** for DirectX-style maps (e.g. Total Textures).
4. **Transmission** 1 + **IOR** 1.5 makes glass; roughness makes it frosted.
5. **Emission** colour/strength makes it glow (with GI on it lights the scene).
6. **Absorption** (with Transmission): the colour light fades to after the given distance. Leave it white for clear glass.
7. **Anisotropy** (0–1) stretches highlights for brushed metal; they stretch along the object's U direction (UV channel of its maps, else channel 1). **rotation** turns the direction (90 = along V). Works with any roughness above 0; 0.6–0.9 suits brushed steel and aluminium.
8. **Sheen** (0–1) adds the soft bright rim of velvet and cloth.
9. **Clear coat** (0–1) and **coat rough** add a thin glossy layer on top: car paint, varnished wood.
10. **SSS dist** makes light spread inside the material: wax, skin, soap, marble. It is the mean distance light travels inside, in scene units; the Base Color sets the colour. 0 = off. It needs a closed mesh and takes longer to render.
11. **Dispersion** (with Transmission) splits light into colours: 0.044 for diamond.
12. **Flakes** (0-1) puts metal flakes under the surface, for metallic car paint: 0.3-0.5 with Clear coat 1. **Flake size** is in scene units; real flakes are a few tenths of a millimetre, so from a distance they only make the paint shimmer.
13. **Film (nm)** is the thickness of a thin film, which shines in rainbow colours: 300-500 for soap or oil, 0 = off. **Film varies** makes it uneven. A soap bubble: Transmission 1, IOR 1, Film 420.
14. **Hair** shades strands: 1 soft, 2 realistic (light also shines through them). For hair that is real geometry (thin strips or tubes); Roughness is how wide the shine is, 0.3-0.4 for hair. The same material on the skin under the hair shades the skin normally.
12. **Nest priority** is for glass, liquids and ice that touch; see *Drinks and liquids in glass* below.

### Normal maps in Standard materials
Put Max's **Normal Bump** in the bump slot and the normal map inside it. Use Normal Bump's **Flip Green** for DirectX-style maps. The bump amount scales the effect.

![No normal map, Flip Green off, Flip Green on (correct for Total Textures maps), lit from above.](img/normal_maps.jpg)

### Water and tinted glass (absorption)

1. Give the water a **GPU PBR Material**: Base Color white, Metallic 0, Roughness 0–0.05, **Transmission 1**, **IOR 1.33**.
2. Set **Absorption** to the water's colour (e.g. green-brown 110, 150, 95) and the distance at which it reaches that colour (e.g. 1 m). Shorter distance = murkier.
3. Model a riverbed under the surface: shallow parts stay clear, deep parts fade to the absorption colour, and shadows under water get darker with depth.
4. Ripples: a **Noise** map in a normal map or bump, stretched along the flow. Water with nothing below it reads as endlessly deep (dark).

![Water: GPU PBR Material with Transmission 1, IOR 1.33 and absorption (green-brown after 1 m) over a sloping riverbed. Left: shallow water near the camera is clear, deeper water fades. Right: the same through a camera with the Depth of Field effect, focused on the middle pole. The leaf cards on the left are 16 stacked 30%-opaque planes (stochastic opacity).](img/v2_absorb_dof.jpg)

### Drinks and liquids in glass (nest priority)

1. Give the glass, the liquid and the ice each their own **GPU PBR Material** with Transmission 1 and the right IOR (glass 1.5, water 1.33, ice 1.31).
2. Let the objects **overlap a little**: push the liquid 0.5–1 mm into the glass wall. Don't leave a gap, and don't put the two surfaces exactly on top of each other.
3. Set **nest priority**: glass 3, ice 2, water 1. Where two objects overlap, the higher number is what is really there.
4. All of them need closed meshes. 0 turns it off.

Ice nearly disappears in water, as it does in reality.

### Clouds

1. Use a **directional light** (or mr Sun) as the sun; the brightest one lights the clouds.
2. Open **GPU Render: Realism** and set **Clouds %** to 10–25. At 50 the sky is nearly overcast.
3. Check that the **system unit scale** is right: the cloud heights are in metres.
4. Change **seed** for another sky. The clouds also show in mirrors and water, and shade the ground below them.

### Smoke and fire

Run `scripts\GPURender_Smoke.ms` (MAXScript → Run Script) for the settings window. The settings are kept with each object and saved with the scene.

**From Blender**

1. Bake a smoke simulation (Domain, cache format OpenVDB), or use a Volume object with a `.vdb` file or sequence.
2. Open `scripts\GPURender_Blender_Smoke.py` in Blender's Text Editor and press **Run Script**. Select the Domain or Volume, open the **GPU Render** tab in the 3D view's sidebar (N key), choose a folder and frames, and export. Each frame becomes one `.grv` file.
3. In Max press **Add volume** and pick one of the files. A wire box shows how far the smoke reaches in the whole sequence; move, turn and scale it like any object. With **Sequence** on, the frame number in the file name follows Max's time; **Frame offset** shifts it. The size comes from Blender in metres, so check Max's system unit scale.

**From particles**

1. Select the particle system (for Particle Flow the PF Source) and press **Selected particles become smoke**. The particles' own shapes are no longer rendered.
2. Set **Puff radius** to about the distance between neighbouring particles or a little more. **Times larger after 1 s** makes the puffs grow with age.
3. **Burns for (frames)** makes young particles glow as fire; 0 = smoke only.
4. **Voxel size** 0 uses a quarter of the radius. Smaller shows more detail and takes more memory; the log gives the size.

**Look**

| Setting | Meaning |
|---|---|
| Density | 1 = thick, but light still gets through; 0.2 = thin haze; 5 = nearly solid. For files it goes by the size of the wire box, so it stays the same in every frame |
| Smoke colour | Light grey for steam, dark for soot |
| Scatter forward | Above 0 the smoke is brighter with the light behind it |
| Fire brightness, coolest / hottest fire (K) | How strongly it glows, and its colours: 1100 K is dark red, 2300 K yellow-orange |

Turn on **Global illumination** so light also bounces inside the smoke; without it smoke is lit by the lights only. Fire glows, lights its own smoke and lights the scene, with or without Global illumination (see below). ActiveShade shows smoke too.

**Fire as light:** the fire lights what is around it. Its brightness is in Render Setup, rollup **GPU Render: Outlines, Fire, Light mixer** (`fireLight`, 1 = as bright as the fire looks, 0 = off, more than 1 = brighter than it looks, as on a film set). Max's Fire Effect does the same.

### Max's other materials
| Material | What GPU Render does with it |
|---|---|
| Blend | Both materials mixed by the amount or the mask, with the mixing curve. Up to four mixes inside each other. |
| Double Sided | Its two materials by side, and Translucency (light from behind through the other side's colour). |
| Top/Bottom | By the surface's direction, World or Local, with Blend and Position. |
| Composite | Additive and Mix; Subtractive is mixed in like the others. |
| Shellac, Shell | Shellac added on top; Shell shows the material set to render. |
| Matte/Shadow | Shows the background with the shadows that fall on it, also with GI (sky shadows too); Opaque Alpha, Affect Alpha, Shadow Brightness and Color. Not its reflection map. |
| Arch & Design | As GPU PBR: diffuse, reflectivity with its curve or Fresnel, glossiness, metal, transparency, translucency, glow, rough diffuse, round corners, ambient occlusion, distance falloff, thin-walled; maps for diffuse, bump, cutout, glow, reflection colour and glossiness, transparency colour and glossiness, translucency, additional colour. Not: the other maps, displacement. |
| Ink 'n Paint | Paint levels, shade, highlight, paint and bump maps, and its ink lines (one width; seen by the camera, not in mirrors). Other maps are ignored. |
| Car Paint (mental ray) | Colours, base colour map, both highlights, flakes, reflectivity. Not: dirt, glossy reflections. |
| SSS Fast, Fast Skin, Physical (mental ray) | As GPU PBR with subsurface scattering: the layers' colours and average radius. A map in the overall, front, middle or diffuse colour is multiplied by the layers' colour; the bump map works. With Global Illumination the light really travels inside; without it they are plain surfaces of that colour. |
| Architectural | As GPU PBR: diffuse, shininess, transparency, IOR, translucency, luminance; diffuse, bump and cutout maps. |
| Raytrace | Diffuse, reflect, transparency, IOR, luminosity, highlight; diffuse, bump and opacity maps. Not: fluorescence, fog, extra lighting. |

The two materials of a mix share one map channel; if they use different ones, the log says which is used. The log also lists every map or setting that is left out.

### Demo scenes
Run `scripts\GPURender_Demos.ms` (MAXScript > Run Script) and press a button: **Materials**, **Campfire**, **Toon** or **360 degrees**. The scene is built and GPU Render set up for it; F9 renders it. Keep the script's folder together: it uses `GPURender_Materials.ms` and `GPURender_DemoSmoke.grv`.

![The demo scenes: campfire](img/v3_campfire.jpg)
![The demo scenes: toon](img/v3_toon.jpg)
![The demo scenes: materials](img/v3_materials.jpg)
![The demo scenes: 360 degrees](img/v3_360.jpg)

### Outlines
Render Setup, rollup **GPU Render: Outlines, Fire, Light mixer**: tick **Draw outlines**, then set the width in pixels, the colour and **creases**: edges sharper than this many degrees inside an object get a line too (180 = only the outer lines). Outlines show in the camera's own view, not in mirrors or through glass. MAXScript: `outlines`, `outlineWidth`, `outlineAngle`, `outlineColor` (as 0xRRGGBB).

### 360 degree pictures
Render Setup, rollup **GPU Render: Outlines, Fire, Light mixer**, at the bottom: **Picture** 1 renders everything around the camera in one picture, 2 renders one per eye (left eye in the top half) for VR glasses. Set the output size to twice as wide as high for 1 (4096 x 2048), and square for 2 (4096 x 4096). The camera's direction is in the middle; keep the camera level. **Eyes apart** is in scene units, 0 = 65 mm. Depth of field and clipping planes are off, and the Velocity element is empty. MAXScript: `panorama`, `eyeDistance`.

### Light mixer
1. In the same rollup tick **Keep each light's share when rendering** and render.
2. Set the brightness of each light in the list. The last row is everything else: sky, glowing objects, background.
3. **Mix again** shows the result at once, without tracing.
4. **Put into the lights** multiplies the lights themselves (one Undo step), then render again.

The first seven lights get a row each, further ones share the eighth; copies made as instances share one row. It takes extra memory (about 12 bytes a pixel per light). MAXScript: `GPURender.lightMixNames()`, `GPURender.setLightMix 1 0.5`, `GPURender.getLightMix 1`, `GPURender.remix()`, `GPURender.mixToLights()`.

### Continuing a stopped render

1. Tick **Continue a stopped render** in the GPU Render panel before the first render.
2. Stop it with Stop or Esc, or give it a **Time limit**.
3. Render again without changing the scene, the view, the size or the quality settings: it goes on where it stopped. The log says "Continuing the stopped render" and how much was done.

Any change starts from the beginning. Only the last stopped render is kept (`%TEMP%\gpurender_progress.bin`). Not available together with Always render in buckets.

### Haze and sun shafts

1. Turn on **Global illumination** and make sure the sun casts shadows.
2. Set **Haze (/1000)**: 1–4 suits a room of 600 units (6 m in centimetres). It depends on distance, so a scene ten times larger needs a tenth of that.
3. Indoors leave **sky reach** at 0, so the view through the window stays clear. Outdoors set it to the distance the haze should reach: a view 4000 units deep looks lightly hazy with sky reach 4000 and haze 0.1, and misty with a grey sky at 0.3.

### Ocean

Run `scripts/GPURender_Ocean.ms` (MAXScript → Run Script) to make an ocean mesh from wind speed and direction, choppiness, scale, seed and time. Give it the water material from *Water and tinted glass*.

### Depth of field

- **Quick:** tick **Depth of field, f-stop** in the GPU Render panel and render through a target camera. The target is in focus; lower f-stops blur more (the lens is that of a 36 mm film camera at the camera's field of view).
- **Per camera:** turn on the camera's **Multi-Pass Effect** and choose **Depth of Field (mental ray)**: its **f-Stop** is that camera's f-stop, focused at the camera's target. Or choose **Depth of Field**: its Sample Radius is the lens radius, and its focal depth (or target) sets the focus. Either takes priority over the panel setting.
- **Bokeh shape:** **Aperture blades** in the panel gives out-of-focus highlights the shape of a lens diaphragm (6 = hexagon, point up); 0 keeps them round.
- Small bright highlights far out of focus need many samples (more antialiasing). The denoiser can break them into speckles; lower **Denoise** strength (or turn it off) for close-ups of bokeh.
- Depth of field needs more samples per pixel; the denoiser takes the blur into account.

### Leaves, grass and other cut-out cards

Use an opacity map (or opacity below 100) on simple planes. With **Global illumination** on, each card is either passed or hit at random with the right probability, so even dense clumps render correctly; GI off falls back to 8 layers of transparency.

### Translucent leaves, paper and curtains

Thin surfaces glow when the sun is behind them. To get this:

- **GPU PBR Material:** set **Translucency** (0 to 1) and, if wanted, its **tint**. 0.3–0.5 suits leaves and grass; 0.6–0.8 suits paper and thin fabric. The light coming through takes the base colour or base map, so a leaf texture shows its veins when backlit. A yellow-green tint gives the warm look of sunlit foliage.
- **Standard material:** choose the **Translucent Shader** and set its **Translucent Clr**, or a map in its slot. The colour is used as it is, as in Max.
- **GPU PBR Material:** a map in the **Translucency Map** button (next to the tint) replaces the tint, so the light coming through can vary across the surface (leaf veins, printed paper). 3D maps are not supported in this slot.

Translucency is for thin, single-sided surfaces. For thick objects (wax, skin, marble) it only lights the back face, so use **SSS dist** in the GPU PBR Material for those.

### Instances and the scatter tool

Max instances (Clone → Instance) of the same object with the same material are sent to the GPU once, however many there are, so forests and crowds of props use almost no extra memory. The log line **Instancing: N instances of M shared meshes** and Check scene show how many were found. Copies (Clone → Copy) are not shared, so use instances for anything repeated.

To place many instances quickly, run `scripts/GPURender_Scatter.ms` (MAXScript → Run Script):

1. **Pick object to scatter** (for example a tree) and **Pick surface** (the ground). Tick **Only selected faces of the surface** to scatter on a face selection only.
2. Set **Copies** and **Seed**. **Only above height** keeps them out of a river; **Only below height** and **Max slope** keep them off peaks and cliffs.
3. Set random rotation, scale range, and **Align to surface** (0 = upright, 100 = follow the slope).
4. Click **Scatter instances**. They are placed on a layer called `Scatter_<object>`; **Delete this object's scatter** removes them.

Put the pivot of the source object at its base, so instances sit on the surface rather than sinking into it.

### Presets and Check scene

- **Draft** (fast look), **Preview** and **Final** set the quality settings in one click.
- **Check scene** prepares the scene like a render (active view, render size) but stops before tracing, then lists object and triangle counts, the GPU memory needed against the smallest GPU, and every unsupported item (for example V-Ray materials or lights).

### IES lights

1. Create a photometric **Target Light** or **Free Light** and set its distribution to **Photometric Web**.
2. Load an **.ies** file. The file sets the beam shape; the light's intensity sets the brightness of its brightest direction.
3. Use **Exposure (stops)** to brighten dim night or interior scenes.

![A photometric Target Light with the spot60.ies web file (a 60° downlight) and a glowing Standard material sphere lighting its surroundings, GI on.](img/v2_ies_glow.jpg)

### Glowing objects as lights
Give an object a self-illuminated Standard material or a GPU PBR Material with emission. With **Global illumination** on, it lights its surroundings with little noise (sampled directly), and rough GPU PBR surfaces reflect it with little noise too. Near-mirror reflections of small glowing objects still need more samples. Glowing instances glow but are not sampled as lights.

### Procedural maps

- **On the GPU per pixel:** Noise, Checker, Gradient, Mix, Falloff (Towards/Away, Perpendicular/Parallel, Fresnel), Wood, Dent, Marble, Smoke, Cellular, Output, RGB Tint, Color Correction, Composite, Waves, Speckle, Stucco and mental ray's Ambient/Reflective Occlusion — in any slot, nested, and as bump.
- **Exact match with Max:** Checker, Gradient, Mix, Falloff (except Fresnel, which cannot be checked outside a render), Output (with colour-map curves), RGB Tint, Color Correction (Standard and Advanced lightness), Composite and Waves. Each is checked against Max at 64 points when the scene is exported; if one differs, the older path is used and the log says so.
- **Same look, not identical:** Noise, Wood, Dent, Marble, Smoke, Cellular, Speckle, Stucco, Gradient's noise option (GPU Render uses its own noise functions).
- **Ambient occlusion map:** traced with up to 8 rays per shading point, so it is noisy at low sample counts and averages out with more samples; Reflective mode and the include/exclude lists are not used.
- **Tiles** runs on the GPU: its layout - every row and tile edge, and each tile's colour (Holes, Random Shift, light Fade Variance) - is read from Max's own map, so the mortar stays sharp up close. Every Preset Type and row and column edits run on the GPU; Edge Roughness is left out (edges stay straight - in Max 2009 it is a slight effect). With strong Fade or Color Variance, or maps inside the tiles or mortar, it is baked into an image as before (exact, at bake resolution); with 3D maps inside it, it uses the older per-vertex method. With hundreds of rows on a small object the mortar averages to a darker surface than Scanline's.
- **Approximations:** Smoke, Cellular.
- Other 2D maps are baked into images automatically; a map tree containing an unsupported 3D map uses the older per-vertex method. The log names every map and how it was handled.

### Region, Crop and Blowup

1. In the Render toolbar or Render Setup set **Area to Render** to Region, Crop or Blowup and draw the rectangle in the active viewport.
2. Render as usual. Only the rectangle is rendered — useful for test renders of a part of a high-resolution frame.
3. Region renders must be started from the active viewport (a camera viewport works).

### Texture memory

Textures are the largest part of most scenes on the GPU. In order of preference:

1. **Compress textures** (panel): 4-8x less memory, barely visible. Normal and bump maps stay uncompressed. Even without this option, GPU Render compresses textures by itself before it would shrink them.
2. **Max texture size**: caps every texture's side (0 = no cap).
3. Automatic shrinking: if the scene still doesn't fit, the largest textures are halved until it does (listed in the log).

**Check scene** shows the memory a scene needs before rendering.

### High-resolution renders and buckets

- Large images switch to bucket mode automatically when the frame buffers would not fit in GPU memory. Tick **Always render in buckets** to force it.
- If a scene's textures are too big for the GPU, the largest are shrunk automatically (listed in the log). Set **Max texture size** to limit them yourself.
- The panel shows GPU memory used by the scene and image buffers.

### Motion blur

1. Animate as usual, then tick **Motion blur, shutter (frames)** in the GPU Render panel. A shutter of 0.5 frames is like a film camera's 180° shutter; larger values blur more.
2. Render. The log lists each moving object and says if the camera moves.

- **Objects:** everything that moves or rotates during the shutter is blurred, including instances and scattered copies. To exclude an object, untick **Object Properties → Motion Blur → Enabled**.
- **Camera:** blurs when the render camera moves or turns (rendering a camera view, not a perspective viewport).
- **Changing shapes:** objects that change shape (Skin, Morpher, animated modifiers or parameters) are blurred along each vertex's path, from the shape at the shutter's start to its end. Not blurred: meshes whose number of faces changes during the shutter (the log says so), and changing shapes with per-vertex 3D maps.
- **Limits:** moving objects with per-vertex 3D maps (Wood, Marble and similar in the diffuse slot) are not blurred. Lights blur as they move; glowing objects that move light the scene from where they are at the frame.
- Motion blur needs more samples: with GI off, GPU Render takes the **Paths per AA sample** setting anyway while motion blur is in use.

### Render elements

Add elements in **Render Setup → Render Elements** as with Scanline; give each an output file there to save it with the render.

| Element | What it holds |
|---|---|
| Diffuse | Light reflected diffusely from what the camera sees, including bounce light and translucency. With **Lighting** unticked: the plain surface colour (maps, no light). |
| Specular | Highlights of lights on what the camera sees. |
| Reflection | Everything seen in reflections: mirror (Raytrace) reflections and GPU PBR glossy reflections. |
| Refraction | Everything seen through glass and transmissive materials. |
| Self-Illumination | Glowing surfaces seen directly. |
| Background | The background or sky seen directly. |
| Lighting | The diffuse light without the surface colour (noisy on very dark surfaces). |
| Z Depth | White at **Z min**, black at **Z max** (the element's own settings), along the camera's view. |
| Alpha | Coverage, as in the image's alpha. |
| Object ID | The object's **Object ID** (Object Properties → G-Buffer) in Max's ID colours, or its wire colour. |
| Shadow | White where no light arrives, black where all of it does; with GI the sky counts too. |
| Velocity | How far each point moves on the screen per frame: red right, green up, grey = still. The scale is the element's own Max Velocity; with **Update** it is set to the fastest point. Works with motion blur off. |
| Material ID | The material's **Material Effects Channel**, in Max's ID colours. |

The first six add up to the image, so they can be adjusted and recombined in compositing. Object ID, Material ID and Z Depth come from one ray through the centre of each pixel, so their edges are not antialiased (as usual for ID passes); cut-out leaves below 50% opacity are seen through.

### Ambient occlusion and clay

- **Ambient occlusion:** in Render Elements, click **Add** and pick **mr A&D Raw: Ambient Occlusion** (the mental ray element; GPU Render fills it with its own). Open areas are white, corners and contact areas dark, the background white. Set the ray length with **AO element distance** in the GPU Render panel: short rays show only small creases, long rays darken whole rooms. 0 picks 5% of the scene's size (the log shows the value). The element is not affected by exposure and is denoised.
- **Clay render:** tick **Clay render** to replace every material with matt grey (glass becomes solid, glowing objects stop glowing). Opacity maps are kept, so cut-out leaves stay cut out. Lights, sky and all other settings are unchanged; untick to go back.

### Denoiser

- On by default. **Strength** 1.0 = fully denoised, 0 = off.
- Works best with at least 16 samples per pixel; very low sample counts can leave soft blotches in dark areas.
- Runs on the GPU; very large images automatically use the CPU.
- **Animation:** from the second frame of a render (Time Output: Active Time Segment or Range), each frame is blended with the previous one where they see the same surface, to stop flicker; pixels that newly come into view, and moving objects, use the current frame only. There is nothing to switch on.

![Denoiser test: 16 samples per pixel, denoised, and a 1,024-sample reference.](img/denoise_test.jpg)

---

# 5. Supported features and limits

### Materials
| Supported | Notes |
|---|---|
| Standard | Diffuse, specular (colour, level and glossiness maps), self-illumination (with map), opacity (with Falloff), bump, raytraced reflection/refraction maps, Wire, Faceted, Face Map, 2-Sided |
| Blend, Double Sided, Top/Bottom, Composite, Shellac, Shell, Matte/Shadow, Arch & Design, Architectural, Raytrace | See *Max's other materials* |
| Multi/Sub-Object | By material ID |
| GPU PBR Material | Full, including absorption, translucency and anisotropy |
| Translucent Shader (Standard) | Translucent colour and its map (not 3D maps) |
| Motion blur | Moving and rotating objects, changing shapes, moving camera. Moving lights too. Not: meshes whose face count changes, per-vertex 3D maps |
| Render elements | Diffuse, Specular, Reflection, Refraction, Self-Illumination, Background, Lighting, Z Depth, Alpha, Object ID, Material ID, Shadow, Velocity, Ambient Occlusion (mental ray's element). Not: Matte, Atmosphere, Blend, Ink, Paint |
| Instances | Shared on the GPU when they have the same mesh and material; mirrored instances become ordinary triangles. Glowing instances glow, but only non-instanced glowing objects light the scene with GI |
| V-Ray and other renderers' materials | Not supported: rendered grey, listed in the log and Check scene |

### Lights
Omni, spot and direct lights (with decay, attenuation, area shadows, Exclude / Include, Affect Diffuse / Specular, Projector Map, shadow colour and density), photometric lights (real units, shapes, Uniform Diffuse distribution, IES profiles through the Web distribution), Skylight, Daylight with IES Sun and IES Sky, or mr Sun, mr Sky and mr Physical Sky (Haze, Multiplier, Red/Blue Tint, Saturation, Ground Color; not the sun disc in the background, Horizon Height/Blur or the Perez/CIE sky models). Exposure controls: all of Max's, applied to the finished image. V-Ray lights and shadow types are not supported (skipped, with a warning).

### Environment
Bitmap (HDR or LDR, spherical or screen) and other Max maps (baked). Haze, clouds, smoke and fire (`.grv` files or particles). V-Ray maps are skipped.

---

# 6. Troubleshooting

### The log file
Every render writes `%TEMP%\gpurender_log.txt`: each object, material and map and how it was handled, lights, environment, exposure, GPU memory, adaptive sampling, speed, denoising and timings. Check it first when something looks wrong.

### Common messages
| Message | Meaning / fix |
|---|---|
| CPU (no gpurender_cuda*.dll found) | Copy the gpurender_cuda*.dll files next to gpurender.dlr. |
| CPU (CUDA DLL is the wrong version) | The two files are from different builds; copy both from the same build. |
| CPU (no CUDA device / driver too old) | Install an NVIDIA driver with CUDA 8 support. |
| GPU failed, used CPU: … | The GPU hit an error (e.g. out of memory); the CPU finished the image. |
| Volume "…": … not found / skipped | The `.grv` file for this frame is missing or damaged; check the folder and Frame offset. |
| Scene needs … MB of GPU memory | Set Max texture size (e.g. 2048) or reduce textures. |
| map …: not on the GPU (…) | The map tree uses something not yet supported; the older method is used. |
| IES web file …: using a uniform light | The .ies file could not be read; check the path and file. |
| …: V-Ray material, not supported - rendered grey | Replace it with a Standard or GPU PBR Material. |
| V-Ray light / map / object, not supported - skipped | Replace it with a Max light or map; V-Ray objects (proxies, fur) are not rendered. |

### The image is noisy
Increase Antialiasing and Paths, lower the Noise threshold, and keep Denoise on. See "Getting a clean image".

### Display driver stopped responding
GPU Render keeps each GPU task short, so this should not happen. If it does, update the driver; optionally raise Windows' `TdrDelay` registry value.

![The Windows message seen during early development, before GPU work was split into short tasks.](img/tdr.jpg)

### Environment shows a stretched picture instead of a sky
Set the environment bitmap's Coordinates to **Environ / Spherical Environment** (see HDR sky lighting).
