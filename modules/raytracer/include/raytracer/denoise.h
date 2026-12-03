#pragma once

#include "raytracer/math.h"

#include <vector>

namespace rt {

// Per-pixel first-hit data used to guide the denoiser (all averaged over the samples taken).
struct GuideBuffers {
    std::vector<Vec3> albedo; // surface colour at the first hit (white for the sky/glass)
    std::vector<Vec3> normal; // zero-length = "do not filter" (mirror-like first hit)
    std::vector<float> depth; // distance to the first hit
    // Variance of the *mean* radiance luminance per pixel (sample variance / N). The filter widens
    // where this is large and backs off where the image is already clean.
    std::vector<float> variance;
};

struct DenoiseParams {
    int iterations = 5;      // a-trous passes; the filter footprint doubles each time
    float colorSigma = 2.0f; // luminance edge-stop, in standard deviations of the pixel noise
    float normalSigma = 0.25f;
    float depthSigma = 0.06f; // relative to the pixel's depth
};

// Edge-avoiding a-trous wavelet filter (variance-guided, in the spirit of SVGF). `color` is the
// mean radiance per pixel after `samples` samples. Works on albedo-demodulated irradiance so
// textures/colour edges stay sharp. Writes `out` (same size as `color`).
void denoise(const std::vector<Vec3>& color, const GuideBuffers& guide, int width, int height,
             uint32_t samples, const DenoiseParams& params, std::vector<Vec3>& out);

} // namespace rt
