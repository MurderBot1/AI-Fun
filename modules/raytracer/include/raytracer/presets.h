#pragma once

#include "raytracer/orbit_camera.h"
#include "raytracer/scene.h"

#include <memory>

namespace rt {

enum class ScenePreset { Showcase, Cornell, GlassGallery };

constexpr int kScenePresetCount = 3;

// Short display name ("Showcase", "Cornell box", ...) and a CLI-friendly id ("showcase", ...).
const char* presetName(ScenePreset preset);
const char* presetId(ScenePreset preset);
// Looks a preset up by CLI id (case-insensitive). Returns false if unknown.
bool presetFromId(const char* id, ScenePreset& out);

// A built scene (build() already called) and a good starting camera for it.
std::shared_ptr<Scene> makePresetScene(ScenePreset preset);
OrbitCamera presetCamera(ScenePreset preset);

} // namespace rt
