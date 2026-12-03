#include "raytracer/hdri.h"
#include "raytracer/renderer.h"

#include <doctest/doctest.h>

#include <cmath>
#include <sstream>

using namespace rt;

namespace {
Vec3 uniformSphere(Rng& rng) {
    return rng.unitVector();
}

// A lopsided environment: bright band near the horizon on one side, dim elsewhere.
Hdri lopsidedHdri() {
    const int w = 32, h = 16;
    std::vector<Vec3> px(w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float v = 0.1f + 0.05f * y;
            if (x >= 4 && x < 8 && y >= 5 && y < 9)
                v = 25.0f;
            px[y * w + x] = {v, v * 0.8f, v * 0.6f};
        }
    Hdri hdri;
    REQUIRE(hdri.set(w, h, px));
    return hdri;
}

// RGBE bytes for a linear colour.
void rgbe(std::string& out, float r, float g, float b) {
    const float m = std::max(r, std::max(g, b));
    if (m < 1e-32f) {
        out.append(4, '\0');
        return;
    }
    int e;
    const float f = std::frexp(m, &e) * 256.0f / m;
    out += static_cast<char>(static_cast<int>(r * f));
    out += static_cast<char>(static_cast<int>(g * f));
    out += static_cast<char>(static_cast<int>(b * f));
    out += static_cast<char>(e + 128);
}
} // namespace

TEST_CASE("HDRI pdf integrates to one over the sphere") {
    const Hdri hdri = lopsidedHdri();
    Rng rng(5);
    double sum = 0;
    const int n = 400000;
    for (int i = 0; i < n; ++i)
        sum += hdri.pdf(uniformSphere(rng));
    CHECK(sum / n * 4.0 * 3.14159265358979 == doctest::Approx(1.0).epsilon(0.03));
}

TEST_CASE("HDRI importance sampling is unbiased and prefers bright texels") {
    const Hdri hdri = lopsidedHdri();
    Rng rng(9);
    // Reference: integral of luminance-weighted radiance by uniform sphere sampling.
    double uniform = 0;
    const int n = 300000;
    for (int i = 0; i < n; ++i)
        uniform += hdri.radiance(uniformSphere(rng)).x;
    uniform = uniform / n * 4.0 * 3.14159265358979;

    double estimate = 0;
    int brightHits = 0;
    for (int i = 0; i < n; ++i) {
        Vec3 d, rad;
        float pdf;
        REQUIRE(hdri.sample(rng, d, rad, pdf));
        CHECK(pdf == doctest::Approx(hdri.pdf(d)).epsilon(0.02));
        CHECK(length(d) == doctest::Approx(1.0f));
        estimate += rad.x / pdf;
        brightHits += rad.x > 10.0f;
    }
    estimate /= n;
    CHECK(estimate == doctest::Approx(uniform).epsilon(0.03));
    CHECK(brightHits > n / 2); // the bright patch is a tiny fraction of the sphere by area
}

