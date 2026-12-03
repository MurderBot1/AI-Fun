#include "audio/engine.h"
#include "demo_director.h"
#include "glfw/window.h"
#include "options.h"
#include "raytracer/camera_rig.h"
#include "raytracer/image_io.h"
#include "raytracer/orbit_camera.h"
#include "raytracer/presets.h"
#include "raytracer/renderer.h"
#include "raytracer/scene_io.h"
#include "ui/layer.h"
#include "vulkan_backend/backend.h"
#include "vulkan_backend/texture.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {} // namespace

int main(int argc, char** argv) {
    const Options options = parseOptions(argc, argv);
    if (!options.valid) {
        std::fprintf(
            stderr,
            "%s\nusage: app [--demo] [--demo-samples N] [--demo-fps N] [--demo-duration S] "
            "[--demo-sweep DEG] [--demo-pingpong] [--size WxH] [--seconds N]\n",
            options.error.c_str());
        return 2;
    }

    try {
        glfwmod::Window window(1280, 720, "AI-Fun Ray Tracer");

        if (!window.vulkanSupported())
            throw std::runtime_error("Vulkan is not supported on this system (no loader/driver)");

        vkbackend::Backend backend(window.vulkanInstanceProcAddr(),
                                   window.requiredVulkanExtensions());
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!window.createVulkanSurface(backend.instance(), &surface))
            throw std::runtime_error("Failed to create the Vulkan window surface");
        int fbw = 0, fbh = 0;
        window.framebufferSize(fbw, fbh);
        backend.attachSurface(surface, static_cast<uint32_t>(fbw), static_cast<uint32_t>(fbh));
        std::printf("Vulkan device: %s\n", backend.deviceName().c_str());
        std::fflush(stdout);

        ui::Layer ui(window, backend);
        const int renderWidth = options.renderWidth;
        const int renderHeight = options.renderHeight;
        vkbackend::Texture texture(backend, static_cast<uint32_t>(renderWidth),
                                   static_cast<uint32_t>(renderHeight));
        const ImTextureID imageId = ui.addTexture(texture);

        audio::Engine audio;

        rt::Renderer renderer(renderWidth, renderHeight);
        renderer.setScene(rt::makeDemoScene());
        rt::OrbitCamera orbit;
        rt::FlyCamera fly;
        bool flyMode = false;
        // Whichever camera is active produces the renderer's camera; the other follows when the
        // mode is switched (orbit <-> fly keep the same view).
        auto currentCamera = [&] { return flyMode ? fly.toCamera() : orbit.toCamera(); };
        auto setMode = [&](bool wantFly) {
            if (wantFly == flyMode)
                return;
            if (wantFly)
                fly = rt::FlyCamera::fromCamera(orbit.toCamera());
            else
                orbit = rt::orbitFromCamera(fly.toCamera());
            flyMode = wantFly;
        };
        auto applyCamera = [&](const rt::Camera& cam) { // jump to a stored view in either mode
            orbit = rt::orbitFromCamera(cam);
            fly = rt::FlyCamera::fromCamera(cam);
        };
        rt::CameraBookmarks bookmarks;
        const char* bookmarkFile = "bookmarks.txt";
        bookmarks.loadFile(bookmarkFile);
        char bookmarkName[rt::CameraBookmarks::kMaxNameLength + 1] = "view";
        renderer.setCamera(currentCamera());
        if (options.demo) // stop accumulating once a frame has converged
            renderer.setSampleLimit(options.demoSamples);
        renderer.start();

        std::vector<uint8_t> pixels;
        uint32_t uploadedSamples = 0;
        int maxDepth = 8;
        int sampleLimit = 0;
        int presetIndex = 0;
        bool sunOn = false;
        float sunElevation = 40.0f, sunAzimuth = 40.0f, sunIntensity = 30.0f;
        bool fogOn = false;
        float fogDensity = 0.1f, fogAnisotropy = 0.5f;
        // Scenes are shared with the render thread, so changes go in as a freshly built scene.
        std::shared_ptr<rt::Scene> currentScene = rt::makeDemoScene();
        renderer.setScene(currentScene);
        auto rebuildScene = [&] {
            auto scene = rt::makePresetScene(static_cast<rt::ScenePreset>(presetIndex));
            if (sunOn) {
                const float e = sunElevation * 3.14159265f / 180.0f;
                const float a = sunAzimuth * 3.14159265f / 180.0f;
                scene->sun.direction = {std::cos(e) * std::sin(a), std::sin(e),
                                        std::cos(e) * std::cos(a)};
                scene->sun.radiance = rt::Vec3{1.0f, 0.95f, 0.85f} * sunIntensity;
                scene->sun.angularRadius = 0.05f;
            }
            if (fogOn) {
                scene->medium.sigmaT = fogDensity;
                scene->medium.anisotropy = fogAnisotropy;
            }
            currentScene = scene;
            renderer.setScene(scene);
        };
        // Edits go into a private copy that is rebuilt and swapped in (the render thread keeps the
        // old one).
        auto editScene = [&](auto&& edit) {
            if (!currentScene)
                return;
            auto copy = std::make_shared<rt::Scene>(*currentScene);
            edit(*copy);
            copy->build();
            currentScene = copy;
            renderer.setScene(copy);
        };
        int selectedSphere = 0, selectedMaterial = 0;
        std::string sceneStatus;
        int screenshotCount = 0;
        std::string lastShot;
        bool chimeWhenDone = false, wasFinished = false;
        bool directLighting = true;
        bool denoise = false;
        bool adaptive = false;
        float adaptiveThreshold = 0.02f;
        rt::PostParams post;
        float volume = 0.5f;
        bool tone = false;
        float toneHz = 440.0f;
        audio.setMasterVolume(volume);

        const auto startTime = std::chrono::steady_clock::now();
        auto lastTime = startTime;
        DemoDirector::Config demoConfig;
        demoConfig.targetSamples = options.demoSamples;
        demoConfig.fps = options.demoFps;
        demoConfig.frames =
            static_cast<uint32_t>(std::lround(options.demoFps * options.demoDurationSeconds));
        demoConfig.totalYaw =
            static_cast<float>(options.demoSweepDegrees * 3.14159265358979 / 180.0);
        demoConfig.pingPong = options.demoPingPong;
        DemoDirector director(demoConfig);
        std::vector<std::vector<uint8_t>> bakedFrames; // demo: every converged frame, in order
        const float startYaw = orbit.yaw;
        int shownFrame = -1;
        bool announcePlayback = false;
        bool announcePlaybackEnd = false;
        double endGraceSeconds = -1.0; // demo: time left (after playback) before the window closes

        while (!window.shouldClose()) {
            const auto now = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(now - startTime).count();
            const float dt = std::chrono::duration<float>(now - lastTime).count();
            lastTime = now;
            if (options.seconds > 0.0 && elapsed >= options.seconds)
                window.requestClose();

            window.pollEvents();
            window.framebufferSize(fbw, fbh);
            backend.resize(static_cast<uint32_t>(fbw), static_cast<uint32_t>(fbh));

            VkCommandBuffer cmd = VK_NULL_HANDLE;
            if (!backend.beginFrame(cmd)) {
                // Minimised or swapchain being rebuilt: don't spin.
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }

            ui.beginFrame();
            ImGuiIO& io = ImGui::GetIO();

            // Mouse orbit (right button) and zoom (wheel) unless ImGui wants the mouse. The
            // scripted demo owns the camera.
            bool cameraChanged = false;
            if (!options.demo && !io.WantCaptureMouse) {
                if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
                    if (flyMode)
                        fly.look(-io.MouseDelta.x * 0.004f, -io.MouseDelta.y * 0.004f);
                    else
                        orbit.rotate(-io.MouseDelta.x * 0.005f, io.MouseDelta.y * 0.005f);
                    cameraChanged |= io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
                }
                if (io.MouseWheel != 0.0f) {
                    if (flyMode)
                        fly.move(io.MouseWheel * 0.5f, 0.0f, 0.0f);
                    else
                        orbit.zoom(1.0f - io.MouseWheel * 0.1f);
                    cameraChanged = true;
                }
            }
            // WASD to fly, Q/E down/up, Shift = faster (fly mode, when no text box has focus).
            if (!options.demo && flyMode && !io.WantCaptureKeyboard) {
                const float speed = (io.KeyShift ? 12.0f : 4.0f) * dt;
                const float fwd = (ImGui::IsKeyDown(ImGuiKey_W) ? 1.0f : 0.0f) -
                                  (ImGui::IsKeyDown(ImGuiKey_S) ? 1.0f : 0.0f);
                const float side = (ImGui::IsKeyDown(ImGuiKey_D) ? 1.0f : 0.0f) -
                                   (ImGui::IsKeyDown(ImGuiKey_A) ? 1.0f : 0.0f);
                const float up = (ImGui::IsKeyDown(ImGuiKey_E) ? 1.0f : 0.0f) -
                                 (ImGui::IsKeyDown(ImGuiKey_Q) ? 1.0f : 0.0f);
                if (fwd != 0.0f || side != 0.0f || up != 0.0f) {
                    fly.move(fwd * speed, side * speed, up * speed);
                    cameraChanged = true;
                }
            }

            // Demo mode, as if rendered in real time: first bake every frame of a smooth camera
            // sweep (each fully converged, rendered out of sight), then play them back at a fixed
            // frame rate.
            if (options.demo) {
                if (director.phase() == DemoDirector::Phase::Baking) {
                    // Read the generation first: the renderer publishes samples before generation,
                    // so a generation seen here can never be paired with an older sample count.
                    const uint32_t generation = renderer.publishedGeneration();
                    const uint32_t samples = renderer.sampleCount();
                    if (director.bakeUpdate(samples, generation)) {
                        bakedFrames.emplace_back();
                        renderer.copyFrame(bakedFrames.back());
                        texture.setPixels(bakedFrames.back().data()); // latest baked frame
                        if (director.phase() == DemoDirector::Phase::Baking) {
                            orbit.yaw = startYaw + director.yawFor(director.captured());
                            cameraChanged = true;
                        }
                    }
                } else {
                    const uint32_t frame = director.playbackFrame(dt);
                    if (static_cast<int>(frame) != shownFrame) {
                        texture.setPixels(bakedFrames[frame].data());
                        if (shownFrame < 0)
                            announcePlayback = true;
                        shownFrame = static_cast<int>(frame);
                    }
                    if (director.phase() == DemoDirector::Phase::Done) {
                        // Announce the end, then keep the last frame up briefly so the recorder
                        // can stop before the window disappears (no black tail in the video).
                        if (endGraceSeconds < 0.0) {
                            announcePlaybackEnd = true;
                            endGraceSeconds = 1.0;
                        }
                        endGraceSeconds -= dt;
                        if (endGraceSeconds <= 0.0)
                            window.requestClose();
                    }
                }
            }

            ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
            ImGui::Begin("Ray Tracer", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
            if (options.demo) {
                if (director.phase() == DemoDirector::Phase::Baking) {
                    ImGui::Text("Demo: baking frame %u/%u", director.captured() + 1,
                                director.frames());
                    ImGui::Text("Frame progress: %u/%u spp", renderer.sampleCount(),
                                options.demoSamples);
                } else {
                    ImGui::Text("Demo: playback %.0f fps", demoConfig.fps);
                }
            } else {
                ImGui::Text("Samples: %u", renderer.sampleCount());
            }
            ImGui::Text("%.1f FPS (UI)", io.Framerate);
            ImGui::Separator();
            if (ImGui::SliderInt("Max bounces", &maxDepth, 1, 16))
                renderer.setMaxDepth(maxDepth);
            if (ImGui::BeginCombo("Scene",
                                  rt::presetName(static_cast<rt::ScenePreset>(presetIndex)))) {
                for (int i = 0; i < rt::kScenePresetCount; ++i) {
                    const auto preset = static_cast<rt::ScenePreset>(i);
                    if (ImGui::Selectable(rt::presetName(preset), i == presetIndex) &&
                        i != presetIndex) {
                        presetIndex = i;
                        rebuildScene();
                        orbit = rt::presetCamera(preset);
                        fly = rt::FlyCamera::fromCamera(orbit.toCamera());
                        cameraChanged = true;
                    }
                }
                ImGui::EndCombo();
            }
            {
                bool sunChanged = ImGui::Checkbox("Sun", &sunOn);
                if (sunOn) {
                    sunChanged |= ImGui::SliderFloat("Sun elevation", &sunElevation, 2.0f, 90.0f);
                    sunChanged |= ImGui::SliderFloat("Sun azimuth", &sunAzimuth, 0.0f, 360.0f);
                    sunChanged |= ImGui::SliderFloat("Sun intensity", &sunIntensity, 1.0f, 100.0f);
                }
                if (sunChanged)
                    rebuildScene();
            }
            {
                bool fogChanged = ImGui::Checkbox("Fog", &fogOn);
                if (fogOn) {
                    fogChanged |= ImGui::SliderFloat("Fog density", &fogDensity, 0.01f, 1.0f,
                                                     "%.2f", ImGuiSliderFlags_Logarithmic);
                    fogChanged |= ImGui::SliderFloat("Fog anisotropy", &fogAnisotropy, -0.9f, 0.9f);
                }
                if (fogChanged)
                    rebuildScene();
            }
            ImGui::Checkbox("Chime when finished", &chimeWhenDone);
            {
                // "Finished" = the sample limit was reached or every pixel converged.
                const bool finished = (sampleLimit > 0 && renderer.sampleCount() >=
                                                              static_cast<uint32_t>(sampleLimit)) ||
                                      (adaptive && renderer.convergedFraction() >= 1.0f);
                if (finished && !wasFinished && chimeWhenDone && !options.demo)
                    audio.playChime();
                wasFinished = finished;
            }
            if (ImGui::Checkbox("Next-event estimation", &directLighting))
                renderer.setDirectLighting(directLighting);
            if (ImGui::Checkbox("Denoise", &denoise))
                renderer.setDenoise(denoise);
            bool adaptiveChanged = ImGui::Checkbox("Adaptive sampling", &adaptive);
            if (adaptive) {
                adaptiveChanged |= ImGui::SliderFloat("Noise target", &adaptiveThreshold, 0.005f,
                                                      0.1f, "%.3f", ImGuiSliderFlags_Logarithmic);
                ImGui::TextDisabled("%.0f%% of pixels converged",
                                    renderer.convergedFraction() * 100.0f);
            }
            if (adaptiveChanged)
                renderer.setAdaptive(adaptive, adaptiveThreshold);
            {
                int tm = static_cast<int>(post.toneMap);
                bool postChanged = ImGui::Combo("Tone mapping", &tm, "Clamp\0Reinhard\0ACES\0");
                post.toneMap = static_cast<rt::ToneMap>(tm);
                postChanged |= ImGui::SliderFloat("Exposure", &post.exposure, 0.1f, 4.0f);
                postChanged |= ImGui::SliderFloat("Bloom", &post.bloom, 0.0f, 2.0f);
                postChanged |=
                    ImGui::SliderFloat("Bloom threshold", &post.bloomThreshold, 0.2f, 4.0f);
                if (postChanged)
                    renderer.setPost(post);
            }
            if (ImGui::SliderInt("Sample limit (0 = off)", &sampleLimit, 0, 2048))
                renderer.setSampleLimit(static_cast<uint32_t>(sampleLimit));
            {
                bool fly_ = flyMode;
                if (ImGui::RadioButton("Orbit", !fly_))
                    setMode(false);
                ImGui::SameLine();
                if (ImGui::RadioButton("Free-fly", fly_))
                    setMode(true);
            }
            cameraChanged |=
                ImGui::SliderFloat("FOV", flyMode ? &fly.fov : &orbit.fov, 10.0f, 90.0f);
            cameraChanged |= ImGui::SliderFloat(
                "Aperture", flyMode ? &fly.aperture : &orbit.aperture, 0.0f, 1.0f);
            cameraChanged |= ImGui::SliderFloat("Focus distance",
                                                flyMode ? &fly.focus : &orbit.focus, 1.0f, 30.0f);
            if (ImGui::Button("Save screenshot")) {
                std::vector<uint8_t> shot;
                const uint32_t spp = renderer.copyFrame(shot);
                char name[64];
                std::snprintf(name, sizeof name, "screenshot_%04d.png", ++screenshotCount);
                lastShot = rt::writeImage(name, shot, renderWidth, renderHeight)
                               ? std::string("Saved ") + name + " (" + std::to_string(spp) + " spp)"
                               : std::string("Could not save ") + name;
            }
            if (!lastShot.empty())
                ImGui::TextDisabled("%s", lastShot.c_str());
            if (ImGui::Button("Restart accumulation"))
                cameraChanged = true;
            ImGui::TextDisabled(
                flyMode ? "Right-drag: look   WASD/QE: fly (Shift = fast)   Wheel: dolly"
                        : "Right-drag: orbit   Wheel: zoom");
            if (ImGui::CollapsingHeader("Camera bookmarks")) {
                ImGui::InputText("Name", bookmarkName, sizeof bookmarkName);
                if (ImGui::Button("Save view")) {
                    if (bookmarks.save(bookmarkName, currentCamera()))
                        bookmarks.saveFile(bookmarkFile);
                }
                std::string toRemove;
                for (const rt::Bookmark& b : bookmarks.all()) {
                    ImGui::PushID(b.name.c_str());
                    if (ImGui::Button(b.name.c_str())) {
                        applyCamera(b.camera);
                        cameraChanged = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("x"))
                        toRemove = b.name;
                    ImGui::PopID();
                }
                if (!toRemove.empty() && bookmarks.remove(toRemove))
                    bookmarks.saveFile(bookmarkFile);
            }
            ImGui::End();

            {
                const rt::RenderStats st = renderer.stats();
                // Secondary windows hug the right edge: the main panel on the left keeps growing
                // and must never be overlapped by them.
                ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, 12.0f),
                                        ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
                ImGui::Begin("Render stats", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
                ImGui::Text("%u samples in %.1f s", st.samples, st.renderSeconds);
                ImGui::Text("%.1f ms/pass   %.2f Mpaths/s", st.lastPassMs, st.pathsPerSecond / 1e6);
                ImGui::Text("Noise estimate: %.2f%%", st.noise * 100.0f);
                std::vector<float> history;
                const uint32_t stride = renderer.noiseHistory(history);
                if (history.size() > 1) {
                    ImGui::PlotLines("##noise", history.data(), static_cast<int>(history.size()), 0,
                                     "noise vs samples", 0.0f, FLT_MAX, ImVec2(240, 60));
                    ImGui::TextDisabled("1 point = %u pass%s", stride, stride == 1 ? "" : "es");
                }
                ImGui::End();
            }

            if (!options.demo) {
                ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, 420.0f),
                                        ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
                ImGui::Begin("Scene editor", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
                if (ImGui::Button("Save scene")) {
                    sceneStatus =
                        currentScene && rt::saveSceneFile("scene.json", *currentScene, nullptr)
                            ? "Saved scene.json"
                            : "Could not save scene.json";
                }
                ImGui::SameLine();
                if (ImGui::Button("Load scene")) {
                    const rt::SceneLoadResult lr = rt::loadSceneFile("scene.json");
                    if (lr.ok) {
                        currentScene = lr.scene;
                        renderer.setScene(lr.scene);
                        if (lr.hasCamera) {
                            applyCamera(lr.camera);
                            cameraChanged = true;
                        }
                        selectedSphere = selectedMaterial = 0;
                        sceneStatus =
                            "Loaded scene.json" +
                            (lr.warnings.empty() ? std::string() : " (" + lr.warnings[0] + ")");
                    } else {
                        sceneStatus = "Load failed: " + lr.error;
                    }
                }
                if (!sceneStatus.empty())
                    ImGui::TextDisabled("%s", sceneStatus.c_str());
                if (currentScene) {
                    const auto& spheres = currentScene->spheres();
                    const auto& mats = currentScene->materials();
                    if (ImGui::CollapsingHeader("Spheres")) {
                        if (!spheres.empty()) {
                            selectedSphere = std::min<int>(selectedSphere, (int)spheres.size() - 1);
                            ImGui::SliderInt("Sphere", &selectedSphere, 0, (int)spheres.size() - 1);
                            rt::Sphere sp = spheres[selectedSphere];
                            bool ch = ImGui::DragFloat3("Centre", &sp.center.x, 0.02f);
                            ch |= ImGui::DragFloat("Radius", &sp.radius, 0.01f, 0.01f, 100.0f);
                            ch |= ImGui::SliderInt("Material##sphere", &sp.material, 0,
                                                   (int)mats.size() - 1);
                            if (ch)
                                editScene(
                                    [&](rt::Scene& sc) { sc.editSpheres()[selectedSphere] = sp; });
                            if (ImGui::Button("Delete sphere")) {
                                editScene([&](rt::Scene& sc) {
                                    sc.editSpheres().erase(sc.editSpheres().begin() +
                                                           selectedSphere);
                                });
                                cameraChanged = true;
                            }
                            ImGui::SameLine();
                        }
                        if (ImGui::Button("Add sphere")) {
                            editScene([&](rt::Scene& sc) {
                                sc.addSphere({{0.0f, 1.0f, 0.0f}, 0.5f, 0});
                            });
                            selectedSphere = (int)currentScene->spheres().size() - 1;
                        }
                    }
                    if (ImGui::CollapsingHeader("Materials") && !mats.empty()) {
                        selectedMaterial = std::min<int>(selectedMaterial, (int)mats.size() - 1);
                        ImGui::SliderInt("Material", &selectedMaterial, 0, (int)mats.size() - 1);
                        rt::Material m = mats[selectedMaterial];
                        int type = static_cast<int>(m.type);
                        bool ch = ImGui::Combo("Type", &type,
                                               "Lambertian\0Metal\0Dielectric\0Emissive\0");
                        m.type = static_cast<rt::MaterialType>(type);
                        ch |= ImGui::ColorEdit3("Albedo", &m.albedo.x);
                        ch |= ImGui::SliderFloat("Roughness", &m.roughness, 0.0f, 1.0f);
                        ch |= ImGui::SliderFloat("IOR", &m.ior, 1.0f, 3.0f);
                        ch |=
                            ImGui::ColorEdit3("Emission", &m.emission.x,
                                              ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
                        if (ch)
                            editScene(
                                [&](rt::Scene& sc) { sc.editMaterials()[selectedMaterial] = m; });
                    }
                }
                ImGui::End();
            }

            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, 240.0f),
                                    ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
            ImGui::Begin("Audio", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
            ImGui::Text("Device: %s", audio.ok() ? "ready" : "unavailable");
            if (ImGui::SliderFloat("Volume", &volume, 0.0f, 1.0f))
                audio.setMasterVolume(volume);
            bool toneChanged = ImGui::Checkbox("Test tone", &tone);
            toneChanged |= ImGui::SliderFloat("Frequency (Hz)", &toneHz, 80.0f, 2000.0f);
            if (toneChanged)
                audio.setTone(tone, toneHz);
            ImGui::End();

            if (cameraChanged)
                renderer.setCamera(currentCamera());

            // Interactive mode shows the progressively refining image; demo mode only shows
            // finished frames (uploaded above).
            if (!options.demo && renderer.sampleCount() != uploadedSamples) {
                uploadedSamples = renderer.copyFrame(pixels);
                texture.setPixels(pixels.data());
            }
            texture.recordUpload(cmd);

            // Draw the render letterboxed behind the UI.
            const ImVec2 area = io.DisplaySize;
            const float scale = std::min(area.x / renderWidth, area.y / renderHeight);
            const ImVec2 size(renderWidth * scale, renderHeight * scale);
            const ImVec2 min((area.x - size.x) * 0.5f, (area.y - size.y) * 0.5f);
            ImGui::GetBackgroundDrawList()->AddImage(imageId, min,
                                                     ImVec2(min.x + size.x, min.y + size.y));

            backend.beginRenderPass(cmd);
            ui.render(cmd);
            backend.endFrame();

            if (announcePlayback) {
                // The recording script waits for this line before it starts capturing.
                std::printf("DEMO_PLAYBACK_START\n");
                std::fflush(stdout);
                announcePlayback = false;
            }
            if (announcePlaybackEnd) {
                std::printf("DEMO_PLAYBACK_END\n");
                std::fflush(stdout);
                announcePlaybackEnd = false;
            }
            if (options.demo) {
                // While baking, keep a software-rendered UI from starving the path tracer of CPU;
                // during playback the renderer is idle and the loop must keep the frame rate.
                const bool baking = director.phase() == DemoDirector::Phase::Baking;
                std::this_thread::sleep_for(std::chrono::milliseconds(baking ? 100 : 8));
            }
        }

        renderer.stop();
        backend.waitIdle();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Fatal: %s\n", e.what());
        return 1;
    }
    return 0;
}
