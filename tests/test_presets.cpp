#include "raytracer/presets.h"
#include "raytracer/renderer.h"

#include <doctest/doctest.h>

#include <set>
#include <string>

using namespace rt;

TEST_CASE("Preset ids round-trip and names are unique") {
    std::set<std::string> ids, names;
    for (int i = 0; i < kScenePresetCount; ++i) {
        const ScenePreset p = static_cast<ScenePreset>(i);
        ids.insert(presetId(p));
        names.insert(presetName(p));
        ScenePreset back;
        REQUIRE(presetFromId(presetId(p), back));
        CHECK(back == p);
    }
    CHECK(ids.size() == static_cast<size_t>(kScenePresetCount));
    CHECK(names.size() == static_cast<size_t>(kScenePresetCount));
    ScenePreset p;
    CHECK(presetFromId("CORNELL", p)); // case-insensitive
    CHECK(p == ScenePreset::Cornell);
    CHECK_FALSE(presetFromId("nope", p));
    CHECK_FALSE(presetFromId(nullptr, p));
}

TEST_CASE("Every preset renders a lit, non-degenerate image") {
    for (int i = 0; i < kScenePresetCount; ++i) {
        const ScenePreset preset = static_cast<ScenePreset>(i);
        CAPTURE(presetName(preset));
        auto scene = makePresetScene(preset);
        REQUIRE(scene->primitiveCount() > 5);

        const Camera cam = presetCamera(preset).toCamera();
        CHECK(std::isfinite(cam.position.x + cam.position.y + cam.position.z));

        Renderer r(48, 32, 2);
        r.setScene(scene);
        r.setCamera(cam);
        for (int s = 0; s < 6; ++s)
            r.step();
        std::vector<uint8_t> img;
        r.copyFrame(img);
        long sum = 0;
        int lit = 0;
        for (size_t k = 0; k < img.size(); k += 4) {
            const int v = img[k] + img[k + 1] + img[k + 2];
            sum += v;
            lit += v > 30;
        }
        CHECK(lit > 48 * 32 / 4);
        CHECK(sum < 255L * 3 * 48 * 32 * 9 / 10); // not blown out
    }
}

TEST_CASE("The Cornell box is lit only by its ceiling light and has coloured side walls") {
    auto scene = makePresetScene(ScenePreset::Cornell);
    CHECK(scene->lightCount() == 2); // one quad light = two triangles

    Renderer r(64, 64, 2);
    r.setScene(scene);
    r.setCamera(presetCamera(ScenePreset::Cornell).toCamera());
    for (int s = 0; s < 32; ++s)
        r.step();
    std::vector<uint8_t> img;
    r.copyFrame(img);
    auto px = [&](int x, int y, int c) { return img[(y * 64 + x) * 4 + c]; };
    // Left wall reads red, right wall reads green.
    CHECK(px(12, 32, 0) > px(12, 32, 1) + 20);
    CHECK(px(52, 32, 1) > px(52, 32, 0) + 20);
}
