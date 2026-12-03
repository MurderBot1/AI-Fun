#include "raytracer/post.h"
#include "raytracer/renderer.h"

#include <doctest/doctest.h>

using namespace rt;

TEST_CASE("Tone curves are monotonic, bounded and keep black black") {
    for (ToneMap m : {ToneMap::Clamp, ToneMap::Reinhard, ToneMap::ACES}) {
        CHECK(toneMap({0, 0, 0}, m).x == doctest::Approx(0.0f).epsilon(1e-3));
        float prev = -1.0f;
        for (float v = 0.0f; v <= 64.0f; v += 0.25f) {
            const Vec3 o = toneMap({v, v, v}, m);
            CHECK(o.x >= prev - 1e-6f);
            CHECK(o.x <= 1.0f);
            CHECK(o.x >= 0.0f);
            prev = o.x;
        }
    }
}

TEST_CASE("Reinhard and ACES keep highlight detail that Clamp throws away") {
    const Vec3 a{3, 3, 3}, b{6, 6, 6};
    CHECK(toneMap(a, ToneMap::Clamp).x == toneMap(b, ToneMap::Clamp).x); // both clipped
    CHECK(toneMap(a, ToneMap::Reinhard).x < toneMap(b, ToneMap::Reinhard).x);
    CHECK(toneMap(a, ToneMap::ACES).x < toneMap(b, ToneMap::ACES).x);
    // Reinhard keeps hue: a saturated colour stays in proportion.
    const Vec3 r = toneMap({4, 2, 1}, ToneMap::Reinhard);
    CHECK(r.x / r.y == doctest::Approx(2.0f).epsilon(0.02));
}

TEST_CASE("Exposure scales the image before tone mapping") {
    std::vector<Vec3> img(4, Vec3{0.1f, 0.2f, 0.3f});
    PostParams p;
    p.exposure = 2.0f;
    applyPost(img, 2, 2, p);
    CHECK(img[0].x == doctest::Approx(0.2f));
    CHECK(img[0].z == doctest::Approx(0.6f));
}

TEST_CASE("Bloom spreads light from a bright pixel and does nothing when off") {
    const int w = 33, h = 33;
    std::vector<Vec3> base(w * h, Vec3{0, 0, 0});
    base[16 * w + 16] = {20, 20, 20};

    auto off = base;
    applyPost(off, w, h, PostParams{});
    CHECK(off[16 * w + 17].x == 0.0f); // untouched without bloom

    auto on = base;
    PostParams p;
    p.bloom = 1.0f;
    p.toneMap = ToneMap::ACES;
    applyPost(on, w, h, p);
    CHECK(on[16 * w + 17].x > 0.0f);                       // neighbour picks up glow
    CHECK(on[16 * w + 17].x < on[16 * w + 16].x);          // falling off with distance
    CHECK(on[0].x == doctest::Approx(0.0f).epsilon(1e-3)); // far corner stays dark
    // A dim image (below threshold) gets no bloom at all.
    std::vector<Vec3> dim(w * h, Vec3{0.5f, 0.5f, 0.5f});
    auto copy = dim;
    PostParams q;
    q.bloom = 2.0f;
    applyPost(copy, w, h, q);
    CHECK(copy[100].x == doctest::Approx(0.5f));
}

TEST_CASE("Changing post settings republishes without restarting accumulation") {
    auto s = std::make_shared<Scene>();
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {6, 6, 6};
    s->addSphere({{0, 0, 0}, 1.0f, s->addMaterial(light)});
    s->build();
    Camera c;
    c.position = {0, 0, 5};
    c.target = {0, 0, 0};

    Renderer r(16, 16, 1);
    r.setScene(s);
    r.setCamera(c);
    r.step();
    r.step();
    std::vector<uint8_t> a, b;
    r.copyFrame(a);
    PostParams p;
    p.toneMap = ToneMap::Reinhard;
    r.setPost(p);
    r.step();
    CHECK(r.sampleCount() == 3);
    r.copyFrame(b);
    // The emissive sphere is clipped to white under Clamp but compressed under Reinhard.
    const size_t centre = (8 * 16 + 8) * 4;
    CHECK(a[centre] == 255);
    CHECK(b[centre] < 255);
}
