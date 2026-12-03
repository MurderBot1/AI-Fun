#include "raytracer/renderer.h"

#include <doctest/doctest.h>

using namespace rt;

TEST_CASE("Checker alternates between its two colours along every axis") {
    Texture t;
    t.type = TextureType::Checker;
    t.colorA = {1, 1, 1};
    t.colorB = {0, 0, 0};
    t.scale = 1.0f;
    CHECK(t.sample({0.5f, 0.5f, 0.5f}, 0, 0).x != t.sample({1.5f, 0.5f, 0.5f}, 0, 0).x);
    CHECK(t.sample({0.5f, 0.5f, 0.5f}, 0, 0).x != t.sample({0.5f, 1.5f, 0.5f}, 0, 0).x);
    CHECK(t.sample({0.5f, 0.5f, 0.5f}, 0, 0).x != t.sample({0.5f, 0.5f, 1.5f}, 0, 0).x);
    CHECK(t.sample({0.5f, 0.5f, 0.5f}, 0, 0).x == t.sample({2.5f, 0.5f, 0.5f}, 0, 0).x);
    // Negative coordinates keep alternating (floor, not truncation).
    CHECK(t.sample({-0.5f, 0.5f, 0.5f}, 0, 0).x != t.sample({0.5f, 0.5f, 0.5f}, 0, 0).x);
}

TEST_CASE("Noise and marble are deterministic, bounded and actually vary") {
    for (TextureType ty : {TextureType::Noise, TextureType::Marble}) {
        Texture t;
        t.type = ty;
        t.colorA = {0, 0, 0};
        t.colorB = {1, 1, 1};
        t.scale = 2.0f;
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < 500; ++i) {
            const Vec3 p{i * 0.173f, i * 0.071f, i * 0.31f};
            const Vec3 c = t.sample(p, 0, 0);
            CHECK(c.x >= 0.0f);
            CHECK(c.x <= 1.0f);
            CHECK(c.x == t.sample(p, 0, 0).x);
            lo = std::min(lo, c.x);
            hi = std::max(hi, c.x);
        }
        CHECK(hi - lo > 0.3f);
        // Smooth: nearby points give nearby values.
        CHECK(std::fabs(t.sample({1, 1, 1}, 0, 0).x - t.sample({1.001f, 1, 1}, 0, 0).x) < 0.05f);
    }
}

TEST_CASE("Image texture samples texels, flips v and tiles") {
    // 2x2: top row red, green; bottom row blue, white.
    std::vector<uint8_t> px = {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255};
    const Texture t = Texture::image(2, 2, px, 1.0f);
    auto at = [&](float u, float v) { return t.sample({}, u, v); };
    CHECK(at(0.25f, 0.75f).x == doctest::Approx(1.0f)); // top-left = red
    CHECK(at(0.75f, 0.75f).y == doctest::Approx(1.0f)); // top-right = green
    CHECK(at(0.25f, 0.25f).z == doctest::Approx(1.0f)); // bottom-left = blue
    CHECK(at(0.75f, 0.25f).x == doctest::Approx(1.0f));
    CHECK(at(0.75f, 0.25f).y == doctest::Approx(1.0f)); // bottom-right = white
    CHECK(at(1.25f, 0.75f).x == doctest::Approx(1.0f)); // wraps
    CHECK(at(-0.75f, 0.75f).x == doctest::Approx(1.0f));
    Texture tiled = Texture::image(2, 2, px, 2.0f);
    CHECK(tiled.sample({}, 0.625f, 0.875f).x == doctest::Approx(1.0f)); // second tile, top-left
    // Missing / short data falls back to colorA instead of reading out of bounds.
    Texture bad = Texture::image(4, 4, std::vector<uint8_t>(3), 1.0f);
    bad.colorA = {0.5f, 0.5f, 0.5f};
    CHECK(bad.sample({}, 0.5f, 0.5f).x == doctest::Approx(0.5f));
}

TEST_CASE("Scene::albedoAt multiplies the material colour by its texture") {
    Scene s;
    Texture checker;
    checker.type = TextureType::Checker;
    checker.colorA = {1, 1, 1};
    checker.colorB = {0, 0, 0};
    Material m;
    m.albedo = {0.5f, 0.25f, 1.0f};
    m.texture = s.addTexture(checker);
    const int tex = s.addMaterial(m);
    const int flat = s.addMaterial({});
    s.addPlane({0, 0, 0}, {0, 1, 0}, tex, 10.0f);
    s.addSphere({{0, 2, 0}, 0.5f, flat});
    s.build();

    Hit h;
    REQUIRE(s.intersect({{0.1f, 3, 0.1f}, {0, -1, 0}}, 1e-3f, 1e30f, h)); // hits the sphere
    CHECK(h.material == flat);
    CHECK(s.albedoAt(h).x == doctest::Approx(0.8f)); // untextured: plain albedo
    CHECK(h.v >= 0.0f);
    CHECK(h.v <= 1.0f);
    CHECK(h.u >= 0.0f);
    CHECK(h.u <= 1.0f);

    REQUIRE(s.intersect({{3.5f, 3, 0.5f}, {0, -1, 0}}, 1e-3f, 1e30f, h)); // floor
    CHECK(h.material == tex);
    const Vec3 a = s.albedoAt(h);
    const bool white = a.x == doctest::Approx(0.5f);
    CHECK((white || a.x == doctest::Approx(0.0f)));
    if (white)
        CHECK(a.y == doctest::Approx(0.25f));
}

TEST_CASE("Textured floor renders with visible checker contrast") {
    auto s = std::make_shared<Scene>();
    Texture checker;
    checker.type = TextureType::Checker;
    checker.colorA = {1, 1, 1};
    checker.colorB = {0.05f, 0.05f, 0.05f};
    checker.scale = 1.0f;
    Material floorMat;
    floorMat.texture = s->addTexture(checker);
    s->addPlane({0, 0, 0}, {0, 1, 0}, s->addMaterial(floorMat));
    s->skyTop = s->skyBottom = {1, 1, 1};
    s->build();
    Camera cam;
    cam.position = {0, 6, 0.01f};
    cam.target = {0, 0, 0};
    cam.up = {0, 0, -1};
    cam.verticalFovDegrees = 30.0f;
    Renderer r(48, 48, 2);
    r.setScene(s);
    r.setCamera(cam);
    for (int i = 0; i < 24; ++i)
        r.step();
    std::vector<uint8_t> img;
    r.copyFrame(img);
    int lo = 255, hi = 0;
    for (size_t i = 0; i < img.size(); i += 4) {
        lo = std::min<int>(lo, img[i]);
        hi = std::max<int>(hi, img[i]);
    }
    CHECK(hi - lo > 60);
}
