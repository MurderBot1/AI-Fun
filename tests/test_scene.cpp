#include "raytracer/scene.h"

#include <doctest/doctest.h>

using namespace rt;

TEST_CASE("Ray hits a sphere from outside and inside") {
    Scene s;
    int m = s.addMaterial({});
    s.addSphere({{0, 0, 0}, 1.0f, m});
    s.build();

    Hit h;
    REQUIRE(s.intersect({{0, 0, 5}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    CHECK(h.t == doctest::Approx(4.0f));
    CHECK(h.frontFace);
    CHECK(h.normal.z == doctest::Approx(1.0f));

    REQUIRE(s.intersect({{0, 0, 0}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    CHECK(h.t == doctest::Approx(1.0f));
    CHECK_FALSE(h.frontFace);
    CHECK(h.normal.z == doctest::Approx(1.0f)); // flipped to face the ray
}

TEST_CASE("Misses and range limits") {
    Scene s;
    int m = s.addMaterial({});
    s.addSphere({{0, 0, 0}, 1.0f, m});
    s.build();
    Hit h;
    CHECK_FALSE(s.intersect({{0, 3, 5}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    CHECK_FALSE(s.intersect({{0, 0, 5}, {0, 0, -1}}, 1e-3f, 3.0f, h));  // tMax before the hit
    CHECK_FALSE(s.intersect({{0, 0, 5}, {0, 0, 1}}, 1e-3f, 100.0f, h)); // pointing away
}

TEST_CASE("Triangle intersection") {
    Scene s;
    int m = s.addMaterial({});
    s.addTriangle({{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}, m});
    s.build();
    Hit h;
    REQUIRE(s.intersect({{0, 0, 3}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    CHECK(h.t == doctest::Approx(3.0f));
    CHECK(h.point.z == doctest::Approx(0.0f));
    CHECK_FALSE(s.intersect({{2, 0, 3}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    // Parallel to the plane.
    CHECK_FALSE(s.intersect({{0, 0, 3}, {1, 0, 0}}, 1e-3f, 100.0f, h));
}

TEST_CASE("Nearest hit wins") {
    Scene s;
    int m = s.addMaterial({});
    s.addSphere({{0, 0, -10}, 1.0f, m});
    s.addSphere({{0, 0, -3}, 1.0f, m});
    s.build();
    Hit h;
    REQUIRE(s.intersect({{0, 0, 0}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    CHECK(h.t == doctest::Approx(2.0f));
}

TEST_CASE("Empty scene never hits and sky is a gradient") {
    Scene s;
    s.build();
    Hit h;
    CHECK_FALSE(s.intersect({{0, 0, 0}, {0, 0, -1}}, 1e-3f, 100.0f, h));
    Vec3 down = s.sky({0, -1, 0});
    Vec3 up = s.sky({0, 1, 0});
    CHECK(down.x == doctest::Approx(s.skyBottom.x));
    CHECK(up.x == doctest::Approx(s.skyTop.x));
}

TEST_CASE("BVH matches brute force on a random scene") {
    Scene s;
    int m = s.addMaterial({});
    Rng rng(2024);
    for (int i = 0; i < 300; ++i) {
        Vec3 c{rng.nextFloat() * 20 - 10, rng.nextFloat() * 20 - 10, rng.nextFloat() * 20 - 10};
        if (i % 3 == 0) {
            s.addTriangle(
                {c, c + Vec3{rng.nextFloat(), 0, 0.5f}, c + Vec3{0, rng.nextFloat(), 0.2f}, m});
        } else {
            s.addSphere({c, 0.2f + rng.nextFloat() * 0.6f, m});
        }
    }
    s.build();

    int hits = 0;
    for (int i = 0; i < 3000; ++i) {
        Ray r{{rng.nextFloat() * 4 - 2, rng.nextFloat() * 4 - 2, 15},
              normalize(Vec3{rng.nextFloat() - 0.5f, rng.nextFloat() - 0.5f, -1.0f})};
        Hit a, b;
        bool ha = s.intersect(r, 1e-3f, 1e30f, a);
        bool hb = s.intersectBruteForce(r, 1e-3f, 1e30f, b);
        REQUIRE(ha == hb);
        if (ha) {
            ++hits;
            CHECK(a.t == doctest::Approx(b.t));
        }
    }
    CHECK(hits > 100); // the test must actually exercise hits
}

TEST_CASE("Quad adds two triangles") {
    Scene s;
    int m = s.addMaterial({});
    s.addQuad({0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, m);
    CHECK(s.primitiveCount() == 2);
    s.build();
    Hit h;
    CHECK(s.intersect({{0.9f, 0.1f, 1}, {0, 0, -1}}, 1e-3f, 10.0f, h));
    CHECK(s.intersect({{0.1f, 0.9f, 1}, {0, 0, -1}}, 1e-3f, 10.0f, h));
}

TEST_CASE("addBox builds a closed box with outward normals") {
    Scene s;
    const int m = s.addMaterial({});
    s.addBox({-1, 0, -2}, {1, 2, 2}, m);
    s.build();
    CHECK(s.primitiveCount() == 12);
    // Rays from outside towards the centre hit the facing side with a normal pointing back at us.
    struct Case {
        Vec3 origin, dir;
    };
    const Case cases[] = {{{-5, 1, 0}, {1, 0, 0}}, {{5, 1, 0}, {-1, 0, 0}},
                          {{0, -5, 0}, {0, 1, 0}}, {{0, 5, 0}, {0, -1, 0}},
                          {{0, 1, -9}, {0, 0, 1}}, {{0, 1, 9}, {0, 0, -1}}};
    for (const auto& c : cases) {
        Hit h;
        REQUIRE(s.intersect({c.origin, c.dir}, 1e-3f, 1e30f, h));
        CHECK(h.frontFace);
        CHECK(dot(h.normal, c.dir) == doctest::Approx(-1.0f));
    }
    // From inside every face is seen from behind.
    Hit h;
    REQUIRE(s.intersect({{0, 1, 0}, {1, 0, 0}}, 1e-3f, 1e30f, h));
    CHECK_FALSE(h.frontFace);
    // Rotating by 90 degrees swaps the x and z extents.
    Scene r;
    r.addBox({-1, 0, -2}, {1, 2, 2}, r.addMaterial({}), 90.0f);
    r.build();
    REQUIRE(r.intersect({{-9, 1, 0}, {1, 0, 0}}, 1e-3f, 1e30f, h));
    CHECK(h.point.x == doctest::Approx(-2.0f).epsilon(1e-3));
}

TEST_CASE("addPlane faces along the given normal") {
    Scene s;
    s.addPlane({0, 1, 0}, {0, 1, 0}, s.addMaterial({}));
    s.build();
    Hit h;
    REQUIRE(s.intersect({{3, 5, -2}, {0, -1, 0}}, 1e-3f, 1e30f, h));
    CHECK(h.frontFace);
    CHECK(h.point.y == doctest::Approx(1.0f));
    CHECK(h.normal.y == doctest::Approx(1.0f));
    Scene w; // an arbitrary orientation too
    w.addPlane({0, 0, -4}, {0, 0, 1}, w.addMaterial({}));
    w.build();
    REQUIRE(w.intersect({{1, 1, 5}, {0, 0, -1}}, 1e-3f, 1e30f, h));
    CHECK(h.frontFace);
}

namespace {
void checkAgainstBruteForce(const Scene& s, const Vec3& lo, const Vec3& hi, int rays,
                            uint64_t seed) {
    Rng rng(seed);
    auto pt = [&] {
        return Vec3{lo.x + (hi.x - lo.x) * rng.nextFloat(), lo.y + (hi.y - lo.y) * rng.nextFloat(),
                    lo.z + (hi.z - lo.z) * rng.nextFloat()};
    };
    for (int i = 0; i < rays; ++i) {
        const Vec3 o = pt();
        const Ray ray{o, normalize(pt() - o + Vec3{0.001f, 0.002f, 0.003f})};
        Hit a, b;
        const bool ha = s.intersect(ray, 1e-3f, 1e30f, a);
        const bool hb = s.intersectBruteForce(ray, 1e-3f, 1e30f, b);
        REQUIRE(ha == hb);
        if (ha)
            REQUIRE(a.t == doctest::Approx(b.t));
    }
}
} // namespace

TEST_CASE("SAH BVH matches brute force on clustered and exponentially spaced geometry") {
    Scene s;
    const int m = s.addMaterial({});
    // Exponentially growing spacing is the classic way to get a very unbalanced tree.
    float x = 0.0f;
    for (int i = 0; i < 60; ++i) {
        s.addSphere({{x, 0, 0}, 0.1f, m});
        x += 0.1f * std::pow(1.35f, static_cast<float>(i));
    }
    // Plus a dense cluster and a distant outlier.
    Rng rng(4);
    for (int i = 0; i < 300; ++i)
        s.addSphere({{-5 + rng.nextFloat(), rng.nextFloat(), rng.nextFloat()}, 0.05f, m});
    s.addSphere({{1e5f, 3, 1}, 1.0f, m});
    s.build();
    CHECK(s.bvhDepth() <= 100); // traversal stack is 128 entries
    checkAgainstBruteForce(s, {-8, -2, -3}, {200, 3, 3}, 3000, 11);
}

TEST_CASE("BVH survives many coincident primitives") {
    Scene s;
    const int m = s.addMaterial({});
    for (int i = 0; i < 500; ++i)
        s.addTriangle({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, m}); // 500 identical triangles
    for (int i = 0; i < 200; ++i)
        s.addSphere({{3, 3, 3}, 0.5f, m}); // and 200 identical spheres
    s.build();
    CHECK(s.bvhDepth() < 40);
    Hit h;
    REQUIRE(s.intersect({{0.2f, 0.2f, 5}, {0, 0, -1}}, 1e-3f, 1e30f, h));
    CHECK(h.t == doctest::Approx(5.0f));
    REQUIRE(s.intersect({{3, 3, 9}, {0, 0, -1}}, 1e-3f, 1e30f, h));
    CHECK(h.t == doctest::Approx(5.5f));
    CHECK_FALSE(s.intersect({{5, 5, 5}, {0, 0, 1}}, 1e-3f, 1e30f, h));
}

TEST_CASE("SAH BVH is shallow and tight on a large mesh and rays from both sides agree") {
    Scene s;
    const int m = s.addMaterial({});
    const int n = 60;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const float x0 = i * 0.1f, z0 = j * 0.1f,
                        y = 0.2f * std::sin(i * 0.3f) * std::cos(j * 0.2f);
            s.addQuad({x0, y, z0}, {x0, y, z0 + 0.1f}, {x0 + 0.1f, y, z0 + 0.1f},
                      {x0 + 0.1f, y, z0}, m);
        }
    s.build();
    CHECK(s.primitiveCount() == size_t(n * n * 2));
    CHECK(s.bvhDepth() < 40);
    CHECK(s.bvhNodeCount() < s.primitiveCount() * 2);
    checkAgainstBruteForce(s, {-0.5f, 2, -0.5f}, {6.5f, 3, 6.5f}, 800, 21);   // from above
    checkAgainstBruteForce(s, {-0.5f, -3, -0.5f}, {6.5f, -2, 6.5f}, 800, 22); // from below
    checkAgainstBruteForce(s, {-2, -0.2f, -2}, {-1, 0.4f, 8}, 800, 23);       // from the side
}

TEST_CASE("Sphere intersection stays exact for rays that start very far away") {
    // Regression: b^2 - (|oc|^2 - r^2) cancels catastrophically at distance. A 0.1-radius sphere
    // seen from 200+ units reported phantom hits for rays up to ~0.15 off-centre (205 wrong
    // answers in this scan with the old formula, 0 now). intersectBruteForce skips the BVH's
    // bounding-box cull, so it exposes the sphere test directly.
    Scene s;
    s.addSphere({{0, 0, 0}, 0.1f, s.addMaterial({})});
    s.build();
    Hit h;
    int wrong = 0;
    for (float dist : {200.0f, 500.0f})
        for (float off = 0.0f; off < 0.2f; off += 0.0005f)
            for (int diagonal = 0; diagonal < 2; ++diagonal) {
                const float oy = diagonal ? off * 0.7071f : off,
                            oz = diagonal ? off * 0.7071f : 0.0f;
                const bool hit =
                    s.intersectBruteForce({{dist, oy, oz}, {-1, 0, 0}}, 1e-3f, 1e30f, h);
                if (off < 0.1f - 1e-4f)
                    wrong += !hit;
                else if (off > 0.1f + 1e-4f)
                    wrong += hit;
            }
    CHECK(wrong == 0);
    REQUIRE(s.intersect({{500, 0, 0}, {-1, 0, 0}}, 1e-3f, 1e30f, h));
    CHECK(h.t == doctest::Approx(499.9f).epsilon(1e-4));
}
