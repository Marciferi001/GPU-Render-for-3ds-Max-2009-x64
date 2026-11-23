# Notices

All source code in this repository is original work released under the MIT
licence (see `LICENSE`). No Autodesk, Chaos or NVIDIA source code or files are
included. Building requires your own copies of the 3ds Max 2009 SDK, Visual
Studio and the CUDA Toolkit, under their own licences.

## Published methods

These are independent implementations of published algorithms:

- Improved Perlin noise (Ken Perlin, 2002)
- Cellular noise (Steven Worley, 1996)
- Edge-avoiding A-trous wavelet filter (Dammertz et al., 2010) and
  spatiotemporal variance-guided filtering (Schied et al., 2017), for the denoiser
- Multiple importance sampling and the power heuristic (Veach and Guibas, 1995)
- GGX microfacet distribution (Walter et al., 2007)
- Colour temperature to RGB approximation (Tanner Helland)

## Compatibility

GPU Render reads 3ds Max and V-Ray scene data (class IDs and parameter names)
through the public 3ds Max SDK so it can render existing scenes. Its procedural
maps reproduce the look of Max's maps with their own code.

## Trademarks

Autodesk and 3ds Max are registered trademarks of Autodesk, Inc. V-Ray is a
registered trademark of Chaos Software. NVIDIA, CUDA and Quadro are trademarks
of NVIDIA Corporation. Other names belong to their owners. This project is not
affiliated with, sponsored or endorsed by Autodesk, Chaos or NVIDIA.
