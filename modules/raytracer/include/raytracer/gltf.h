#pragma once

#include "raytracer/scene.h"

#include <string>
#include <vector>

namespace rt {

struct GltfOptions {
    float scale = 1.0f;
    Vec3 offset{0, 0, 0};
    // Rescale so the model is `fitHeight` tall, centred on x/z at the offset, resting on offset.y.
    // Overrides `scale`. 0 = off.
    float fitHeight = 0.0f;
};

struct GltfResult {
    bool ok = false;
    size_t triangles = 0;
    size_t materials = 0;
    std::string error;
    std::vector<std::string> warnings; // unsupported features that were skipped
};

// Loads glTF 2.0 (.gltf with embedded or sibling buffers, or binary .glb): the default scene's node
// hierarchy (matrices or TRS), triangle / strip / fan primitives, and pbrMetallicRoughness base
// colour, metallic, roughness and emissive factors (plus KHR_materials_transmission/ior as glass).
// Textures, skins, animation, morph targets, cameras and sparse accessors are ignored or rejected
// (see `warnings` / `error`). Adds materials and triangles to `scene`; call scene.build() after.
GltfResult loadGltf(const std::string& bytes, const std::string& baseDir, Scene& scene,
                    const GltfOptions& options = {});
GltfResult loadGltfFile(const std::string& path, Scene& scene, const GltfOptions& options = {});

} // namespace rt
