#include "doctest/doctest.h"
#include "raytracer/renderer.h"

#include <cmath>

using namespace rt;

namespace {
// Mean linear radiance (green channel) of the displayed frame; the display applies gamma 2.2 to a
// hard-clipped value, so test scenes keep radiance below 1.
double meanRadiance(const std::shared_ptr<Scene>& scene, const Camera& cam, int spp, bool nee) {
    Renderer r(8, 8);
    r.setScene(scene);
    r.setCamera(cam);
    r.setMaxDepth(16);
    r.setDirectLighting(nee);
    for (int i = 0; i < spp; ++i)
        r.step();
    std::vector<uint8_t> rgba;
    r.copyFrame(rgba);
    double sum = 0.0;
    for (size_t i = 1; i < rgba.size(); i += 4)
        sum += std::pow(rgba[i] / 255.0, 2.2);
    return sum / (rgba.size() / 4);
}

std::shared_ptr<Scene> emissiveWall(float radiance) {
    auto s = std::make_shared<Scene>();
    s->skyIntensity = 0.0f;
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {radiance, radiance, radiance};
    const int m = s->addMaterial(light);
    s->addQuad({-50, -50, -5}, {50, -50, -5}, {50, 50, -5}, {-50, 50, -5}, m);
    return s;
}

Camera frontCamera() {
    Camera c;
    c.position = {0, 0, 5};
    c.target = {0, 0, 0};
    c.verticalFovDegrees = 10.0f;
    c.focusDistance = 5.0f;
    return c;
}
} // namespace

TEST_CASE("medium: transmittance follows Beer-Lambert") {
    Medium m;
    m.sigmaT = 0.5f;
    m.boxMin = {-10, -10, -1};
    m.boxMax = {10, 10, 1};
    CHECK(m.transmittance({{0, 0, 5}, {0, 0, -1}}, 100.0f) == doctest::Approx(std::exp(-1.0f)));
    CHECK(m.transmittance({{0, 0, 5}, {0, 0, -1}}, 5.0f) == doctest::Approx(std::exp(-0.5f)));
    CHECK(m.transmittance({{0, 0, 5}, {0, 0, 1}}, 100.0f) == doctest::Approx(1.0f));   // away
    CHECK(m.transmittance({{50, 0, 5}, {0, 0, -1}}, 100.0f) == doctest::Approx(1.0f)); // beside
    Medium off;
    CHECK_FALSE(off.enabled());
    CHECK(off.transmittance({{0, 0, 5}, {0, 0, -1}}, 100.0f) == 1.0f);
}

TEST_CASE("medium: an absorbing slab dims a light by exp(-sigma * thickness)") {
    auto scene = emissiveWall(0.8f);
    scene->medium.sigmaT = 0.5f;
    scene->medium.albedo = {0, 0, 0}; // pure absorber
    scene->medium.boxMin = {-50, -50, -1};
    scene->medium.boxMax = {50, 50, 1};
    scene->build();
    const double got = meanRadiance(scene, frontCamera(), 600, true);
    CHECK(got == doctest::Approx(0.8 * std::exp(-1.0)).epsilon(0.05));
}

TEST_CASE("medium: scattering lights up empty space, with and without next-event estimation") {
    auto make = [](bool fog) {
        auto s = std::make_shared<Scene>();
        s->skyIntensity = 0.0f;
        Material light;
        light.type = MaterialType::Emissive;
        light.emission = {6, 6, 6};
        s->addSphere({{3, 0, 0}, 1.0f, s->addMaterial(light)});
        if (fog) {
            s->medium.sigmaT = 0.15f;
            s->medium.boxMin = {-30, -30, -30};
            s->medium.boxMax = {30, 30, 30};
        }
        s->build();
        return s;
    };
    Camera cam;
    cam.position = {0, 0, 0};
    cam.target = {0, 0, -5}; // looking away from the light
    cam.verticalFovDegrees = 30.0f;
    cam.focusDistance = 5.0f;
    CHECK(meanRadiance(make(false), cam, 20, true) == doctest::Approx(0.0));
    const double withNee = meanRadiance(make(true), cam, 800, true);
    const double without = meanRadiance(make(true), cam, 3000, false);
    CHECK(withNee > 1e-3);
    // Both estimators are unbiased, so they must agree (this checks the MIS bookkeeping).
    CHECK(without == doctest::Approx(withNee).epsilon(0.15));
}

TEST_CASE("medium: a disabled medium leaves rendering untouched") {
    auto a = emissiveWall(0.5f);
    a->build();
    auto b = emissiveWall(0.5f);
    b->medium.sigmaT = 0.0f;
    b->build();
    CHECK(meanRadiance(a, frontCamera(), 8, true) == meanRadiance(b, frontCamera(), 8, true));
}
