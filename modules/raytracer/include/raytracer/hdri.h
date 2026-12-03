#pragma once

#include "raytracer/math.h"

#include <iosfwd>
#include <string>
#include <vector>

namespace rt {

// Equirectangular environment map with luminance-based importance sampling. Lookups are
// nearest-texel so the sampling density matches the radiance function exactly (needed for MIS).
class Hdri {
  public:
    // pixels: width*height linear RGB, row 0 = straight up. Returns false for bad dimensions.
    bool set(int width, int height, std::vector<Vec3> pixels);

    bool valid() const { return m_width > 0; }
    int width() const { return m_width; }
    int height() const { return m_height; }

    float intensity = 1.0f; // radiance multiplier
    float yaw = 0.0f;       // rotation about the vertical axis, radians

    Vec3 radiance(const Vec3& dir) const;
    // Samples a direction proportionally to luminance. Returns false if the map is black.
    bool sample(Rng& rng, Vec3& dir, Vec3& radiance, float& pdf) const;
    // Solid-angle density sample() would produce `dir` with (0 for a black texel).
    float pdf(const Vec3& dir) const;

  private:
    void toTexel(const Vec3& dir, int& x, int& y) const;
    Vec3 texelDirection(int x, int y, float jx, float jy) const;

    int m_width = 0, m_height = 0;
    std::vector<Vec3> m_pixels;
    std::vector<float> m_rowCdf;  // cumulative weight per row, normalised to 1
    std::vector<float> m_condCdf; // per row: cumulative weight along the row, normalised to 1
    std::vector<float> m_weight;  // luminance * sin(theta) per texel
    float m_total = 0;            // sum of m_weight
};

// Reads a Radiance .hdr (RGBE) image, flat or run-length encoded. On failure returns false and
// sets `error`.
bool loadHdr(std::istream& in, Hdri& out, std::string& error);
bool loadHdrFile(const std::string& path, Hdri& out, std::string& error);

} // namespace rt
