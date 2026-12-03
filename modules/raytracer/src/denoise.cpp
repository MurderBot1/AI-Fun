#include "raytracer/denoise.h"

#include <algorithm>

namespace rt {

void denoise(const std::vector<Vec3>& color, const GuideBuffers& guide, int width, int height,
             uint32_t samples, const DenoiseParams& params, std::vector<Vec3>& out) {
    const size_t n = static_cast<size_t>(width) * height;
    out = color;
    if (n == 0 || color.size() != n || guide.albedo.size() != n || guide.normal.size() != n ||
        guide.depth.size() != n || guide.variance.size() != n)
        return;

    // Remove the albedo so only (noisy) lighting is filtered.
    std::vector<Vec3> a(n), b(n);
    for (size_t i = 0; i < n; ++i) {
        const Vec3 al = guide.albedo[i];
        a[i] = {color[i].x / std::max(al.x, 0.02f), color[i].y / std::max(al.y, 0.02f),
                color[i].z / std::max(al.z, 0.02f)};
    }

    // Per-pixel noise level (std-dev of the demodulated luminance), smoothed over 3x3 because a
    // variance estimated from a handful of samples is itself very noisy.
    auto lum = [](const Vec3& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
    std::vector<float> sigma(n);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            float sum = 0;
            int cnt = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= width || yy >= height)
                        continue;
                    const size_t q = static_cast<size_t>(yy) * width + xx;
                    const float la = std::max(lum(guide.albedo[q]), 0.02f);
                    sum += guide.variance[q] / (la * la);
                    ++cnt;
                }
            sigma[static_cast<size_t>(y) * width + x] = std::sqrt(sum / cnt);
        }
    (void)samples;
    const float invN = 1.0f / (2.0f * params.normalSigma * params.normalSigma);
    const float kernel[3] = {3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 16.0f}; // B3 spline taps 0, +-1, +-2

    for (int it = 0; it < params.iterations; ++it) {
        const int step = 1 << it;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const size_t p = static_cast<size_t>(y) * width + x;
                const Vec3 np = guide.normal[p];
                if (dot(np, np) < 0.5f) {
                    b[p] = a[p]; // mirror-like pixel: leave alone
                    continue;
                }
                const float dp = guide.depth[p];
                const float lp = lum(a[p]);
                const float tol = params.colorSigma * sigma[p] + 1e-4f;
                Vec3 sum{0, 0, 0};
                float wsum = 0;
                for (int dy = -2; dy <= 2; ++dy) {
                    const int yy = y + dy * step;
                    if (yy < 0 || yy >= height)
                        continue;
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int xx = x + dx * step;
                        if (xx < 0 || xx >= width)
                            continue;
                        const size_t q = static_cast<size_t>(yy) * width + xx;
                        const Vec3 nq = guide.normal[q];
                        if (dot(nq, nq) < 0.5f)
                            continue;
                        const Vec3 dn = np - nq;
                        const float ddepth =
                            std::fabs(dp - guide.depth[q]) / (dp * params.depthSigma + 1e-4f);
                        const float w =
                            kernel[std::abs(dx)] * kernel[std::abs(dy)] *
                            std::exp(-std::min(std::fabs(lp - lum(a[q])) / tol, 30.0f)) *
                            std::exp(-dot(dn, dn) * invN) * std::exp(-ddepth * ddepth);
                        sum += a[q] * w;
                        wsum += w;
                    }
                }
                b[p] = wsum > 0 ? sum / wsum : a[p];
            }
        }
        a.swap(b);
    }

    for (size_t i = 0; i < n; ++i)
        out[i] = dot(guide.normal[i], guide.normal[i]) < 0.5f ? color[i] : a[i] * guide.albedo[i];
}

} // namespace rt
