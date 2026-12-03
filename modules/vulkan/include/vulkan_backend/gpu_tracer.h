#pragma once

#include "raytracer/camera.h"
#include "raytracer/scene.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vkbackend {

// EXPERIMENTAL Vulkan compute path tracer. Owns a headless Vulkan instance + device (no window), so
// it works from tools and tests. It mirrors the CPU tracer's materials and BVH but has no
// next-event estimation, textures, sun/HDRI or fog, so compare it against `rtcli --no-nee`.
class GpuTracer {
  public:
    // Returns nullptr (with `error` set) when no Vulkan loader / compute device is available.
    static std::unique_ptr<GpuTracer> create(uint32_t width, uint32_t height, std::string& error);
    ~GpuTracer();
    GpuTracer(const GpuTracer&) = delete;
    GpuTracer& operator=(const GpuTracer&) = delete;

    const std::string& deviceName() const;

    void setScene(const rt::Scene& scene);    // uploads geometry; resets accumulation
    void setCamera(const rt::Camera& camera); // resets accumulation
    void setMaxDepth(int depth);

    // Adds `samples` samples per pixel and blocks until the GPU is done. False on a Vulkan error.
    bool render(uint32_t samples);
    uint32_t sampleCount() const;

    // Mean radiance per pixel, RGB floats, top row first (width * height * 3 values).
    void readback(std::vector<float>& rgb) const;

  private:
    GpuTracer();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vkbackend
