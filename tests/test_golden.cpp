#include "doctest/doctest.h"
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
constexpr int kW = 64, kH = 36, kSpp = 16;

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
    double sum = 0.0;
    int bigDiffs = 0;
    for (int p = 0; p < kW * kH; ++p) {
        int worst = 0;
        for (int c = 0; c < 3; ++c) {
            const int d = std::abs(int(got[p * 4 + c]) - int(want[p * 3 + c]));
            sum += d;
            worst = std::max(worst, d);
        }
        bigDiffs += worst > 48;
    }
    const double mae = sum / (kW * kH * 3.0);
    INFO("mean abs error " << mae << ", pixels off by >48: " << bigDiffs);
    CHECK(mae < 2.0);
    CHECK(bigDiffs <= kW * kH / 50); // at most 2% of pixels may differ strongly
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
