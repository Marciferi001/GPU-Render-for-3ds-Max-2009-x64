/**********************************************************************
    denoise.h - edge-aware denoiser for path-traced images

    An a-trous wavelet filter (Dammertz et al. 2010, with the variance
    guidance of SVGF), run on the CPU after rendering. It averages each
    pixel with neighbours that see the same surface: similar normal,
    depth and texture colour, and similar brightness relative to the
    local noise. Texture colour (albedo) is divided out before filtering
    and multiplied back after, so textures stay sharp.

    The guide images come from one extra camera ray per pixel. Through
    mirrors and clear glass the guide follows the ray to what is seen in
    them, so reflections and refractions are filtered by their content.
 **********************************************************************/
#ifndef GPURENDER_DENOISE_H
#define GPURENDER_DENOISE_H

#include <vector>
#include "rtcore.h"

struct DenoiseGuide
{
    int w, h;
    std::vector<float> normal;   // 3 per pixel (0 = background)
    std::vector<float> depth;    // camera distance (-1 = background)
    std::vector<float> albedo;   // 3 per pixel, texture colour to divide out
};

// Traces the guide images (multithreaded).
void DenoiseComputeGuide(const RtScene& s, int width, int height, DenoiseGuide& g);

// Filters rgba (width*height*4 floats) in place; alpha is kept.
// strength 0..1 blends between the noisy and the filtered image.
void DenoiseImage(float* rgba, const DenoiseGuide& g, float strength);

#endif
