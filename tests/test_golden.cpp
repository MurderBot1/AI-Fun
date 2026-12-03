#include "doctest/doctest.h"
#include "raytracer/base64.h"
#include "raytracer/presets.h"
#include "raytracer/renderer.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// Golden-image tests: render each preset small and compare with a committed reference. Rendering
// is deterministic on one machine but floating-point details differ between compilers/platforms,
// so the comparison tolerates small per-pixel differences rather than demanding identical bytes.
// To refresh the references after an intentional rendering change:
//   GOLDEN_UPDATE=1 ./bin/Release-*/tests -tc="golden*"     (run from the repository root)

namespace {
constexpr int kW = 64, kH = 36, kSpp = 64;

std::vector<uint8_t> renderPreset(rt::ScenePreset preset) {
    rt::Renderer r(kW, kH);
    r.setScene(rt::makePresetScene(preset));
    r.setCamera(rt::presetCamera(preset).toCamera());
    for (int i = 0; i < kSpp; ++i)
        r.step();
    std::vector<uint8_t> rgba;
    r.copyFrame(rgba);
    return rgba;
}

bool writeRgbPpm(const std::string& path, const std::vector<uint8_t>& rgba) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f)
        return false;
    std::fprintf(f, "P6\n%d %d\n255\n", kW, kH);
    for (size_t i = 0; i < rgba.size(); i += 4)
        std::fwrite(&rgba[i], 1, 3, f);
    std::fclose(f);
    return true;
}

bool readRgbPpm(const std::string& path, std::vector<uint8_t>& rgb) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f)
        return false;
    int w = 0, h = 0, maxv = 0;
    const bool header = std::fscanf(f, "P6 %d %d %d", &w, &h, &maxv) == 3 && w == kW && h == kH &&
                        maxv == 255 && std::fgetc(f) != EOF;
    rgb.resize(static_cast<size_t>(kW) * kH * 3);
    const bool body = header && std::fread(rgb.data(), 1, rgb.size(), f) == rgb.size();
    std::fclose(f);
    return body;
}

void checkGolden(rt::ScenePreset preset) {
    const std::string path = std::string("tests/golden/") + rt::presetId(preset) + ".ppm";
    const std::vector<uint8_t> got = renderPreset(preset);
    if (std::getenv("GOLDEN_UPDATE")) {
        REQUIRE_MESSAGE(writeRgbPpm(path, got), "cannot write " << path);
        return;
    }
    std::vector<uint8_t> want;
    REQUIRE_MESSAGE(readRgbPpm(path, want),
                    "missing/invalid " << path
                                       << " (run from the repo root; GOLDEN_UPDATE=1 regenerates)");
    // Compare 4x4 block averages: robust against platform-dependent noise realisations (libm and
    // compiler differences change which random paths diverge), yet it still catches real changes
    // in lighting, geometry, materials or colour.
    constexpr int kB = 4, bw = kW / kB, bh = kH / kB + (kH % kB ? 1 : 0);
    std::vector<double> blockDiff;
    double sum = 0.0, worst = 0.0;
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx)
            for (int c = 0; c < 3; ++c) {
                double a = 0.0, b = 0.0;
                int n = 0;
                for (int y = by * kB; y < std::min(kH, by * kB + kB); ++y)
                    for (int x = bx * kB; x < bx * kB + kB; ++x, ++n) {
                        a += got[(y * kW + x) * 4 + c];
                        b += want[(y * kW + x) * 3 + c];
                    }
                const double d = std::fabs(a - b) / n;
                sum += d;
                if (c == 1)
                    blockDiff.push_back(std::round(a / n - b / n));
                worst = std::max(worst, d);
            }
    const double mae = sum / (bw * bh * 3.0);
    std::fprintf(stderr, "golden %s: block mean abs error %.2f, worst block %.1f (of 255)\n",
                 rt::presetId(preset), mae, worst);
    if (mae >= 6.0 ||
        worst >= 40.0) { // diagnostics for other platforms: signed green diff per block
        std::vector<uint8_t> rgb;
        for (size_t i = 0; i < got.size(); i += 4)
            rgb.insert(rgb.end(), got.begin() + i, got.begin() + i + 3);
        std::fprintf(stderr, "GOLDEN_GOT_BASE64 %s %s\n", rt::presetId(preset),
                     rt::base64Encode(rgb).c_str());
        std::fprintf(stderr, "signed green block differences (got - golden), %d per row:\n", bw);
        for (size_t i = 0; i < blockDiff.size(); ++i)
            std::fprintf(stderr, "%5.0f%s", blockDiff[i], (i + 1) % bw == 0 ? "\n" : "");
    }
    INFO("block mean abs error " << mae << ", worst block " << worst);
    CHECK(mae < 6.0);
    CHECK(worst < 40.0);
}
} // namespace

TEST_CASE("golden: showcase") {
    checkGolden(rt::ScenePreset::Showcase);
}
TEST_CASE("golden: cornell") {
    checkGolden(rt::ScenePreset::Cornell);
}
TEST_CASE("golden: glass gallery") {
    checkGolden(rt::ScenePreset::GlassGallery);
}
