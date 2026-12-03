#include "raytracer/camera_rig.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace rt {

Vec3 FlyCamera::forward() const {
    return {-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
}

Vec3 FlyCamera::right() const {
    return {std::cos(yaw), 0.0f, -std::sin(yaw)};
}

void FlyCamera::look(float dYaw, float dPitch) {
    yaw += dYaw;
    pitch = std::clamp(pitch + dPitch, -kMaxPitch, kMaxPitch);
}

void FlyCamera::move(float forwardAmount, float rightAmount, float upAmount) {
    position = position + forward() * forwardAmount + right() * rightAmount + Vec3{0, upAmount, 0};
}

Camera FlyCamera::toCamera() const {
    Camera c;
    c.position = position;
    // The target sits at the focus distance, so switching to an orbit camera pivots about the
    // point that is in focus and the view does not jump.
    c.target = position + forward() * std::max(focus, OrbitCamera::kMinDistance);
    c.verticalFovDegrees = fov;
    c.aperture = aperture;
    c.focusDistance = focus;
    return c;
}

FlyCamera FlyCamera::fromCamera(const Camera& camera) {
    FlyCamera f;
    f.position = camera.position;
    const Vec3 d = normalize(camera.target - camera.position);
    if (dot(d, d) > 0.0f) {
        f.pitch = std::asin(std::clamp(d.y, -1.0f, 1.0f));
        f.pitch = std::clamp(f.pitch, -kMaxPitch, kMaxPitch);
        // Straight up/down has no meaningful yaw; keep the default.
        if (std::fabs(d.x) + std::fabs(d.z) > 1e-6f)
            f.yaw = std::atan2(-d.x, -d.z);
    }
    f.fov = camera.verticalFovDegrees;
    f.aperture = camera.aperture;
    f.focus = camera.focusDistance;
    return f;
}

OrbitCamera orbitFromCamera(const Camera& camera) {
    OrbitCamera o;
    o.target = camera.target;
    const Vec3 offset = camera.position - camera.target;
    const float dist = length(offset);
    o.distance = std::clamp(dist, OrbitCamera::kMinDistance, OrbitCamera::kMaxDistance);
    if (dist > 1e-6f) {
        o.pitch = std::clamp(std::asin(std::clamp(offset.y / dist, -1.0f, 1.0f)),
                             -OrbitCamera::kMaxPitch, OrbitCamera::kMaxPitch);
        if (std::fabs(offset.x) + std::fabs(offset.z) > 1e-6f)
            o.yaw = std::atan2(offset.x, offset.z);
    }
    o.fov = camera.verticalFovDegrees;
    o.aperture = camera.aperture;
    o.focus = camera.focusDistance;
    return o;
}

bool CameraBookmarks::save(const std::string& rawName, const Camera& camera) {
    std::string name;
    for (char c : rawName.substr(0, kMaxNameLength))
        name += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c; // keep the file format intact
    while (!name.empty() && name.back() == ' ')
        name.pop_back();
    if (name.empty())
        name = "view";
    for (Bookmark& b : m_items)
        if (b.name == name) {
            b.camera = camera;
            return true;
        }
    if (m_items.size() >= kMaxBookmarks)
        return false;
    m_items.push_back({name, camera});
    return true;
}

bool CameraBookmarks::remove(const std::string& name) {
    const auto it = std::find_if(m_items.begin(), m_items.end(),
                                 [&](const Bookmark& b) { return b.name == name; });
    if (it == m_items.end())
        return false;
    m_items.erase(it);
    return true;
}

const Bookmark* CameraBookmarks::find(const std::string& name) const {
    for (const Bookmark& b : m_items)
        if (b.name == name)
            return &b;
    return nullptr;
}

void CameraBookmarks::write(std::ostream& out) const {
    out.precision(9);
    for (const Bookmark& b : m_items) {
        const Camera& c = b.camera;
        out << b.name << '\t' << c.position.x << ' ' << c.position.y << ' ' << c.position.z << ' '
            << c.target.x << ' ' << c.target.y << ' ' << c.target.z << ' ' << c.verticalFovDegrees
            << ' ' << c.aperture << ' ' << c.focusDistance << '\n';
    }
}

size_t CameraBookmarks::read(std::istream& in) {
    m_items.clear();
    std::string line;
    while (std::getline(in, line)) {
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0)
            continue;
        std::istringstream nums(line.substr(tab + 1));
        Camera c;
        float v[9];
        bool ok = true;
        for (float& x : v)
            ok = ok && (nums >> x) && std::isfinite(x);
        if (!ok || v[6] < 1.0f || v[6] > 170.0f || v[7] < 0.0f || v[8] <= 0.0f)
            continue; // malformed or nonsensical: skip rather than load a broken camera
        c.position = {v[0], v[1], v[2]};
        c.target = {v[3], v[4], v[5]};
        c.verticalFovDegrees = v[6];
        c.aperture = v[7];
        c.focusDistance = v[8];
        if (m_items.size() < kMaxBookmarks)
            save(line.substr(0, tab), c);
    }
    return m_items.size();
}

bool CameraBookmarks::saveFile(const std::string& path) const {
    std::ofstream f(path);
    if (!f)
        return false;
    write(f);
    return static_cast<bool>(f);
}

size_t CameraBookmarks::loadFile(const std::string& path) {
    std::ifstream f(path);
    if (!f) {
        m_items.clear();
        return 0;
    }
    return read(f);
}

} // namespace rt
