#include "raytracer/presets.h"

#include "raytracer/renderer.h"

#include <cctype>
#include <cstring>

namespace rt {

namespace {

std::shared_ptr<Scene> makeCornell() {
    auto scene = std::make_shared<Scene>();
    scene->skyIntensity = 0.0f; // lit only by the ceiling light

    Material white;
    white.albedo = {0.73f, 0.73f, 0.73f};
    Material red;
    red.albedo = {0.65f, 0.05f, 0.05f};
    Material green;
    green.albedo = {0.12f, 0.45f, 0.15f};
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {17.0f, 12.0f, 4.0f};
    const int w = scene->addMaterial(white), r = scene->addMaterial(red),
              g = scene->addMaterial(green), l = scene->addMaterial(light);

    // Room spans x,z in [-2, 2], y in [0, 4]; the front (+z) is open for the camera.
    scene->addQuad({-2, 0, 2}, {-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, w);   // floor
    scene->addQuad({-2, 4, -2}, {-2, 4, 2}, {2, 4, 2}, {2, 4, -2}, w);   // ceiling
    scene->addQuad({-2, 0, -2}, {-2, 4, -2}, {2, 4, -2}, {2, 0, -2}, w); // back wall
    scene->addQuad({-2, 0, 2}, {-2, 4, 2}, {-2, 4, -2}, {-2, 0, -2}, r); // left wall
    scene->addQuad({2, 0, -2}, {2, 4, -2}, {2, 4, 2}, {2, 0, 2}, g);     // right wall
    scene->addQuad({-0.6f, 3.98f, -0.6f}, {-0.6f, 3.98f, 0.6f}, {0.6f, 3.98f, 0.6f},
                   {0.6f, 3.98f, -0.6f}, l);

    scene->addBox({-1.3f, 0, -1.2f}, {-0.2f, 2.4f, -0.1f}, w, 18.0f); // tall box
    scene->addBox({0.4f, 0, 0.1f}, {1.4f, 1.0f, 1.1f}, w, -16.0f);    // short box
    scene->build();
    return scene;
}

std::shared_ptr<Scene> makeGlassGallery() {
    auto scene = std::make_shared<Scene>();
    scene->skyTop = {0.25f, 0.35f, 0.6f};
    scene->skyBottom = {0.8f, 0.85f, 0.95f};

    Material floorMat;
    floorMat.albedo = {0.35f, 0.36f, 0.4f};
    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {5.0f, 5.0f, 4.7f};
    Material metal;
    metal.type = MaterialType::Metal;
    metal.albedo = {0.9f, 0.6f, 0.35f};
    metal.roughness = 0.1f;
    Material matte;
    matte.albedo = {0.2f, 0.4f, 0.8f};

    Texture checker;
    checker.type = TextureType::Checker;
    checker.colorA = {1.0f, 1.0f, 1.0f};
    checker.colorB = {0.35f, 0.35f, 0.4f};
    checker.scale = 0.8f;
    floorMat.texture = scene->addTexture(checker);
    scene->addPlane({0, 0, 0}, {0, 1, 0}, scene->addMaterial(floorMat));
    scene->addQuad({-3, 6, -2}, {-3, 6, 2}, {3, 6, 2}, {3, 6, -2}, scene->addMaterial(light));

    // A row of glass spheres with increasing index of refraction.
    const float iors[] = {1.1f, 1.33f, 1.5f, 1.8f, 2.4f};
    for (int i = 0; i < 5; ++i) {
        Material glass;
        glass.type = MaterialType::Dielectric;
        glass.ior = iors[i];
        scene->addSphere({{-3.6f + 1.8f * i, 0.8f, 0.0f}, 0.8f, scene->addMaterial(glass)});
    }
    scene->addBox({-4.6f, 0, -2.6f}, {-3.0f, 1.2f, -1.4f}, scene->addMaterial(metal), 25.0f);
    scene->addSphere({{3.2f, 0.5f, -2.0f}, 0.5f, scene->addMaterial(matte)});
    scene->build();
    return scene;
}

} // namespace

const char* presetName(ScenePreset preset) {
    switch (preset) {
    case ScenePreset::Showcase:
        return "Showcase";
    case ScenePreset::Cornell:
        return "Cornell box";
    case ScenePreset::GlassGallery:
        return "Glass gallery";
    }
    return "?";
}

const char* presetId(ScenePreset preset) {
    switch (preset) {
    case ScenePreset::Showcase:
        return "showcase";
    case ScenePreset::Cornell:
        return "cornell";
    case ScenePreset::GlassGallery:
        return "glass";
    }
    return "?";
}

bool presetFromId(const char* id, ScenePreset& out) {
    if (!id)
        return false;
    for (int i = 0; i < kScenePresetCount; ++i) {
        const ScenePreset p = static_cast<ScenePreset>(i);
        const char* name = presetId(p);
        size_t k = 0;
        while (name[k] && id[k] && std::tolower(static_cast<unsigned char>(id[k])) == name[k])
            ++k;
        if (name[k] == '\0' && id[k] == '\0') {
            out = p;
            return true;
        }
    }
    return false;
}

std::shared_ptr<Scene> makePresetScene(ScenePreset preset) {
    switch (preset) {
    case ScenePreset::Showcase:
        return makeDemoScene();
    case ScenePreset::Cornell:
        return makeCornell();
    case ScenePreset::GlassGallery:
        return makeGlassGallery();
    }
    return makeDemoScene();
}

OrbitCamera presetCamera(ScenePreset preset) {
    OrbitCamera c;
    switch (preset) {
    case ScenePreset::Showcase:
        break; // the defaults were tuned for it
    case ScenePreset::Cornell:
        c.yaw = 0.0f;
        c.pitch = 0.0f;
        c.distance = 9.5f;
        c.target = {0, 2, 0};
        c.fov = 40.0f;
        c.focus = 9.5f;
        break;
    case ScenePreset::GlassGallery:
        c.yaw = 0.0f;
        c.pitch = 0.28f;
        c.distance = 10.0f;
        c.target = {0, 0.8f, 0};
        c.fov = 42.0f;
        c.focus = 10.0f;
        break;
    }
    return c;
}

} // namespace rt
