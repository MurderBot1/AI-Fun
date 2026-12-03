#pragma once

#include "raytracer/math.h"

#include <vector>

namespace rt {

enum class ToneMap { Clamp, Reinhard, ACES };

// Display-side processing applied to the linear, averaged image before gamma encoding.
struct PostParams {
    ToneMap toneMap = ToneMap::Clamp; // Clamp = hard clip at 1.0 (the original behaviour)
    float exposure = 1.0f;            // linear multiplier applied first
    float bloom = 0.0f;               // strength of the glow added around bright areas; 0 = off
    float bloomThreshold = 1.0f;      // linear brightness above which pixels glow
};

// Maps one linear channel/colour to [0, 1].
Vec3 toneMap(const Vec3& linear, ToneMap mode);

// Applies exposure, bloom and the tone curve in place. Output is display-linear in [0, 1].
void applyPost(std::vector<Vec3>& image, int width, int height, const PostParams& params);

} // namespace rt
