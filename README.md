# GPU Render 3.0 for 3ds Max 2009 x64

![GPU Render: test scene with path-traced global illumination](docs/img/gi_1440p.jpg)

CUDA-accelerated ray tracer / path tracer for 3ds Max 2009 (64-bit).
Full documentation: [`docs/GPU_Render_Documentation.md`](docs/GPU_Render_Documentation.md)
(also as `.docx`): changelog, settings, how to use each feature, troubleshooting.

## Build

| Part | Tools | Command | Output |
|---|---|---|---|
| Max plugin | Visual Studio 2005 SP1, 3ds Max 2009 SDK (`C:\SDK\maxsdk`) | `build.bat` (or `GPURender.sln`) | `build\gpurender.dlr` |
| CUDA 8 back end (Fermi .. Pascal) | CUDA 8.0, Visual Studio 2015 | `build_cuda.bat` | `build\gpurender_cuda8.dll` |
| CUDA 11 back end (Kepler 3.5 .. Ampere) | CUDA 11.4, Visual Studio 2019 | `build_cuda11.bat` | `build\gpurender_cuda11.dll` |
| CUDA 12 back end (Maxwell .. Blackwell) | CUDA 12.9, Visual Studio 2022 | `build_cuda12.bat` | `build\gpurender_cuda12.dll` |

`build.bat install` also copies the plugin into Max's plugins folder. `make_release.bat [version]` then packages a release: `Release\GPURender-<version>.zip` with the plugin and the back ends that were built, the MAXScript tools, the documentation, the licence files, a README and SHA-256 checksums.
Logs: `build.log`, `build_cuda.log`, `build_cuda11.log`, `build_cuda12.log`. The plugin loads every back end it finds next to it and gives each GPU to the newest one with native code for it; only the CUDA 8 one is required.

## Install

Close Max, copy `gpurender.dlr` and the `gpurender_cuda*.dll` files into
`3ds Max 2009\plugins`, start Max and choose **GPU Render** in Render Setup.

## Source layout

| File | Contents |
|---|---|
| `gpurender.cpp/.h` | Renderer plugin: open / render / close, work queue |
| `panel.cpp`, `settings.cpp`, `activeshade.cpp` | Render Setup rollups; saving, options and MAXScript functions; ActiveShade |
| `backends.cpp/.h` | Loading the CUDA DLLs, choosing GPUs |
| `progress.h` | A stopped render kept to go on with later |
| `export.cpp/.h` | Max scene -> render data: geometry, materials (Standard, GPU PBR), maps, lights (incl. IES web) |
| `exportenv.cpp/.h` | Environment maps, skies, fog |
| `volumes.cpp/.h` | Smoke and fire: voxel files, particles |
| `rtcore.h` | Ray tracing core shared by CPU and GPU: BVH, materials, maps, lights, path tracer |
| `rtbuild.cpp/.h` | Scene container: BVH builder, textures, sampling tables |
| `cuda/gpukernel.cu` | CUDA back end: multi-GPU progressive/adaptive rendering, buckets, GPU denoiser |
| `grc_api.h` | Interface between the plugin and the CUDA DLL (version-checked) |
| `cpurender.cpp/.h` | Multithreaded CPU fallback renderer |
| `denoise.cpp/.h` | Denoiser (guide images, CPU filter) |
| `mapeval.cpp/.h` | ShadeContext for evaluating Max maps outside a render |
| `pbrmtl.cpp/.h` | GPU PBR Material plugin |
| `gpurender.rc`, `resource.h`, `gpurender.def` | Dialogs, strings, exports |
| `scripts/` | MAXScript tools, including the scatter tool (`GPURender_Scatter.ms`), the ocean generator (`GPURender_Ocean.ms`), smoke and fire (`GPURender_Smoke.ms`, with `GPURender_Blender_Smoke.py` for Blender) and the material converter |
| `tests/` | MAXScript test scenes, probes, test data and the image regression check (see `tests/README.md`) |
| `docs/` | Documentation |

## Requirements not included

The 3ds Max 2009 SDK, Visual Studio and the CUDA Toolkit are not part of this
repository; install them yourself. GPU Render uses Max's own materials, lights
and maps plus its GPU PBR Material; V-Ray scenes are not supported (version 1.0,
which read V-Ray, is kept as a release). The tests use generated CC0 textures and
an HDR sky (`tests/data/cc0`); a commercial texture library some older probes used
is not included (see `tests/README.md`).

## Contributing

Contributions are welcome. See `CONTRIBUTING.md` for the toolchain, code layout,
style and how to test. Please report bugs with the issue template and attach
`gpurender_log.txt`.

## Licence

MIT, see `LICENSE`. Third-party credits and trademarks: `NOTICE.md`.

GPU Render is an independent project. It is not affiliated with, sponsored or
endorsed by Autodesk, Chaos or NVIDIA. 3ds Max, V-Ray, CUDA and Quadro are
trademarks of their owners.
