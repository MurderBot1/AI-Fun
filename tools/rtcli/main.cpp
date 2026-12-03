// Headless renderer: rtcli [--denoise] [--adaptive THRESHOLD] [--no-nee] [--scene
// showcase|cornell|glass] [--obj model.obj] [--gltf model.gltf|glb] [--load scene.json] [--save
// scene.json] [width height samples output.ppm|png]
#include "raytracer/gltf.h"
#include "raytracer/image_io.h"
#include "raytracer/obj.h"
#include "raytracer/presets.h"
#include "raytracer/renderer.h"
#include "raytracer/scene_io.h"
#include "vulkan_backend/gpu_tracer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    bool denoise = false, nee = true;
    rt::ScenePreset preset = rt::ScenePreset::Showcase;
    float fogDensity = 0.0f, fogG = 0.0f;
    bool useGpu = false;
    const char* objPath = nullptr;
    const char* gltfPath = nullptr;
    const char* loadPath = nullptr;
    const char* savePath = nullptr;
    float adaptive = 0.0f;
    rt::PostParams post;
    float sunElevation = -1.0f;
    const char* hdrPath = nullptr;
    int n = 0;
    for (int i = 0; i < argc; ++i) { // pull the flags out; the rest stay positional
        if (i > 0 && std::strcmp(argv[i], "--denoise") == 0)
            denoise = true;
        else if (i > 0 && std::strcmp(argv[i], "--no-nee") == 0)
            nee = false;
        else if (i > 0 && std::strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
            if (!rt::presetFromId(argv[++i], preset)) {
                std::fprintf(stderr, "unknown scene '%s' (showcase, cornell, glass)\n", argv[i]);
                return 1;
            }
        } else if (i > 0 && std::strcmp(argv[i], "--tonemap") == 0 && i + 1 < argc) {
            const char* m = argv[++i];
            if (std::strcmp(m, "clamp") == 0)
                post.toneMap = rt::ToneMap::Clamp;
            else if (std::strcmp(m, "reinhard") == 0)
                post.toneMap = rt::ToneMap::Reinhard;
            else if (std::strcmp(m, "aces") == 0)
                post.toneMap = rt::ToneMap::ACES;
            else {
                std::fprintf(stderr, "unknown tone map '%s' (clamp, reinhard, aces)\n", m);
                return 1;
            }
        } else if (i > 0 && std::strcmp(argv[i], "--sun") == 0 && i + 1 < argc)
            sunElevation = static_cast<float>(std::atof(argv[++i]));
        else if (i > 0 && std::strcmp(argv[i], "--adaptive") == 0 && i + 1 < argc)
            adaptive = static_cast<float>(std::atof(argv[++i]));
        else if (i > 0 && std::strcmp(argv[i], "--hdr") == 0 && i + 1 < argc)
            hdrPath = argv[++i];
        else if (i > 0 && std::strcmp(argv[i], "--bloom") == 0 && i + 1 < argc)
            post.bloom = static_cast<float>(std::atof(argv[++i]));
        else if (i > 0 && std::strcmp(argv[i], "--load") == 0 && i + 1 < argc)
            loadPath = argv[++i];
        else if (i > 0 && std::strcmp(argv[i], "--save") == 0 && i + 1 < argc)
            savePath = argv[++i];
        else if (i > 0 && std::strcmp(argv[i], "--gltf") == 0 && i + 1 < argc)
            gltfPath = argv[++i];
        else if (i > 0 && std::strcmp(argv[i], "--gpu") == 0)
            useGpu = true;
        else if (i > 0 && std::strcmp(argv[i], "--fog") == 0 && i + 1 < argc)
            fogDensity = static_cast<float>(std::atof(argv[++i]));
        else if (i > 0 && std::strcmp(argv[i], "--fog-g") == 0 && i + 1 < argc)
            fogG = static_cast<float>(std::atof(argv[++i]));
        else if (i > 0 && std::strcmp(argv[i], "--obj") == 0 && i + 1 < argc)
            objPath = argv[++i];
        else
            argv[n++] = argv[i];
    }
    argc = n;
    const int width = argc > 1 ? std::atoi(argv[1]) : 480;
    const int height = argc > 2 ? std::atoi(argv[2]) : 270;
    const int samples = argc > 3 ? std::atoi(argv[3]) : 16;
    const char* path = argc > 4 ? argv[4] : "out.ppm";
    if (width <= 0 || height <= 0 || samples <= 0) {
        std::fprintf(stderr, "usage: rtcli [--denoise] [--no-nee] [--scene showcase|cornell|glass] "
                             "[width height samples output.ppm|png]\n");
        return 1;
    }

    rt::Renderer renderer(width, height);
    renderer.setDirectLighting(nee);
    renderer.setDenoise(denoise);
    auto scene = rt::makePresetScene(preset);
    rt::Camera camera = rt::presetCamera(preset).toCamera();
    if (loadPath) { // a saved scene replaces the preset (and its camera, if it stored one)
        const rt::SceneLoadResult lr = rt::loadSceneFile(loadPath);
        if (!lr.ok) {
            std::fprintf(stderr, "cannot load %s: %s\n", loadPath, lr.error.c_str());
            return 1;
        }
        for (const std::string& w : lr.warnings)
            std::fprintf(stderr, "warning: %s\n", w.c_str());
        scene = lr.scene;
        if (lr.hasCamera)
            camera = lr.camera;
    }
    if (objPath) { // drop the model (2 units tall, centred) into the scene
        rt::Material m;
        m.albedo = {0.75f, 0.7f, 0.65f};
        rt::ObjOptions opt;
        opt.fitHeight = 2.0f;
        const rt::ObjResult r = rt::loadObjFile(objPath, *scene, scene->addMaterial(m), opt);
        if (!r.ok) {
            std::fprintf(stderr, "cannot load %s: %s\n", objPath, r.error.c_str());
            return 1;
        }
        scene->build();
    }
    if (gltfPath) { // same placement as --obj: 2 units tall, centred, resting on the floor
        rt::GltfOptions opt;
        opt.fitHeight = 2.0f;
        const rt::GltfResult r = rt::loadGltfFile(gltfPath, *scene, opt);
        if (!r.ok) {
            std::fprintf(stderr, "cannot load %s: %s\n", gltfPath, r.error.c_str());
            return 1;
        }
        for (const std::string& w : r.warnings)
            std::fprintf(stderr, "warning: %s\n", w.c_str());
        scene->build();
    }
    if (fogDensity > 0.0f) { // a fog bank over the whole ground area
        scene->medium.sigmaT = fogDensity;
        scene->medium.anisotropy = std::max(-0.95f, std::min(0.95f, fogG));
    }
    if (sunElevation >= 0.0f) {
        const float e = sunElevation * 3.14159265f / 180.0f, az = 0.7f;
        scene->sun.direction = {std::cos(e) * std::sin(az), std::sin(e),
                                std::cos(e) * std::cos(az)};
        scene->sun.radiance = {30.0f, 28.0f, 24.0f};
        scene->sun.angularRadius = 0.05f;
    }
    if (hdrPath) {
        auto hdri = std::make_shared<rt::Hdri>();
        std::string err;
        if (!rt::loadHdrFile(hdrPath, *hdri, err)) {
            std::fprintf(stderr, "cannot load %s: %s\n", hdrPath, err.c_str());
            return 1;
        }
        scene->setHdri(hdri);
        scene->hdriPath = hdrPath;
    }
    if (savePath && !rt::saveSceneFile(savePath, *scene, &camera)) {
        std::fprintf(stderr, "cannot write %s\n", savePath);
        return 1;
    }
    if (useGpu) { // experimental Vulkan compute path (no NEE / textures / sun / fog)
        std::string err;
        auto gpu = vkbackend::GpuTracer::create(width, height, err);
        if (!gpu) {
            std::fprintf(stderr, "GPU tracer unavailable: %s\n", err.c_str());
            return 1;
        }
        std::fprintf(stderr,
                     "note: the GPU path has no next-event estimation, textures, sun, HDRI or "
                     "fog (compare with --no-nee)\n");
        gpu->setScene(*scene);
        gpu->setCamera(camera);
        if (!gpu->render(samples)) {
            std::fprintf(stderr, "GPU render failed\n");
            return 1;
        }
        std::vector<float> rgb;
        gpu->readback(rgb);
        std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4, 255);
        for (size_t i = 0; i < rgb.size() / 3; ++i)
            for (int c = 0; c < 3; ++c) {
                const float v = std::min(1.0f, std::max(0.0f, rgb[i * 3 + c]));
                out[i * 4 + c] = static_cast<uint8_t>(std::pow(v, 1.0f / 2.2f) * 255.0f + 0.5f);
            }
        if (!rt::writeImage(path, out, width, height)) {
            std::fprintf(stderr, "cannot write %s\n", path);
            return 1;
        }
        std::printf("wrote %s (%dx%d, %d spp, GPU: %s)\n", path, width, height, samples,
                    gpu->deviceName().c_str());
        return 0;
    }
    if (adaptive > 0.0f)
        renderer.setAdaptive(true, adaptive);
    renderer.setPost(post);
    renderer.setScene(scene);
    renderer.setCamera(camera);
    int taken = 0;
    for (int i = 0; i < samples; ++i, ++taken)
        if (!renderer.step())
            break; // adaptive sampling: every pixel has converged

    std::vector<uint8_t> rgba;
    renderer.copyFrame(rgba);

    if (!rt::writeImage(path, rgba, width, height)) {
        std::fprintf(stderr, "cannot write %s\n", path);
        return 1;
    }
    const rt::RenderStats st = renderer.stats();
    std::printf("wrote %s (%dx%d, %d spp%s)\n", path, width, height, taken,
                taken < samples ? ", stopped early: all pixels converged" : "");
    std::printf("  %.2f s, %.2f Mpaths/s, noise estimate %.2f%%\n", st.renderSeconds,
                st.pathsPerSecond / 1e6, st.noise * 100.0f);
    return 0;
}
