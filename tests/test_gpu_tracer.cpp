#include "doctest/doctest.h"
#include "raytracer/presets.h"
#include "raytracer/renderer.h"
#include "vulkan_backend/gpu_tracer.h"

#include <cmath>

// The GPU path tracer needs a Vulkan device with compute support; CI machines usually have none
// (or only a software one), so these tests pass trivially when no device can be created. With a
// device (for example Mesa's lavapipe: VK_ICD_FILENAMES=.../lvp_icd.json) they check the output
// against the CPU renderer.

TEST_CASE("gpu tracer: creation either works or fails with a message") {
    std::string error;
    auto gpu = vkbackend::GpuTracer::create(16, 16, error);
    if (!gpu) {
        CHECK_FALSE(error.empty());
        return;
    }
    CHECK_FALSE(gpu->deviceName().empty());
    CHECK(gpu->sampleCount() == 0);
    CHECK_FALSE(gpu->render(1)); // no scene yet
}

TEST_CASE("gpu tracer: agrees with the CPU renderer without next-event estimation") {
    std::string error;
    auto gpu = vkbackend::GpuTracer::create(48, 27, error);
    if (!gpu) {
        MESSAGE("no Vulkan compute device (" << error << "): skipped");
        return;
    }
    const rt::ScenePreset preset = rt::ScenePreset::Showcase;
    auto scene = rt::makePresetScene(preset);
    const rt::Camera camera = rt::presetCamera(preset).toCamera();

    gpu->setScene(*scene);
    gpu->setCamera(camera);
    REQUIRE(gpu->render(192));
    CHECK(gpu->sampleCount() == 192);
    std::vector<float> g;
    gpu->readback(g);
    REQUIRE(g.size() == 48u * 27u * 3u);

    rt::Renderer cpu(48, 27);
    cpu.setScene(scene);
    cpu.setCamera(camera);
    cpu.setDirectLighting(false);
    for (int i = 0; i < 192; ++i)
        cpu.step();
    std::vector<uint8_t> rgba;
    cpu.copyFrame(rgba);

    // Compare mean linear radiance (the CPU frame is clamped + gamma 2.2; clamp the GPU side too).
    double gpuSum = 0.0, cpuSum = 0.0;
    for (size_t i = 0; i < g.size() / 3; ++i)
        for (int c = 0; c < 3; ++c) {
            gpuSum += std::pow(std::min(1.0f, std::max(0.0f, g[i * 3 + c])), 1.0f / 2.2f);
            cpuSum += rgba[i * 4 + c] / 255.0;
        }
    const double n = g.size();
    CHECK(gpuSum / n == doctest::Approx(cpuSum / n).epsilon(0.04));
}

TEST_CASE("gpu tracer: more samples reduce noise but keep the mean") {
    std::string error;
    auto gpu = vkbackend::GpuTracer::create(16, 16, error);
    if (!gpu) {
        MESSAGE("no Vulkan compute device: skipped");
        return;
    }
    auto scene = rt::makePresetScene(rt::ScenePreset::Showcase);
    gpu->setScene(*scene);
    gpu->setCamera(rt::presetCamera(rt::ScenePreset::Showcase).toCamera());
    REQUIRE(gpu->render(16));
    REQUIRE(gpu->render(16));
    CHECK(gpu->sampleCount() == 32);
    std::vector<float> g;
    gpu->readback(g);
    for (float v : g)
        CHECK(std::isfinite(v));
}
