#pragma once

#include "raytracer/camera.h"
#include "raytracer/orbit_camera.h"

#include <iosfwd>
#include <string>
#include <vector>

namespace rt {

// First-person camera: a position plus yaw/pitch (radians). yaw = 0 looks down -z, positive yaw
// turns towards +x... (right-handed, y up); positive pitch looks up.
struct FlyCamera {
    static constexpr float kMaxPitch = 1.5f;

    Vec3 position{0, 2, 7};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float fov = 40.0f;
    float aperture = 0.0f;
    float focus = 7.0f;

    Vec3 forward() const;
    Vec3 right() const;
    void look(float dYaw, float dPitch); // clamps pitch
    // Moves along the camera's forward/right axes and the world up axis.
    void move(float forwardAmount, float rightAmount, float upAmount);

    // `target` is placed at the focus distance along the view direction.
    Camera toCamera() const;
    static FlyCamera fromCamera(const Camera& camera);
};

// Builds an orbit camera that views the same thing as `camera` (target and distance are taken
// from it; yaw/pitch are derived).
OrbitCamera orbitFromCamera(const Camera& camera);

struct Bookmark {
    std::string name;
    Camera camera;
};

// A short list of named camera positions. Names are unique; saving an existing name replaces it.
class CameraBookmarks {
  public:
    static constexpr size_t kMaxBookmarks = 32;
    static constexpr size_t kMaxNameLength = 40;

    // Returns false only when the list is full and `name` is new.
    bool save(const std::string& name, const Camera& camera);
    bool remove(const std::string& name);
    const Bookmark* find(const std::string& name) const;
    const std::vector<Bookmark>& all() const { return m_items; }

    // One bookmark per line: "name<TAB>px py pz tx ty tz fov aperture focus". Lines that do not
    // parse are skipped. load() replaces the current contents and returns how many were read.
    void write(std::ostream& out) const;
    size_t read(std::istream& in);
    bool saveFile(const std::string& path) const;
    size_t loadFile(const std::string& path);

  private:
    std::vector<Bookmark> m_items;
};

} // namespace rt
