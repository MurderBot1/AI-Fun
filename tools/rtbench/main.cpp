// Micro benchmarks for the ray tracer core: rtbench [--quick]
//   bvh build   - time to build the BVH for a dense triangle mesh
//   intersect   - closest-hit rays/second against that mesh (single thread)
//   render      - samples/second of the full path tracer on each preset (all threads)
// Prints one "name: value unit" line per result so CI logs are easy to diff.
#include "raytracer/presets.h"
#include "raytracer/renderer.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
using Clock = std::chrono::steady_clock;

double seconds(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double>(b - a).count();
}

// A rolling heightfield of n x n quads (2 n^2 triangles).
void addTerrain(rt::Scene& s, int n, int material) {
    auto h = [](float x, float z) { return 0.6f * std::sin(x * 1.7f) * std::cos(z * 1.3f); };
    const float step = 0.05f;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const float x0 = i * step, x1 = x0 + step, z0 = j * step, z1 = z0 + step;
            s.addQuad({x0, h(x0, z0), z0}, {x0, h(x0, z1), z1}, {x1, h(x1, z1), z1},
                      {x1, h(x1, z0), z0}, material);
        }
}
} // namespace

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
    const int terrainN = quick ? 80 : 250; // 12.8k vs 125k triangles
    const int rayCount = quick ? 200000 : 2000000;
    const int renderSamples = quick ? 2 : 8;

    rt::Scene scene;
    const int mat = scene.addMaterial({});
    addTerrain(scene, terrainN, mat);

    auto t0 = Clock::now();
    scene.build();
    auto t1 = Clock::now();
    std::printf("bvh build (%zu triangles): %.1f ms\n", scene.primitiveCount(),
                seconds(t0, t1) * 1000.0);

    rt::Rng rng(1);
    const float extent = terrainN * 0.05f;
    unsigned hits = 0;
    t0 = Clock::now();
    for (int i = 0; i < rayCount; ++i) {
        const rt::Vec3 origin{rng.nextFloat() * extent, 3.0f, rng.nextFloat() * extent};
        const rt::Vec3 dir = rt::normalize({rng.nextFloat() - 0.5f, -1.0f, rng.nextFloat() - 0.5f});
        rt::Hit hit;
        hits += scene.intersect({origin, dir}, 1e-3f, 1e30f, hit);
    }
    t1 = Clock::now();
    std::printf("intersect: %.2f Mrays/s (%u/%d hit)\n", rayCount / seconds(t0, t1) / 1e6, hits,
                rayCount);

    // Clustered scene: a dense mesh plus huge ground quads and sparse far-away spheres. A
    // median-split BVH wastes a lot of work here; the SAH build does not.
    {
        rt::Scene clustered;
        const int cm = clustered.addMaterial({});
        addTerrain(clustered, terrainN / 2, cm);
        clustered.addQuad({-500, -0.8f, -500}, {-500, -0.8f, 500}, {500, -0.8f, 500},
                          {500, -0.8f, -500}, cm);
        rt::Rng crng(7);
        for (int i = 0; i < 400; ++i)
            clustered.addSphere({{(crng.nextFloat() - 0.5f) * 800.0f, crng.nextFloat() * 6.0f,
                                  (crng.nextFloat() - 0.5f) * 800.0f},
                                 0.3f,
                                 cm});
        t0 = Clock::now();
        clustered.build();
        t1 = Clock::now();
        std::printf("clustered bvh build (%zu prims): %.1f ms\n", clustered.primitiveCount(),
                    seconds(t0, t1) * 1000.0);
        const float ce = terrainN * 0.5f * 0.05f;
        unsigned chits = 0;
        t0 = Clock::now();
        for (int i = 0; i < rayCount; ++i) {
            const rt::Vec3 origin{rng.nextFloat() * ce, 3.0f, rng.nextFloat() * ce};
            const rt::Vec3 dir = rt::normalize(
                {rng.nextFloat() - 0.5f, -0.6f - rng.nextFloat(), rng.nextFloat() - 0.5f});
            rt::Hit hit;
            chits += clustered.intersect({origin, dir}, 1e-3f, 1e30f, hit);
        }
        t1 = Clock::now();
        std::printf("clustered intersect: %.2f Mrays/s (%u/%d hit)\n",
                    rayCount / seconds(t0, t1) / 1e6, chits, rayCount);
    }

    for (int i = 0; i < rt::kScenePresetCount; ++i) {
        const rt::ScenePreset preset = static_cast<rt::ScenePreset>(i);
        rt::Renderer r(320, 180);
        r.setScene(rt::makePresetScene(preset));
        r.setCamera(rt::presetCamera(preset).toCamera());
        r.step(); // warm up threads / caches
        t0 = Clock::now();
        for (int s = 0; s < renderSamples; ++s)
            r.step();
        t1 = Clock::now();
        std::printf("render %-14s: %.2f samples/s (320x180)\n", rt::presetName(preset),
                    renderSamples / seconds(t0, t1));
    }
    return hits > 0 ? 0 : 1; // a benchmark whose rays all miss is measuring nothing
}
