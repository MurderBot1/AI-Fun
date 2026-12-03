#include "raytracer/hdri.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <istream>
#include <sstream>

namespace rt {

namespace {
constexpr float kPi = 3.14159265358979f;
float lum(const Vec3& c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}
} // namespace

bool Hdri::set(int width, int height, std::vector<Vec3> pixels) {
    m_width = m_height = 0;
    if (width <= 0 || height <= 0 ||
        pixels.size() != static_cast<size_t>(width) * static_cast<size_t>(height))
        return false;
    m_pixels = std::move(pixels);
    m_weight.assign(m_pixels.size(), 0.0f);
    m_condCdf.assign(m_pixels.size(), 0.0f);
    m_rowCdf.assign(static_cast<size_t>(height), 0.0f);
    m_total = 0;
    std::vector<float> rowSum(static_cast<size_t>(height), 0.0f);
    for (int y = 0; y < height; ++y) {
        const float sinT = std::sin((y + 0.5f) / height * kPi);
        float acc = 0;
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(y) * width + x;
            m_weight[i] = std::max(0.0f, lum(m_pixels[i])) * sinT;
            acc += m_weight[i];
            m_condCdf[i] = acc;
        }
        rowSum[y] = acc;
        m_total += acc;
    }
    float acc = 0;
    for (int y = 0; y < height; ++y) {
        acc += rowSum[y];
        m_rowCdf[y] = m_total > 0 ? acc / m_total : 0.0f;
        for (int x = 0; x < width && rowSum[y] > 0; ++x)
            m_condCdf[static_cast<size_t>(y) * width + x] /= rowSum[y];
    }
    m_width = width;
    m_height = height;
    return true;
}

void Hdri::toTexel(const Vec3& dir, int& x, int& y) const {
    const float phi = std::atan2(dir.z, dir.x) - yaw;
    float u = phi / (2.0f * kPi) + 0.5f;
    u -= std::floor(u);
    const float v = std::acos(std::max(-1.0f, std::min(1.0f, dir.y))) / kPi;
    x = std::min(m_width - 1, static_cast<int>(u * m_width));
    y = std::min(m_height - 1, static_cast<int>(v * m_height));
}

Vec3 Hdri::texelDirection(int x, int y, float jx, float jy) const {
    const float u = (x + jx) / m_width, v = (y + jy) / m_height;
    const float phi = (u - 0.5f) * 2.0f * kPi + yaw;
    const float theta = v * kPi;
    const float s = std::sin(theta);
    return {s * std::cos(phi), std::cos(theta), s * std::sin(phi)};
}

Vec3 Hdri::radiance(const Vec3& dir) const {
    if (!valid())
        return {0, 0, 0};
    int x, y;
    toTexel(dir, x, y);
    return m_pixels[static_cast<size_t>(y) * m_width + x] * intensity;
}

float Hdri::pdf(const Vec3& dir) const {
    if (!valid() || m_total <= 0.0f)
        return 0.0f;
    int x, y;
    toTexel(dir, x, y);
    // P(texel) = w / total with w = luminance * sin(theta at the texel centre). Directions are
    // uniform in (u, v) inside a texel, so the solid-angle density is
    // P * W*H / (2 pi^2 sin(theta at the direction)).
    const float w = m_weight[static_cast<size_t>(y) * m_width + x];
    if (w <= 0.0f)
        return 0.0f;
    const float sinDir = std::max(1e-4f, std::sqrt(std::max(0.0f, 1.0f - dir.y * dir.y)));
    return w / m_total * static_cast<float>(m_width) * static_cast<float>(m_height) /
           (2.0f * kPi * kPi * sinDir);
}

bool Hdri::sample(Rng& rng, Vec3& dir, Vec3& rad, float& pdfOut) const {
    if (!valid() || m_total <= 0.0f)
        return false;
    const float r1 = rng.nextFloat(), r2 = rng.nextFloat();
    const int y =
        static_cast<int>(std::lower_bound(m_rowCdf.begin(), m_rowCdf.end(), r1) - m_rowCdf.begin());
    const int row = std::min(y, m_height - 1);
    const float* cdf = &m_condCdf[static_cast<size_t>(row) * m_width];
    const int x =
        std::min(m_width - 1, static_cast<int>(std::lower_bound(cdf, cdf + m_width, r2) - cdf));
    dir = texelDirection(x, row, rng.nextFloat(), rng.nextFloat());
    rad = m_pixels[static_cast<size_t>(row) * m_width + x] * intensity;
    pdfOut = pdf(dir);
    return pdfOut > 0.0f;
}

