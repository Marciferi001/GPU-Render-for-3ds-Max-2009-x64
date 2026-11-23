# Contributing to GPU Render

Thanks for helping! Bug reports, test scenes, fixes and new features are all welcome.

## Before you start

- For anything bigger than a small fix, open an issue first so we can agree on the approach.
- By contributing you agree that your work is released under the MIT licence (`LICENSE`).
- Only submit code you wrote yourself or that is under a compatible licence. Do not copy
  code from the 3ds Max SDK samples, V-Ray or other closed-source products, and do not
  add textures, HDR skies or other assets you don't have the right to share.

## What you need

The toolchain is old, because 3ds Max 2009 is:

| Part | Tools |
|---|---|
| Max plugin (`gpurender.dlr`) | Visual Studio 2005 **SP1**, 3ds Max 2009 x64 SDK |
| CUDA back end (`gpurender_cuda.dll`) | CUDA Toolkit 8.0, Visual Studio 2015 |
| Testing | 3ds Max 2009 x64, an NVIDIA GPU (Fermi or newer); V-Ray 1.50 for V-Ray tests |

`build.bat` and `build_cuda.bat` take the SDK and Max folders from the `MAXSDK` and `MAXDIR`
environment variables (see the top of `build.bat`).

You can still help without the full setup: the core in `rtcore.h` is plain C++ and
compiles with any modern compiler, so maths and sampling changes can be prototyped on
their own.

## How the code fits together

- `rtcore.h` is shared by the CPU (VS2005) and the GPU (CUDA). Keep it C++03-compatible:
  no `auto`, lambdas or `nullptr`, and mark functions `RT_FUNC`.
- The plugin and the CUDA DLL talk through `grc_api.h`. If you change any struct in
  `rtcore.h` or the API, bump `GRC_API_VERSION` so mismatched builds are refused.
- The plugin and CUDA DLL are built by different compilers: never pass STL types or
  memory ownership across the DLL boundary.
- See `README.md` for the file layout and `docs/` for how features behave.

## Style

- 4 spaces, braces on their own line, CRLF line endings (`.gitattributes` handles this).
- Short comments that explain *why*; keep the file header comments up to date.
- Log anything the user should know through `GrLog` in plain language.

## Testing

1. Build both parts and copy them into Max's `plugins` folder.
2. Copy `tests/config.example.ms` to `tests/config.ms` and set your paths.
3. Run the scene tests that cover your change (`tests/README.md` lists them) and compare
   with the renders in `tests/output/`.
4. Attach before/after images and the relevant part of `gpurender_log.txt` to your pull request.

## Pull requests

- One topic per pull request, with a clear description of what changed and why.
- Add a line to the changelog in `docs/GPU_Render_Documentation.md` for user-visible changes.
