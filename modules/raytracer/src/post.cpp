#include "raytracer/post.h"

#include <algorithm>

namespace rt {

namespace {
float clamp01(float v) {
    return std::min(1.0f, std::max(0.0f, v));
}

// Narkowicz's fit of the ACES filmic curve.
float acesChannel(float x) {
    return clamp01((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

// Separable box blur, applied several times to approximate a Gaussian. Edges clamp.
void blurPass(std::vector<Vec3>& img, std::vector<Vec3>& tmp, int w, int h, int radius) {
    const float norm = 1.0f / static_cast<float>(2 * radius + 1);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            Vec3 sum{0, 0, 0};
            for (int k = -radius; k <= radius; ++k)
                sum += img[static_cast<size_t>(y) * w + std::min(w - 1, std::max(0, x + k))];
            tmp[static_cast<size_t>(y) * w + x] = sum * norm;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            Vec3 sum{0, 0, 0};
            for (int k = -radius; k <= radius; ++k)
                sum += tmp[static_cast<size_t>(std::min(h - 1, std::max(0, y + k))) * w + x];
            img[static_cast<size_t>(y) * w + x] = sum * norm;
        }
}
} // namespace

Vec3 toneMap(const Vec3& c, ToneMap mode) {
    switch (mode) {
    case ToneMap::Clamp:
        return {clamp01(c.x), clamp01(c.y), clamp01(c.z)};
    case ToneMap::Reinhard:
        // Colour-preserving: compress by luminance rather than per channel.
        {
            const float l = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
            const float scale = l > 0.0f ? 1.0f / (1.0f + l) : 1.0f;
            Vec3 r = c * scale;
            const float peak = maxComponent(r);
            if (peak > 1.0f)
                r = r * (1.0f / peak); // keep hue: shrink all channels together, never clip one
            return {clamp01(r.x), clamp01(r.y), clamp01(r.z)};
        }
    case ToneMap::ACES:
        return {acesChannel(c.x), acesChannel(c.y), acesChannel(c.z)};
    }
    return c;
}

void applyPost(std::vector<Vec3>& image, int width, int height, const PostParams& p) {
    const size_t n = static_cast<size_t>(width) * height;
    if (image.size() != n || n == 0)
        return;

    for (Vec3& c : image)
        c = c * p.exposure;

    if (p.bloom > 0.0f) {
        // Bright-pass, blur (3 passes ~ Gaussian) at a radius proportional to the image, add back.
        std::vector<Vec3> glow(n), tmp(n);
        for (size_t i = 0; i < n; ++i) {
            const Vec3& c = image[i];
            const float peak = maxComponent(c);
            glow[i] =
                peak > p.bloomThreshold ? c * ((peak - p.bloomThreshold) / peak) : Vec3{0, 0, 0};
        }
        const int radius = std::max(1, std::max(width, height) / 100);
        for (int pass = 0; pass < 3; ++pass)
            blurPass(glow, tmp, width, height, radius);
        for (size_t i = 0; i < n; ++i)
            image[i] += glow[i] * p.bloom;
    }

    for (Vec3& c : image)
        c = toneMap(c, p.toneMap);
}

} // namespace rt