TEST_CASE("HDRI yaw rotates the map and a black map cannot be sampled") {
    Hdri hdri = lopsidedHdri();
    // Direction through the centre of a bright texel (x = 5, y = 7 of 32x16).
    const float phi = (5.5f / 32.0f - 0.5f) * 2.0f * 3.14159265f,
                theta = 7.5f / 16.0f * 3.14159265f;
    const Vec3 d{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
    const float a = hdri.radiance(d).x;
    hdri.yaw = 0.5f;
    CHECK(a > 20.0f);
    CHECK(hdri.radiance(d).x < 1.0f); // the bright patch moved away
    Hdri black;
    REQUIRE(black.set(4, 2, std::vector<Vec3>(8, Vec3{0, 0, 0})));
    Rng rng(1);
    Vec3 d2, r;
    float pdf;
    CHECK_FALSE(black.sample(rng, d2, r, pdf));
    CHECK_FALSE(Hdri().set(0, 4, {}));
    CHECK_FALSE(Hdri().set(2, 2, std::vector<Vec3>(3)));
}

TEST_CASE("Radiance .hdr loader reads flat and run-length encoded files") {
    { // flat: width 4 (< 8 is never RLE)
        std::string data = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
        for (int i = 0; i < 8; ++i)
            rgbe(data, 0.5f * (i + 1), 0.25f, 0.125f);
        std::istringstream in(data);
        Hdri h;
        std::string err;
        REQUIRE(loadHdr(in, h, err));
        CHECK(h.width() == 4);
        CHECK(h.height() == 2);
        // Texel 0 (top-left): look straight along its direction.
        CHECK(h.radiance({0.0f, 1.0f, 0.0f}).z > 0.0f);
    }
    { // RLE: width 8, one run per channel
        std::string data = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8\n";
        data += std::string("\x02\x02\x00\x08", 4);
        std::string px;
        rgbe(px, 2.0f, 1.0f, 0.5f); // r,g,b mantissas + shared exponent
        for (int c = 0; c < 4; ++c) {
            data += static_cast<char>(128 + 8); // run of 8
            data += px[c];
        }
        std::istringstream in(data);
        Hdri h;
        std::string err;
        REQUIRE(loadHdr(in, h, err));
        const Vec3 c = h.radiance({1, 0, 0});
        CHECK(c.x == doctest::Approx(2.0f).epsilon(0.02));
        CHECK(c.y == doctest::Approx(1.0f).epsilon(0.02));
        CHECK(c.z == doctest::Approx(0.5f).epsilon(0.02));
    }
}

TEST_CASE("Radiance .hdr loader rejects malformed files without crashing") {
    const char* bad[] = {
        "P6\n1 1\n255\n",
        "#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n",
        "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n+Y 1 +X 1\n",
        "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 4\nabc",      // truncated
        "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 99999 +X 99999\n", // absurd size
    };
    for (const char* text : bad) {
        std::istringstream in(std::string(text, std::char_traits<char>::length(text)));
        Hdri h;
        std::string err;
        CHECK_FALSE(loadHdr(in, h, err));
        CHECK_FALSE(err.empty());
    }
    // RLE with a run that overruns the scanline.
    std::string data = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8\n";
    data += std::string("\x02\x02\x00\x08", 4);
    data += static_cast<char>(128 + 100);
    data += 'x';
    std::istringstream in(data);
    Hdri h;
    std::string err;
    CHECK_FALSE(loadHdr(in, h, err));
    std::string e2;
    CHECK_FALSE(loadHdrFile("/no/such/file.hdr", h, e2));
}

namespace {
// Looks straight down at an infinite diffuse floor (albedo 0.5) and returns the mean red channel
// as a display value, converted back to linear.
double floorRadiance(const std::shared_ptr<Scene>& s, bool nee, int spp, float height = 5.0f) {
    Material floorMat;
    floorMat.albedo = {0.5f, 0.5f, 0.5f};
    s->addPlane({0, 0, 0}, {0, 1, 0}, s->addMaterial(floorMat));
    s->build();
    Camera cam;
    cam.position = {0, height, 0.01f};
    cam.target = {0, 0, 0};
    cam.up = {0, 0, -1};
    cam.verticalFovDegrees = 20.0f;
    Renderer r(16, 16, 2);
    r.setScene(s);
    r.setCamera(cam);
    r.setDirectLighting(nee);
    for (int i = 0; i < spp; ++i)
        r.step();
    std::vector<uint8_t> img;
    r.copyFrame(img);
    double sum = 0;
    for (size_t i = 0; i < img.size(); i += 4)
        sum += std::pow(img[i] / 255.0, 2.2);
    return sum / (img.size() / 4);
}
} // namespace

TEST_CASE("A uniform HDRI lights a floor to albedo * L, with and without NEE") {
    for (bool nee : {false, true}) {
        auto s = std::make_shared<Scene>();
        auto hdri = std::make_shared<Hdri>();
        REQUIRE(hdri->set(16, 8, std::vector<Vec3>(16 * 8, Vec3{1, 1, 1})));
        s->setHdri(hdri);
        CHECK(s->lightCount() == 1);
        CHECK(floorRadiance(s, nee, 200) == doctest::Approx(0.5).epsilon(0.04));
    }
}

TEST_CASE("A small sun lights a floor with the analytic irradiance") {
    auto s = std::make_shared<Scene>();
    s->skyIntensity = 0.0f;
    s->sun.direction = {0, 1, 0};
    s->sun.angularRadius = 0.2f;
    s->sun.radiance = {20, 20, 20};
    CHECK(s->sunEnabled());
    CHECK(s->lightCount() == 1);
    // E = L * 2pi(1 - cos r) at normal incidence; outgoing = albedo / pi * E.
    const double expected =
        0.5 / 3.14159265358979 * 20.0 * 2.0 * 3.14159265358979 * (1.0 - std::cos(0.2));
    CHECK(floorRadiance(s, true, 200) == doctest::Approx(expected).epsilon(0.05));
}

TEST_CASE("The sun disc is visible in the sky and a blocked sun casts shadow") {
    Scene s;
    s.skyIntensity = 0.0f;
    s.sun.direction = {0, 1, 0};
    s.sun.angularRadius = 0.1f;
    s.sun.radiance = {5, 5, 5};
    CHECK(s.sky({0, 1, 0}).x == doctest::Approx(5.0f));
    CHECK(s.sky({1, 0, 0}).x == doctest::Approx(0.0f));

    // Floor shadowed by a big sphere directly under the sun stays dark; open floor is lit.
    auto scene = std::make_shared<Scene>();
    scene->skyIntensity = 0.0f;
    scene->sun = s.sun;
    scene->addSphere({{0, 3, 0}, 1.5f, scene->addMaterial({})});
    // The camera sits under the sphere and looks at the middle of its shadow.
    CHECK(floorRadiance(scene, true, 64, 1.0f) < 0.01);
}
