#pragma once

#include "raytracer/camera.h"
#include "raytracer/scene.h"

#include <memory>
#include <string>
#include <vector>

namespace rt {

// Scene files are JSON ("aifun-scene", version 1): sky, sun, HDRI reference, textures, materials,
// spheres and triangles, plus an optional camera. Geometry is stored as built (a box is saved as
// its 12 triangles); image textures are embedded as base64; an HDRI is stored by path and reloaded
// (relative paths resolve against the scene file's folder).
std::string sceneToJson(const Scene& scene, const Camera* camera = nullptr);
bool saveSceneFile(const std::string& path, const Scene& scene, const Camera* camera = nullptr);

struct SceneLoadResult {
    bool ok = false;
    std::string error; // set when !ok (what is wrong and where)
    std::vector<std::string>
        warnings;                 // problems that still left a usable scene (e.g. missing HDRI)
    std::shared_ptr<Scene> scene; // built and ready when ok
    bool hasCamera = false;
    Camera camera;
};

// Strictly validates everything (types, ranges, material/texture indices, sizes) so a corrupt or
// hostile file produces an error rather than a crash or an unrenderable scene.
SceneLoadResult sceneFromJson(const std::string& text, const std::string& baseDir = "");
SceneLoadResult loadSceneFile(const std::string& path);

} // namespace rt
