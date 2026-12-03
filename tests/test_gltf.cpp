#include "doctest/doctest.h"
#include "raytracer/base64.h"
#include "raytracer/gltf.h"

#include <algorithm>
#include <cstring>

using namespace rt;

namespace {
// One triangle (0,0,0) (1,0,0) (0,1,0) with u16 indices, as a data-URI buffer.
std::vector<uint8_t> triangleBuffer(uint16_t i0 = 0, uint16_t i1 = 1, uint16_t i2 = 2) {
    const float v[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::vector<uint8_t> b(36 + 8, 0);
    std::memcpy(b.data(), v, 36);
    const uint16_t idx[3] = {i0, i1, i2};
    std::memcpy(b.data() + 36, idx, 6);
    return b;
}

std::string gltfText(const std::string& nodeExtra = "", const std::string& materials = "",
                     const std::string& primMaterial = "", uint16_t i2 = 2) {
    const std::string uri =
        "data:application/octet-stream;base64," + base64Encode(triangleBuffer(0, 1, i2));
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
           R"("nodes":[{"mesh":0)" +
           nodeExtra +
           R"(}],)"
           R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1)" +
           primMaterial + R"(}]}],)" + materials +
           R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
           R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],)"
           R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],)"
           R"("buffers":[{"byteLength":44,"uri":")" +
           uri + R"("}]})";
}
} // namespace

TEST_CASE("glTF: loads a triangle with a default material") {
    Scene s;
    GltfResult r = loadGltf(gltfText(), "", s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.triangles == 1);
    REQUIRE(s.triangles().size() == 1);
    CHECK(s.triangles()[0].v1.x == doctest::Approx(1.0f));
    CHECK(s.triangles()[0].v2.y == doctest::Approx(1.0f));
}

TEST_CASE("glTF: node transforms (TRS) are applied") {
    Scene s;
    GltfResult r = loadGltf(gltfText(R"(,"translation":[5,0,0],"scale":[2,2,2])"), "", s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(s.triangles()[0].v0.x == doctest::Approx(5.0f));
    CHECK(s.triangles()[0].v1.x == doctest::Approx(7.0f));
}

TEST_CASE("glTF: a mirroring transform keeps the face orientation") {
    Scene a, b;
    REQUIRE(loadGltf(gltfText(), "", a).ok);
    REQUIRE(loadGltf(gltfText(R"(,"scale":[-1,1,1])"), "", b).ok);
    auto normalZ = [](const Triangle& t) {
        return (t.v1.x - t.v0.x) * (t.v2.y - t.v0.y) - (t.v1.y - t.v0.y) * (t.v2.x - t.v0.x);
    };
    CHECK(normalZ(a.triangles()[0]) > 0.0f);
    CHECK(normalZ(b.triangles()[0]) > 0.0f); // flipped geometry, winding corrected
}

TEST_CASE("glTF: materials map to path tracer materials") {
    Scene s;
    const std::string mats =
        R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.9,0.5,0.1,1],"metallicFactor":1,"roughnessFactor":0.25}}],)";
    REQUIRE(loadGltf(gltfText("", mats, R"(,"material":0)"), "", s).ok);
    const Material& m = s.materials()[s.triangles()[0].material];
    CHECK(m.type == MaterialType::Metal);
    CHECK(m.roughness == doctest::Approx(0.25f));
    CHECK(m.albedo.x == doctest::Approx(0.9f));

    Scene e;
    const std::string emissive = R"("materials":[{"emissiveFactor":[1,1,1]}],)";
    REQUIRE(loadGltf(gltfText("", emissive, R"(,"material":0)"), "", e).ok);
    CHECK(e.materials()[e.triangles()[0].material].type == MaterialType::Emissive);
}

TEST_CASE("glTF: fitHeight rescales and rests the model on the offset") {
    Scene s;
    GltfOptions o;
    o.fitHeight = 4.0f;
    o.offset = {0, 1, 0};
    REQUIRE(loadGltf(gltfText(), "", s, o).ok);
    const Triangle& t = s.triangles()[0];
    CHECK(std::min({t.v0.y, t.v1.y, t.v2.y}) == doctest::Approx(1.0f));
    CHECK(std::max({t.v0.y, t.v1.y, t.v2.y}) == doctest::Approx(5.0f));
}

TEST_CASE("glTF: binary .glb container") {
    const std::string text = [] {
        std::string j =
            R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
            R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
            R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
            R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],)"
            R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],)"
            R"("buffers":[{"byteLength":44}]})";
        while (j.size() % 4)
            j += ' ';
        const std::vector<uint8_t> bin = triangleBuffer();
        std::string out = "glTF";
        auto put = [&](uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); };
        put(2);
        put(static_cast<uint32_t>(12 + 8 + j.size() + 8 + bin.size()));
        put(static_cast<uint32_t>(j.size()));
        put(0x4E4F534A);
        out += j;
        put(static_cast<uint32_t>(bin.size()));
        put(0x004E4942);
        out.append(reinterpret_cast<const char*>(bin.data()), bin.size());
        return out;
    }();
    Scene s;
    GltfResult r = loadGltf(text, "", s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.triangles == 1);
}

TEST_CASE("glTF: malformed input is rejected, not crashed on") {
    Scene s;
    CHECK_FALSE(loadGltf("not json", "", s).ok);
    CHECK_FALSE(loadGltf(R"({"asset":{"version":"1.0"}})", "", s).ok);
    CHECK_FALSE(loadGltf(gltfText("", "", "", 9), "", s).ok); // index past the vertex count
    CHECK_FALSE(loadGltf(R"({"asset":{"version":"2.0"},"nodes":[{"children":[0]}]})", "", s)
                    .ok); // cycle / empty
    CHECK_FALSE(
        loadGltf(
            R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"children":[0]}]})",
            "", s)
            .ok);
    CHECK_FALSE(loadGltf("glTF\x02\x00\x00\x00\x10\x00\x00\x00\xff\xff\xff\xff", "", s).ok);
    std::string bad = gltfText();
    const size_t at = bad.find("\"count\":3,\"type\":\"VEC3\"");
    bad.replace(at, 9, "\"count\":900");
    CHECK_FALSE(loadGltf(bad, "", s).ok); // accessor reads past its view
    CHECK_FALSE(loadGltf(gltfText().replace(gltfText().find("data:"), 5, "/etc/"), "", s).ok);
}
