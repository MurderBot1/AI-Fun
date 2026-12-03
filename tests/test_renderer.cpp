#include "raytracer/renderer.h"

#include <doctest/doctest.h>

#include <chrono>
#include <thread>

using namespace rt;

namespace {
std::shared_ptr<Scene> tinyScene() {
    auto s = std::make_shared<Scene>();
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {2, 2, 2};
    int l = s->addMaterial(light);
    int d = s->addMaterial({});
    s->addSphere({{0, 0, 0}, 1.0f, l});
    s->addSphere({{0, -1001, 0}, 1000.0f, d});
    s->build();
    return s;
}

Camera tinyCamera() {
    Camera c;
    c.position = {0, 0, 5};
    c.target = {0, 0, 0};
    return c;
}
} // namespace

TEST_CASE("Renderer without a scene is idle") {
    Renderer r(8, 8, 1);
    CHECK_FALSE(r.step());
    CHECK(r.sampleCount() == 0);
}

TEST_CASE("Renderer accumulates samples and produces an opaque non-black image") {
    Renderer r(32, 32, 2);
    r.setScene(tinyScene());
    r.setCamera(tinyCamera());
    for (int i = 0; i < 4; ++i)
        CHECK(r.step());
    std::vector<uint8_t> img;
    CHECK(r.copyFrame(img) == 4);
    REQUIRE(img.size() == 32u * 32u * 4u);
    int lit = 0;
    for (size_t i = 0; i < img.size(); i += 4) {
        CHECK(img[i + 3] == 255);
        lit += img[i] + img[i + 1] + img[i + 2] > 0;
    }
    CHECK(lit > 32 * 32 / 2);
    // The emissive sphere at the centre is brighter than the sky corner... and both are lit.
    auto px = [&](int x, int y) { return img[(y * 32 + x) * 4]; };
    CHECK(px(16, 16) > 200);
}

TEST_CASE("Rendering is deterministic regardless of thread count") {
    auto scene = tinyScene();
    std::vector<uint8_t> a, b;
    {
        Renderer r(24, 24, 1);
        r.setScene(scene);
        r.setCamera(tinyCamera());
        r.step();
        r.step();
        r.copyFrame(a);
    }
    {
        Renderer r(24, 24, 4);
        r.setScene(scene);
        r.setCamera(tinyCamera());
        r.step();
        r.step();
        r.copyFrame(b);
    }
    CHECK(a == b);
}

TEST_CASE("Changing the camera restarts accumulation") {
    Renderer r(16, 16, 1);
    r.setScene(tinyScene());
    r.setCamera(tinyCamera());
    r.step();
    r.step();
    CHECK(r.sampleCount() == 2);
    Camera moved = tinyCamera();
    moved.position = {0, 0, 9};
    r.setCamera(moved);
    r.step();
    CHECK(r.sampleCount() == 1);
}

TEST_CASE("Sample limit stops accumulation") {
    Renderer r(8, 8, 1);
    r.setScene(tinyScene());
    r.setCamera(tinyCamera());
    r.setSampleLimit(3);
    int rendered = 0;
    while (r.step())
        ++rendered;
    CHECK(rendered == 3);
    CHECK(r.sampleCount() == 3);
    r.setSampleLimit(5); // raising the limit resumes without a reset
    while (r.step())
        ++rendered;
    CHECK(rendered == 5);
}

TEST_CASE("Output never contains NaN-driven garbage for the demo scene") {
    Renderer r(40, 24, 2);
    r.setScene(makeDemoScene());
    for (int i = 0; i < 3; ++i)
        r.step();
    std::vector<uint8_t> img;
    r.copyFrame(img);
    long sum = 0;
    for (size_t i = 0; i < img.size(); i += 4)
        sum += img[i] + img[i + 1] + img[i + 2];
    CHECK(sum > 0);
    CHECK(sum < 255L * 3 * 40 * 24); // not saturated white either
}

