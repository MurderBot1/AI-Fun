#pragma once

#include "raytracer/scene.h"

#include <iosfwd>
#include <string>

namespace rt {

struct ObjOptions {
    float scale = 1.0f;
    Vec3 offset{0, 0, 0};
    // Rescale so the mesh is `fitHeight` tall, centred on x/z at the offset, with its lowest point
    // resting on offset.y. Overrides `scale`. 0 = off.
    float fitHeight = 0.0f;
};

struct ObjResult {
    bool ok = false;
    size_t triangles = 0;
    std::string error;
};

// Reads Wavefront OBJ geometry (v and f records; polygons are fan-triangulated, negative and
// v/vt/vn indices supported, everything else ignored) and adds it to `scene` with `material`.
// Call scene.build() afterwards.
ObjResult loadObj(std::istream& in, Scene& scene, int material, const ObjOptions& options = {});
ObjResult loadObjFile(const std::string& path, Scene& scene, int material,
                      const ObjOptions& options = {});

} // namespace rt
