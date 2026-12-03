#include "raytracer/obj.h"

#include <doctest/doctest.h>

#include <sstream>

using namespace rt;

TEST_CASE("OBJ: triangles, quads, slash formats and negative indices") {
    std::istringstream in("# a comment\n"
                          "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
                          "vt 0 0\nvn 0 0 1\n"
                          "f 1 2 3\n"            // triangle
                          "f 1/1/1 3/1/1 4//1\n" // mixed slash formats
                          "f -4 -3 -2 -1\n"      // quad, relative indices -> 2 triangles
                          "o ignored\ns off\n");
    Scene s;
    const ObjResult r = loadObj(in, s, s.addMaterial({}));
    REQUIRE(r.ok);
    CHECK(r.triangles == 4);
    s.build();
    CHECK(s.primitiveCount() == 4);
    Hit h;
    CHECK(s.intersect({{0.5f, 0.25f, 5}, {0, 0, -1}}, 1e-3f, 1e30f, h));
}

TEST_CASE("OBJ: scale, offset and fit-to-height placement") {
    const char* src = "v -1 2 -1\nv 1 2 -1\nv 0 6 1\nf 1 2 3\n"; // 4 tall, apex up
    {
        std::istringstream in(src);
        Scene s;
        ObjOptions o;
        o.scale = 2.0f;
        o.offset = {10, 0, 0};
        REQUIRE(loadObj(in, s, s.addMaterial({}), o).ok);
        s.build();
        Hit h;
        REQUIRE(s.intersect({{10, 12, 5}, {0, 0, -1}}, 1e-3f, 1e30f, h)); // inside scaled tri
        CHECK(h.point.x == doctest::Approx(10.0f));
    }
    {
        std::istringstream in(src);
        Scene s;
        ObjOptions o;
        o.fitHeight = 2.0f; // 4 tall -> 2 tall, base on y=0, centred on x/z
        REQUIRE(loadObj(in, s, s.addMaterial({}), o).ok);
        s.build();
        Hit h;
        // Apex was at (0,6,1) -> (0,2,1); base edge at y=0 spans x in [-0.5, 0.5].
        REQUIRE(s.intersect({{0, 1, 5}, {0, 0, -1}}, 1e-3f, 1e30f, h));
        CHECK(h.point.y == doctest::Approx(1.0f));
        CHECK_FALSE(s.intersect({{0.9f, 0.1f, 5}, {0, 0, -1}}, 1e-3f, 1e30f, h));
    }
}

TEST_CASE("OBJ: malformed input reports an error instead of crashing") {
    const char* bad[] = {"v 0 0\nf 1 1 1\n",            // short vertex
                         "v 0 0 0\nv 1 0 0\nf 1 2 9\n", // index out of range
                         "v 0 0 0\nv 1 0 0\nf 1 2\n",   // two-vertex face
                         "v 0 0 0\nf 1 x 1\n",          // garbage index
                         "v 0 0 0\nv 1 0 0\nf 0 1 2\n", // zero index
                         "# nothing here\n"};           // no faces
    for (const char* text : bad) {
        std::istringstream in(text);
        Scene s;
        const ObjResult r = loadObj(in, s, s.addMaterial({}));
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.error.empty());
    }
    Scene s;
    CHECK_FALSE(loadObjFile("/definitely/not/here.obj", s, s.addMaterial({})).ok);
}

TEST_CASE("OBJ: a large mesh goes through the BVH and matches brute force") {
    // 40x40 grid of quads with a bump.
    std::ostringstream o;
    const int n = 40;
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i)
            o << "v " << i * 0.1f << " " << (i * j % 7) * 0.05f << " " << j * 0.1f << "\n";
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const int a = j * (n + 1) + i + 1;
            o << "f " << a << " " << a + 1 << " " << a + n + 2 << " " << a + n + 1 << "\n";
        }
    std::istringstream in(o.str());
    Scene s;
    REQUIRE(loadObj(in, s, s.addMaterial({})).triangles == size_t(n * n * 2));
    s.build();
    Rng rng(3);
    for (int i = 0; i < 200; ++i) {
        const Ray ray{{rng.nextFloat() * 4, 3, rng.nextFloat() * 4}, normalize({0.1f, -1, 0.05f})};
        Hit a, b;
        const bool ha = s.intersect(ray, 1e-3f, 1e30f, a);
        const bool hb = s.intersectBruteForce(ray, 1e-3f, 1e30f, b);
        REQUIRE(ha == hb);
        if (ha)
            CHECK(a.t == doctest::Approx(b.t));
    }
}
