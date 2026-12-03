#include "doctest/doctest.h"
#include "raytracer/presets.h"
#include "raytracer/scene_io.h"

using namespace rt;

TEST_CASE("scene round-trips through JSON with identical geometry") {
    Camera cam;
    auto scene = makePresetScene(ScenePreset::Cornell);
    const std::string a = sceneToJson(*scene, &cam);
    SceneLoadResult r = sceneFromJson(a);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.hasCamera);
    CHECK(r.scene->triangles().size() == scene->triangles().size());
    CHECK(r.scene->spheres().size() == scene->spheres().size());
    CHECK(r.scene->materials().size() == scene->materials().size());
    // Saving the loaded scene reproduces the same text.
    CHECK(sceneToJson(*r.scene, &r.camera) == a);
}

TEST_CASE("image textures survive base64 embedding") {
    Scene s;
    Texture t;
    t.type = TextureType::Image;
    t.width = 2;
    t.height = 1;
    t.rgb = {1, 2, 3, 250, 251, 255};
    s.addTexture(t);
    Material m;
    m.texture = 0;
    s.addMaterial(m);
    s.addSphere({{0, 0, 0}, 1.0f, 0});
    s.build();
    SceneLoadResult r = sceneFromJson(sceneToJson(s));
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.scene->textures()[0].rgb == t.rgb);
}

TEST_CASE("invalid scene files are rejected with a message") {
    CHECK_FALSE(sceneFromJson("not json").ok);
    CHECK_FALSE(sceneFromJson("{}").ok);
    CHECK_FALSE(sceneFromJson(R"({"format":"aifun-scene","version":2})").ok);
    const char* head =
        R"({"format":"aifun-scene","version":1,"materials":[{"type":"lambertian"}],)";
    auto bad = [&](const std::string& tail) {
        SceneLoadResult r = sceneFromJson(head + tail);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.error.empty());
    };
    bad(R"("spheres":[{"center":[0,0,0],"radius":1,"material":5}]})");  // bad material index
    bad(R"("spheres":[{"center":[0,0,0],"radius":-1,"material":0}]})"); // bad radius
    bad(R"("spheres":[{"center":[0,0],"radius":1,"material":0}]})");    // bad vector
    bad(R"("triangles":[[0,0,0,1,0,0,0,1,0]]})");                       // missing material
    bad(R"("textures":[{"type":"image","width":2,"height":2,"data":"AAAA"}]})"); // size mismatch
    SceneLoadResult ok = sceneFromJson(
        std::string(head) + R"("spheres":[{"center":[0,0,0],"radius":1,"material":0}]})");
    CHECK_MESSAGE(ok.ok, ok.error);
}

TEST_CASE("missing HDRI degrades to a warning") {
    SceneLoadResult r = sceneFromJson(
        R"({"format":"aifun-scene","version":1,"materials":[{"type":"lambertian"}],"hdri":{"path":"nope.hdr"}})");
    CHECK(r.ok);
    CHECK(r.warnings.size() == 1);
}

TEST_CASE("an edited copy of a scene rebuilds without touching the original") {
    auto original = makePresetScene(ScenePreset::Showcase);
    Scene copy(*original);
    const Sphere before = original->spheres()[0];
    copy.editSpheres()[0].radius = before.radius * 2.0f;
    copy.editMaterials()[0].roughness = 0.9f;
    copy.build();
    CHECK(original->spheres()[0].radius == before.radius);
    CHECK(copy.spheres()[0].radius == before.radius * 2.0f);
    Hit h;
    const Ray ray{copy.spheres()[0].center + Vec3{0, 0, 10}, Vec3{0, 0, -1}};
    CHECK(copy.intersect(ray, 1e-3f, 1e9f, h));
}

TEST_CASE("fog survives a save/load round trip and bad fog is rejected") {
    Scene s;
    s.addMaterial({});
    s.medium.sigmaT = 0.25f;
    s.medium.anisotropy = -0.4f;
    s.build();
    SceneLoadResult r = sceneFromJson(sceneToJson(s));
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.scene->medium.enabled());
    CHECK(r.scene->medium.sigmaT == doctest::Approx(0.25f));
    CHECK(r.scene->medium.anisotropy == doctest::Approx(-0.4f));
    const char* head =
        R"({"format":"aifun-scene","version":1,"materials":[{"type":"lambertian"}],"medium":)";
    CHECK_FALSE(sceneFromJson(std::string(head) + R"({"sigmaT":-1}})").ok);
    CHECK_FALSE(sceneFromJson(std::string(head) + R"({"sigmaT":1,"anisotropy":1.5}})").ok);
    CHECK_FALSE(
        sceneFromJson(std::string(head) + R"({"sigmaT":1,"boxMin":[1,1,1],"boxMax":[0,0,0]}})").ok);
}
