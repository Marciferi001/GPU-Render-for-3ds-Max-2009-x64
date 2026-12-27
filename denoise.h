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

// Animation: blends the denoised frame with the previous one, seen
// through the previous camera. A pixel reuses its history only where the
// previous frame saw the same surface (depth and normal agree), and the
// history is clamped to the colours around the pixel now, so moving
// objects don't smear. Returns the number of pixels that reused history.
struct TemporalHistory
{
    int w, h;
    RtCamera cam;
    std::vector<float> rgba, depth, normal;
    int outside, badDepth, badNormal;   // last frame: pixels not reused, by reason (for the log)
    TemporalHistory() : w(0), h(0), outside(0), badDepth(0), badNormal(0) {}
};
int TemporalFilter(float* rgba, const DenoiseGuide& g, const RtCamera& cam, TemporalHistory& hist);

// Render elements that don't come from the path tracer: one camera ray
// per pixel (centre) for depth and IDs, aa x aa for the surface colour.
// Cut-out surfaces (opacity below 50%) are looked through.
struct ElementPass
{
    int w, h;
    std::vector<float> z;        // camera-space depth of the centre sample (-1 = background)
    std::vector<int>   tag;      // RtTriShade::tag / RtInstance::tag of it (-1 = background)
    std::vector<int>   mtl;      // material index of it (-1 = background)
    std::vector<float> albedo;   // 3 per pixel: surface colour (maps, no lighting), times coverage
    std::vector<float> cover;    // fraction of the aa x aa samples that hit something
};
void ComputeElementPass(const RtScene& s, int width, int height, int aa, ElementPass& e);

// Post effects on the finished linear rgba image (in place, alpha kept).
// All off at their defaults; amounts are fractions of the light.
struct PostFxSettings
{
    float bloom;        // share of the light spread into a soft halo (0 = off; ~0.03)
    float bloomSize;    // scales the halo and streak lengths (1 = default)
    float glare;        // share of the light spread into spikes (0 = off; ~0.02)
    int   glareSpikes;  // number of spikes (2 = one streak; 4, 6, 8...)
    float glareAngle;   // degrees
    float chromatic;    // lateral chromatic aberration at the corners (0 = off; ~0.003)
    float distortion;   // lens distortion at the corners (> 0 barrel, < 0 pincushion)
    float grain;        // film grain amount (0 = off; ~0.1)
    int   filmic;       // 1: filmic tone curve (only without a Max exposure control)
    unsigned int seed;  // grain pattern
    // Which part of the full picture this is (crop, region, blowup): its corner
    // in full pixels, full pixels per pixel here, the full size.
    float x0, y0, inv, fullW, fullH;
};
void PostEffects(float* rgba, int w, int h, const PostFxSettings& s);

#endif
