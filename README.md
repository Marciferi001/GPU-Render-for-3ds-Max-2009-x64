# GPU Render 1.0 for 3ds Max 2009 x64

![GPU Render: test scene with path-traced global illumination](docs/img/gi_1440p.jpg)

CUDA-accelerated ray tracer / path tracer for 3ds Max 2009 (64-bit).
Full documentation: [`docs/GPU_Render_Documentation.md`](docs/GPU_Render_Documentation.md)
(also as `.docx`: changelog, settings,
how to use each feature, troubleshooting).

## Build

| Part | Tools | Command | Output |
|---|---|---|---|
| Max plugin | Visual Studio 2005 SP1, 3ds Max 2009 SDK (`C:\SDK\maxsdk`) | `build.bat` (or `GPURender.sln`) | `build\gpurender.dlr` |
| CUDA back end | CUDA 8.0, Visual Studio 2015 | `build_cuda.bat` | `build\gpurender_cuda.dll` |

`build.bat install` also copies the plugin into Max's plugins folder.
Logs: `build.log`, `build_cuda.log`.

## Install

Close Max, copy **both** `gpurender.dlr` and `gpurender_cuda.dll` into
`3ds Max 2009\plugins`, start Max and choose **GPU Render** in Render Setup.

## Source layout

| File | Contents |
|---|---|
| `gpurender.cpp` | Renderer plugin: settings rollup, render flow, CUDA DLL loading |
| `export.cpp/.h` | Max scene -> render data: geometry, materials (Standard, PBR, V-Ray), maps, lights, IES, environment |
| `rtcore.h` | Ray tracing core shared by CPU and GPU: BVH, materials, maps, lights, path tracer |
| `rtbuild.cpp/.h` | Scene container: BVH builder, textures, sampling tables |
| `cuda/gpukernel.cu` | CUDA back end: multi-GPU progressive/adaptive rendering, buckets, GPU denoiser |
| `grc_api.h` | Interface between the plugin and the CUDA DLL (version-checked) |
| `cpurender.cpp/.h` | Multithreaded CPU fallback renderer |
| `denoise.cpp/.h` | Denoiser (guide images, CPU filter) |
| `mapeval.cpp/.h` | ShadeContext for evaluating Max maps outside a render |
| `pbrmtl.cpp/.h` | GPU PBR Material plugin |
| `gpurender.rc`, `resource.h`, `gpurender.def` | Dialogs, strings, exports |
| `tests/` | MAXScript test scenes, probes, test data and outputs (see `tests/README.md`) |
| `docs/` | Documentation |

## Requirements not included

The 3ds Max 2009 SDK, Visual Studio and the CUDA Toolkit are not part of this
repository; install them yourself. V-Ray is optional (only needed to render
V-Ray scenes). Test textures and HDR skies are not included (see `tests/README.md`).

## Contributing

Contributions are welcome. See `CONTRIBUTING.md` for the toolchain, code layout,
style and how to test. Please report bugs with the issue template and attach
`gpurender_log.txt`.

## Licence

MIT, see `LICENSE`. Third-party credits and trademarks: `NOTICE.md`.

GPU Render is an independent project. It is not affiliated with, sponsored or
endorsed by Autodesk, Chaos or NVIDIA. 3ds Max, V-Ray, CUDA and Quadro are
trademarks of their owners.