namespace {
bool readLine(std::istream& in, std::string& line) {
    return static_cast<bool>(std::getline(in, line));
}
} // namespace

bool loadHdr(std::istream& in, Hdri& out, std::string& error) {
    std::string line;
    if (!readLine(in, line) || line.compare(0, 2, "#?") != 0) {
        error = "not a Radiance .hdr file";
        return false;
    }
    bool rgbe = false;
    while (readLine(in, line) && !line.empty()) {
        if (line.rfind("FORMAT=", 0) == 0)
            rgbe = line.find("32-bit_rle_rgbe") != std::string::npos;
    }
    if (!rgbe) {
        error = "unsupported .hdr format (need 32-bit_rle_rgbe)";
        return false;
    }
    if (!readLine(in, line)) {
        error = "missing resolution line";
        return false;
    }
    char ys[3], xs[3];
    int h, w;
    if (std::sscanf(line.c_str(), "%2s %d %2s %d", ys, &h, xs, &w) != 4 ||
        std::string(ys) != "-Y" || std::string(xs) != "+X" || w <= 0 || h <= 0 || w > 16384 ||
        h > 16384) {
        error = "unsupported resolution line '" + line + "' (need -Y h +X w)";
        return false;
    }

    std::vector<Vec3> pixels(static_cast<size_t>(w) * h);
    std::vector<uint8_t> scan(static_cast<size_t>(w) * 4);
    auto decode = [&](const uint8_t* p) -> Vec3 {
        if (p[3] == 0)
            return {0, 0, 0};
        const float f = std::ldexp(1.0f, static_cast<int>(p[3]) - (128 + 8));
        return {p[0] * f, p[1] * f, p[2] * f};
    };
    for (int y = 0; y < h; ++y) {
        uint8_t head[4];
        if (!in.read(reinterpret_cast<char*>(head), 4)) {
            error = "truncated image data";
            return false;
        }
        if (w >= 8 && w < 32768 && head[0] == 2 && head[1] == 2 && !(head[2] & 0x80)) {
            if (((head[2] << 8) | head[3]) != w) {
                error = "scanline width mismatch";
                return false;
            }
            for (int c = 0; c < 4; ++c) { // each channel is stored separately, run-length coded
                int x = 0;
                while (x < w) {
                    int count = in.get();
                    if (count == EOF) {
                        error = "truncated image data";
                        return false;
                    }
                    if (count > 128) {
                        count -= 128;
                        const int v = in.get();
                        if (v == EOF || x + count > w) {
                            error = "corrupt run";
                            return false;
                        }
                        for (int k = 0; k < count; ++k)
                            scan[static_cast<size_t>(x++) * 4 + c] = static_cast<uint8_t>(v);
                    } else {
                        if (count == 0 || x + count > w) {
                            error = "corrupt run";
                            return false;
                        }
                        for (int k = 0; k < count; ++k) {
                            const int v = in.get();
                            if (v == EOF) {
                                error = "truncated image data";
                                return false;
                            }
                            scan[static_cast<size_t>(x++) * 4 + c] = static_cast<uint8_t>(v);
                        }
                    }
                }
            }
        } else { // flat pixels; the 4 bytes already read are the first pixel
            std::copy(head, head + 4, scan.begin());
            if (w > 1 && !in.read(reinterpret_cast<char*>(&scan[4]),
                                  static_cast<std::streamsize>(w - 1) * 4)) {
                error = "truncated image data";
                return false;
            }
        }
        for (int x = 0; x < w; ++x)
            pixels[static_cast<size_t>(y) * w + x] = decode(&scan[static_cast<size_t>(x) * 4]);
    }
    if (!out.set(w, h, std::move(pixels))) {
        error = "bad dimensions";
        return false;
    }
    return true;
}

bool loadHdrFile(const std::string& path, Hdri& out, std::string& error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "cannot open " + path;
        return false;
    }
    return loadHdr(f, out, error);
}

} // namespace rt