TEST_CASE("Background thread renders and stops cleanly") {
    Renderer r(16, 16, 2);
    r.setScene(tinyScene());
    r.setCamera(tinyCamera());
    r.start();
    r.start(); // idempotent
    for (int i = 0; i < 200 && r.sampleCount() < 3; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    r.stop();
    CHECK(r.sampleCount() >= 3);
    r.stop(); // idempotent
}

TEST_CASE("Published generation advances only when accumulation restarts") {
    Renderer r(8, 8, 1);
    r.setScene(tinyScene());
    r.setCamera(tinyCamera());
    CHECK(r.publishedGeneration() == 0);
    r.step();
    const uint32_t g1 = r.publishedGeneration();
    CHECK(g1 >= 1);
    r.step();
    CHECK(r.publishedGeneration() == g1); // just more samples
    Camera moved = tinyCamera();
    moved.position = {1, 0, 6};
    r.setCamera(moved);
    CHECK(r.publishedGeneration() == g1); // not republished until the next step
    r.step();
    CHECK(r.publishedGeneration() == g1 + 1);
    CHECK(r.sampleCount() == 1);
}

namespace {
// A diffuse floor lit only by one emitter (sphere or quad), seen from above at an angle.
std::shared_ptr<Scene> litFloor(bool quadLight) {
    auto s = std::make_shared<Scene>();
    s->skyIntensity = 0.0f; // all light comes from the emitter
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {8, 8, 8};
    const int l = s->addMaterial(light);
    const int d = s->addMaterial({});
    s->addQuad({-20, 0, -20}, {-20, 0, 20}, {20, 0, 20}, {20, 0, -20}, d);
    s->addSphere({{0.5f, 0.6f, 0}, 0.5f, d}); // something to cast shadows
    if (quadLight)
        s->addQuad({-1, 3, -1}, {1, 3, -1}, {1, 3, 1}, {-1, 3, 1}, l);
    else
        s->addSphere({{0, 3, 0}, 1.0f, l});
    s->build();
    return s;
}

Camera floorCamera() {
    Camera c;
    c.position = {0, 3, 7};
    c.target = {0, 0, 0};
    return c;
}

// Mean and per-pixel variance (across repeated renders) are too slow; compare the mean image
// brightness and the noise of a single-sample frame against a converged reference.
double meanBrightness(const std::vector<uint8_t>& img) {
    double sum = 0;
    for (size_t i = 0; i < img.size(); i += 4)
        sum += img[i] + img[i + 1] + img[i + 2];
    return sum / (img.size() / 4 * 3);
}

std::vector<uint8_t> renderFloor(const std::shared_ptr<Scene>& scene, bool nee, int spp) {
    Renderer r(32, 20, 2);
    r.setScene(scene);
    r.setCamera(floorCamera());
    r.setDirectLighting(nee);
    for (int i = 0; i < spp; ++i)
        r.step();
    std::vector<uint8_t> img;
    r.copyFrame(img);
    return img;
}

double rmsError(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    double sum = 0;
    size_t n = 0;
    for (size_t i = 0; i < a.size(); i += 4)
        for (int c = 0; c < 3; ++c, ++n) {
            const double d = double(a[i + c]) - double(b[i + c]);
            sum += d * d;
        }
    return std::sqrt(sum / n);
}
} // namespace

TEST_CASE("Next-event estimation matches plain path tracing (sphere and quad lights)") {
    for (bool quad : {false, true}) {
        auto scene = litFloor(quad);
        REQUIRE(scene->lightCount() == (quad ? 2u : 1u)); // a quad light is two triangles
        const auto plain = renderFloor(scene, false, 600);
        const auto nee = renderFloor(scene, true, 600);
        const double mp = meanBrightness(plain), mn = meanBrightness(nee);
        CHECK(mp > 5.0); // the scene is actually lit
        CHECK(mn == doctest::Approx(mp).epsilon(0.06));
    }
}

TEST_CASE("Next-event estimation reduces noise at low sample counts") {
    for (bool quad : {false, true}) {
        auto scene = litFloor(quad);
        const auto reference = renderFloor(scene, true, 800);
        const double plainErr = rmsError(renderFloor(scene, false, 8), reference);
        const double neeErr = rmsError(renderFloor(scene, true, 8), reference);
        CHECK(neeErr < plainErr * 0.7);
    }
}

TEST_CASE("Scene collects emissive primitives as lights") {
    Scene s;
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {1, 1, 1};
    const int l = s.addMaterial(light);
    const int d = s.addMaterial({});
    s.addSphere({{0, 0, 0}, 1, l});
    s.addSphere({{3, 0, 0}, 1, d});
    s.addQuad({0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, l);
    s.build();
    CHECK(s.lightCount() == 3);

    Rng rng(1);
    LightSample ls;
    REQUIRE(s.sampleLight({0, 0, 10}, rng, ls));
    CHECK(ls.pdf > 0.0f);
    CHECK(length(ls.direction) == doctest::Approx(1.0f));
    // A point inside the sphere light cannot sample it (falls back to BSDF sampling).
    Scene inside;
    const int l2 = inside.addMaterial(light);
    inside.addSphere({{0, 0, 0}, 1, l2});
    inside.build();
    CHECK_FALSE(inside.sampleLight({0, 0, 0}, rng, ls));
}

TEST_CASE("Denoiser lowers error against a converged reference and keeps the mean") {
    auto scene = litFloor(false);
    auto render = [&](bool nee, bool denoiseOn, int spp) {
        Renderer r(32, 20, 2);
        r.setScene(scene);
        r.setCamera(floorCamera());
        r.setDirectLighting(nee);
        r.setDenoise(denoiseOn);
        for (int i = 0; i < spp; ++i)
            r.step();
        std::vector<uint8_t> img;
        r.copyFrame(img);
        return img;
    };
    const auto reference = render(true, false, 1500);
    // Very noisy plain path tracing: the filter has a lot to remove.
    const auto raw = render(false, false, 16);
    const auto filtered = render(false, true, 16);
    CHECK(rmsError(filtered, reference) < rmsError(raw, reference) * 0.6);
    // Filtering must not darken/brighten the image: it should land nearer the true brightness.
    const double ref = meanBrightness(reference);
    CHECK(std::fabs(meanBrightness(filtered) - ref) < std::fabs(meanBrightness(raw) - ref));
    CHECK(meanBrightness(filtered) == doctest::Approx(ref).epsilon(0.2));
    // Already-clean NEE output is not made worse.
    CHECK(rmsError(render(true, true, 4), reference) <=
          rmsError(render(true, false, 4), reference) * 1.02);
}

TEST_CASE("Toggling the denoiser republishes without restarting accumulation") {
    Renderer r(16, 16, 1);
    r.setScene(litFloor(false));
    r.setCamera(floorCamera());
    r.step();
    r.step();
    std::vector<uint8_t> before, after;
    r.copyFrame(before);
    const uint32_t gen = r.publishedGeneration();
    r.setDenoise(true);
    r.step();
    CHECK(r.sampleCount() == 3); // kept accumulating
    CHECK(r.publishedGeneration() == gen);
    r.setSampleLimit(3);
    r.setDenoise(false); // limit reached: the display still updates
    r.step();
    CHECK(r.sampleCount() == 3);
    r.copyFrame(after);
    CHECK(after.size() == before.size());
}

TEST_CASE("Denoiser keeps hard edges between different surfaces") {
    // Left half: bright wall, right half: dark wall, different normals/depth guides.
    const int w = 16, h = 8;
    GuideBuffers g;
    std::vector<Vec3> color;
    Rng rng(7);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool left = x < w / 2;
            const float base = left ? 0.8f : 0.1f;
            color.push_back(Vec3{base, base, base} * (0.8f + 0.4f * rng.nextFloat()));
            g.albedo.push_back({1, 1, 1});
            g.normal.push_back(left ? Vec3{0, 0, 1} : Vec3{1, 0, 0});
            g.depth.push_back(left ? 2.0f : 4.0f);
        }
    std::vector<Vec3> out;
    denoise(color, g, w, h, 4, DenoiseParams{}, out);
    CHECK(out[3 * w + 7].x > 0.6f);  // just left of the edge stays bright
    CHECK(out[3 * w + 8].x < 0.25f); // just right of the edge stays dark
}

namespace {
// Camera framing the lit floor so that the upper part of the image is plain sky (easy) and the
// lower part is the noisy path-traced floor.
std::shared_ptr<Scene> adaptiveScene() {
    auto s = litFloor(false);
    s->skyIntensity = 0.6f; // a bright, smooth sky: converges almost immediately
    return s;
}
} // namespace

TEST_CASE("Adaptive sampling retires easy pixels and keeps sampling noisy ones") {
    Renderer r(32, 20, 2);
    r.setScene(adaptiveScene());
    r.setCamera(floorCamera());
    r.setAdaptive(true, 0.02f, 16);
    const int steps = 64;
    for (int i = 0; i < steps; ++i)
        r.step();
    std::vector<uint32_t> counts;
    r.copySampleCounts(counts);
    REQUIRE(counts.size() == 32u * 20u);

    uint32_t lo = ~0u, hi = 0;
    uint64_t total = 0;
    for (uint32_t c : counts) {
        lo = std::min(lo, c);
        hi = std::max(hi, c);
        total += c;
        CHECK(c >= 16u); // never retired before the minimum
        CHECK(c <= uint32_t(steps));
    }
    CHECK(lo == 16u);             // smooth sky pixels stop right at the minimum
    CHECK(hi == uint32_t(steps)); // noisy floor pixels are still being sampled
    CHECK(total < uint64_t(32 * 20) * steps * 95 / 100); // less work than uniform sampling
    CHECK(r.convergedFraction() > 0.05f);
    CHECK(r.convergedFraction() < 0.95f);
}

TEST_CASE("Adaptive sampling is deterministic regardless of thread count") {
    auto run = [](int threads, std::vector<uint8_t>& img, std::vector<uint32_t>& counts) {
        Renderer r(24, 16, threads);
        r.setScene(adaptiveScene());
        r.setCamera(floorCamera());
        r.setAdaptive(true, 0.03f, 8);
        for (int i = 0; i < 24; ++i)
            r.step();
        r.copyFrame(img);
        r.copySampleCounts(counts);
    };
    std::vector<uint8_t> a, b;
    std::vector<uint32_t> ca, cb;
    run(1, a, ca);
    run(4, b, cb);
    CHECK(a == b);
    CHECK(ca == cb);
}

TEST_CASE("Retiring pixels barely changes the image compared to uniform sampling") {
    auto render = [](bool adaptive) {
        Renderer r(32, 20, 2);
        r.setScene(adaptiveScene());
        r.setCamera(floorCamera());
        if (adaptive)
            r.setAdaptive(true, 0.02f, 16);
        for (int i = 0; i < 48; ++i)
            r.step();
        std::vector<uint8_t> img;
        r.copyFrame(img);
        return img;
    };
    const auto uniform = render(false), adaptive = render(true);
    int worst = 0;
    for (size_t i = 0; i < uniform.size(); ++i)
        worst = std::max(worst, std::abs(int(uniform[i]) - int(adaptive[i])));
    // Noisy pixels get exactly the same samples; retired ones differ only by their tiny residual
    // noise.
    CHECK(worst <= 6);
}

TEST_CASE("Step goes idle once every pixel has converged, and changes restart it") {
    auto sky = std::make_shared<Scene>();
    Material m;
    sky->addSphere({{0, 100, 0}, 1.0f, sky->addMaterial(m)}); // out of view; the scene is just sky
    sky->build();
    Renderer r(8, 8, 1);
    r.setScene(sky);
    r.setCamera(tinyCamera());
    r.setAdaptive(true, 0.05f, 8);
    int rendered = 0;
    while (r.step() && rendered < 100)
        ++rendered;
    CHECK(rendered == 8); // retired together at the minimum, then idle
    CHECK(r.convergedFraction() == doctest::Approx(1.0f));
    CHECK_FALSE(r.step());

    r.setAdaptive(false); // reconfiguring restarts accumulation and resumes sampling
    CHECK(r.step());
    CHECK(r.sampleCount() == 1);
    CHECK(r.convergedFraction() == doctest::Approx(0.0f));
}

TEST_CASE("Adaptive sampling works with the denoiser and keeps the image finite") {
    Renderer r(32, 20, 2);
    r.setScene(adaptiveScene());
    r.setCamera(floorCamera());
    r.setAdaptive(true, 0.03f, 8);
    r.setDenoise(true);
    for (int i = 0; i < 24; ++i)
        r.step();
    std::vector<uint8_t> img;
    r.copyFrame(img);
    long sum = 0;
    for (size_t i = 0; i < img.size(); i += 4) {
        CHECK(img[i + 3] == 255);
        sum += img[i] + img[i + 1] + img[i + 2];
    }
    CHECK(sum > 0);
}

TEST_CASE("Render stats report timing, path counts and a falling noise estimate") {
    Renderer r(32, 20, 2);
    CHECK(r.stats().samples == 0);
    CHECK(r.stats().totalPaths == 0);
    r.setScene(litFloor(false));
    r.setCamera(floorCamera());
    for (int i = 0; i < 4; ++i)
        r.step();
    const RenderStats early = r.stats();
    CHECK(early.samples == 4);
    CHECK(early.totalPaths == uint64_t(4) * 32 * 20);
    CHECK(early.renderSeconds > 0.0);
    CHECK(early.lastPassMs > 0.0);
    CHECK(early.pathsPerSecond > 0.0);
    CHECK(early.pathsPerSecond ==
          doctest::Approx(32.0 * 20.0 / (early.lastPassMs / 1000.0)).epsilon(1e-6));
    for (int i = 0; i < 60; ++i)
        r.step();
    const RenderStats late = r.stats();
    CHECK(late.samples == 64);
    CHECK(late.renderSeconds > early.renderSeconds);
    CHECK(late.totalPaths == uint64_t(64) * 32 * 20);
    CHECK(early.noise > 0.0f);
    // Noise falls like 1/sqrt(N): 16x the samples should be well under half the noise.
    CHECK(late.noise < early.noise * 0.5f);

    std::vector<float> history;
    CHECK(r.noiseHistory(history) == 1);
    REQUIRE(history.size() == 64);
    CHECK(history.back() == doctest::Approx(late.noise));
    CHECK(history[3] > history[63]);

    // A restart clears everything.
    Camera moved = floorCamera();
    moved.position = {0, 4, 8};
    r.setCamera(moved);
    r.step();
    CHECK(r.stats().samples == 1);
    CHECK(r.stats().totalPaths == uint64_t(32) * 20);
    r.noiseHistory(history);
    CHECK(history.size() == 1);
}

TEST_CASE("Noise history is decimated so it never grows past its cap") {
    Renderer r(2, 2, 1);
    r.setScene(litFloor(false));
    r.setCamera(floorCamera());
    const int steps = 2600;
    for (int i = 0; i < steps; ++i)
        r.step();
    std::vector<float> history;
    const uint32_t stride = r.noiseHistory(history);
    CHECK(history.size() <= Renderer::kMaxNoiseHistory);
    CHECK(history.size() > Renderer::kMaxNoiseHistory / 2);
    CHECK(stride >= 8);                  // 2600 passes needed at least three halvings
    CHECK((stride & (stride - 1)) == 0); // power of two
    // The last entry still describes (close to) the latest pass.
    CHECK(history.back() == doctest::Approx(r.stats().noise).epsilon(0.5));
    // Entries cover the whole run, not just its start.
    CHECK(history.size() * stride >= uint32_t(steps) - stride);
}
