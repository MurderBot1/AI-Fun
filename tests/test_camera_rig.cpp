#include "raytracer/camera_rig.h"

#include <doctest/doctest.h>

#include <sstream>

using namespace rt;

namespace {
void checkSameView(const Camera& a, const Camera& b) {
    CHECK(a.position.x == doctest::Approx(b.position.x).epsilon(1e-4));
    CHECK(a.position.y == doctest::Approx(b.position.y).epsilon(1e-4));
    CHECK(a.position.z == doctest::Approx(b.position.z).epsilon(1e-4));
    const Vec3 da = normalize(a.target - a.position), db = normalize(b.target - b.position);
    CHECK(dot(da, db) == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(a.verticalFovDegrees == doctest::Approx(b.verticalFovDegrees));
    CHECK(a.aperture == doctest::Approx(b.aperture));
    CHECK(a.focusDistance == doctest::Approx(b.focusDistance));
}
} // namespace

TEST_CASE("FlyCamera axes are orthonormal and yaw/pitch steer the view") {
    FlyCamera f;
    CHECK(length(f.forward()) == doctest::Approx(1.0f));
    CHECK(f.forward().z == doctest::Approx(-1.0f)); // yaw 0 looks down -z
    CHECK(dot(f.forward(), f.right()) == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(f.right().x == doctest::Approx(1.0f));
    f.look(1.0f, 0.4f);
    CHECK(length(f.forward()) == doctest::Approx(1.0f));
    CHECK(dot(f.forward(), f.right()) == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(f.forward().y > 0.0f); // positive pitch looks up
    f.look(0.0f, 100.0f);
    CHECK(f.pitch == FlyCamera::kMaxPitch); // clamped, never flips over the pole
    f.look(0.0f, -100.0f);
    CHECK(f.pitch == -FlyCamera::kMaxPitch);
}

TEST_CASE("FlyCamera moves along its own axes") {
    FlyCamera f;
    f.position = {1, 2, 3};
    f.yaw = 1.2f;
    f.pitch = 0.5f;
    const Vec3 fwd = f.forward(), right = f.right();
    f.move(2.0f, 0.0f, 0.0f);
    CHECK(f.position.x == doctest::Approx(1 + 2 * fwd.x));
    CHECK(f.position.y == doctest::Approx(2 + 2 * fwd.y));
    CHECK(f.position.z == doctest::Approx(3 + 2 * fwd.z));
    const Vec3 before = f.position;
    f.move(0.0f, 3.0f, 0.0f);
    CHECK(f.position.x == doctest::Approx(before.x + 3 * right.x));
    CHECK(f.position.y == doctest::Approx(before.y)); // strafing never changes height
    f.move(0.0f, 0.0f, -1.5f);
    CHECK(f.position.y == doctest::Approx(before.y - 1.5f));
    CHECK(f.toCamera().target.x ==
          doctest::Approx(f.position.x +
                          f.forward().x * std::max(f.focus, OrbitCamera::kMinDistance)));
}

TEST_CASE("Orbit <-> fly conversions preserve the view") {
    OrbitCamera o;
    o.yaw = 0.8f;
    o.pitch = 0.3f;
    o.distance = 9.0f;
    o.target = {1, 1.5f, -2};
    o.fov = 55.0f;
    o.aperture = 0.2f;
    o.focus = 6.0f;
    const Camera original = o.toCamera();

    checkSameView(FlyCamera::fromCamera(original).toCamera(), original);

    const OrbitCamera back = orbitFromCamera(original);
    checkSameView(back.toCamera(), original);
    CHECK(back.distance == doctest::Approx(9.0f));
    CHECK(back.yaw == doctest::Approx(0.8f));

    // Fly somewhere, then switch back to orbit: still the same view.
    FlyCamera f = FlyCamera::fromCamera(original);
    f.move(1.0f, -2.0f, 0.5f);
    f.look(0.4f, -0.2f);
    checkSameView(orbitFromCamera(f.toCamera()).toCamera(), f.toCamera());
}

TEST_CASE("Conversions survive degenerate cameras") {
    Camera c;
    c.position = {0, 5, 0};
    c.target = {0, 0, 0}; // straight down: yaw is undefined
    const FlyCamera f = FlyCamera::fromCamera(c);
    CHECK(std::isfinite(f.yaw));
    CHECK(f.pitch == doctest::Approx(-FlyCamera::kMaxPitch));
    const OrbitCamera o = orbitFromCamera(c);
    CHECK(std::isfinite(o.yaw));
    CHECK(o.pitch == doctest::Approx(OrbitCamera::kMaxPitch));
    c.target = c.position; // zero-length view direction
    CHECK(std::isfinite(FlyCamera::fromCamera(c).pitch));
    CHECK(std::isfinite(orbitFromCamera(c).distance));
}

TEST_CASE("Bookmarks: save, replace, remove and cap") {
    CameraBookmarks b;
    Camera c1, c2;
    c2.position = {9, 9, 9};
    CHECK(b.save("front", c1));
    CHECK(b.save("side", c2));
    CHECK(b.all().size() == 2);
    c1.position = {4, 4, 4};
    CHECK(b.save("front", c1)); // replaces, does not duplicate
    CHECK(b.all().size() == 2);
    REQUIRE(b.find("front"));
    CHECK(b.find("front")->camera.position.x == 4.0f);
    CHECK(b.find("nope") == nullptr);
    CHECK(b.remove("side"));
    CHECK_FALSE(b.remove("side"));
    CHECK(b.save("", c1)); // empty names get a default
    CHECK(b.find("view") != nullptr);
    CHECK(b.save("a\tb\nc", c1)); // control characters are neutralised
    CHECK(b.find("a b c") != nullptr);
    CameraBookmarks full;
    for (size_t i = 0; i < CameraBookmarks::kMaxBookmarks; ++i)
        CHECK(full.save("v" + std::to_string(i), c1));
    CHECK_FALSE(full.save("one too many", c1));
    CHECK(full.save("v3", c2)); // replacing still works when full
}

TEST_CASE("Bookmarks round-trip through text and reject garbage lines") {
    CameraBookmarks b;
    Camera c;
    c.position = {1.25f, -2.5f, 3.125f};
    c.target = {0.1f, 0.2f, 0.3f};
    c.verticalFovDegrees = 62.5f;
    c.aperture = 0.35f;
    c.focusDistance = 4.75f;
    b.save("my view", c);
    b.save("other", Camera{});
    std::ostringstream out;
    b.write(out);

    CameraBookmarks loaded;
    std::istringstream in(
        out.str() + "no tab here\n\t1 2 3 4 5 6 40 0 5\nbad\t1 2 3\nnan\tnan 0 0 0 0 0 40 0 5\n"
                    "fov\t0 0 0 1 1 1 400 0 5\nfocus\t0 0 0 1 1 1 40 0 -1\n");
    CHECK(loaded.read(in) == 2);
    REQUIRE(loaded.find("my view"));
    const Camera& r = loaded.find("my view")->camera;
    CHECK(r.position.x == c.position.x);
    CHECK(r.position.z == c.position.z);
    CHECK(r.target.y == doctest::Approx(c.target.y));
    CHECK(r.verticalFovDegrees == c.verticalFovDegrees);
    CHECK(r.aperture == doctest::Approx(c.aperture));
    CHECK(r.focusDistance == c.focusDistance);

    CHECK(loaded.loadFile("/no/such/bookmarks.txt") == 0);
    CHECK(loaded.all().empty());
    const std::string path = "aifun_test_bookmarks.txt";
    REQUIRE(b.saveFile(path));
    CHECK(loaded.loadFile(path) == 2);
    std::remove(path.c_str());
    CHECK_FALSE(b.saveFile("/no/such/dir/x.txt"));
}
