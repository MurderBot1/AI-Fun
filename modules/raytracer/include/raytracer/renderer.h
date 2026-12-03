#pragma once

#include "raytracer/camera.h"
#include "raytracer/denoise.h"
#include "raytracer/post.h"
#include "raytracer/scene.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rt {

// Builds the default showcase scene (ground, glass/metal/diffuse spheres, a light).
std::shared_ptr<Scene> makeDemoScene();

// A snapshot of how the render is going (all since the last accumulation restart).
struct RenderStats {
    uint32_t samples = 0;      // completed passes
    double renderSeconds = 0;  // wall time spent inside sampling passes
    double lastPassMs = 0;     // duration of the most recent pass
    double pathsPerSecond = 0; // camera paths traced per second during the last pass
    uint64_t totalPaths = 0;   // camera paths traced so far
    float noise = 0;           // mean relative standard error of pixel luminance (0 = clean)
};

// Progressive CPU path tracer. Each step() adds one sample per pixel to an accumulation buffer;
// start() runs step() on a background thread so a UI can poll copyFrame().
class Renderer {
  public:
    Renderer(int width, int height, int threads = 0);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    int width() const { return m_width; }
    int height() const { return m_height; }

    // Thread-safe; any change restarts accumulation at the next step.
    void setScene(std::shared_ptr<const Scene> scene);
    void setCamera(const Camera& camera);
    void setMaxDepth(int depth);
    // Next-event estimation (explicit light sampling with MIS) on diffuse surfaces. On by default;
    // converges to the same image as plain path tracing, just with far less noise.
    void setDirectLighting(bool enabled);
    // Edge-avoiding denoise of the *displayed* frame (accumulation is untouched, so turning it off
    // or letting the sample count grow always recovers the raw image). Off by default.
    void setDenoise(bool enabled);
    // Adaptive sampling: once a pixel has `minSamples` samples and its estimated relative standard
    // error is below `threshold`, it stops being sampled, so the budget goes to noisy pixels.
    // When every pixel has converged step() goes idle (returns false). Off by default.
    // Retirement needs the pixel's whole 3x3 neighbourhood to be converged, and a pixel that has
    // seen no light at all waits for 4x minSamples. Even so it relies on variance, which is
    // unreliable for plain path tracing of small lights (rare, heavy-tailed samples): keep next-
    // event estimation on (the default) when using it.
    void setAdaptive(bool enabled, float threshold = 0.02f, uint32_t minSamples = 16);
    void setDenoiseParams(const DenoiseParams& params);
    // Tone mapping, exposure and bloom of the displayed frame (display-only, like the denoiser).
    void setPost(const PostParams& params);
    // Stop accumulating once this many samples exist (0 = unlimited).
    void setSampleLimit(uint32_t limit);

    // Renders one sample per pixel (blocking). Returns false if idle (limit reached / no scene).
    bool step();

    void start();
    void stop();

    // Copies the current tonemapped RGBA8 image (width*height*4 bytes). Returns sample count.
    uint32_t copyFrame(std::vector<uint8_t>& rgba) const;
    uint32_t sampleCount() const { return m_publishedSamples.load(); }
    // Samples taken by each pixel (row-major, width*height). Equal everywhere unless adaptive
    // sampling has retired some pixels. Returns the number of pixels still being sampled.
    size_t copySampleCounts(std::vector<uint32_t>& counts) const;
    // Timing and noise numbers for a UI / log. Safe to call from any thread.
    RenderStats stats() const;
    // Noise estimate after each completed pass since the last restart, for a convergence graph.
    // Long runs are decimated so this never exceeds kMaxNoiseHistory entries (each remaining entry
    // then covers 2^k passes; `stride` reports k's step size).
    static constexpr size_t kMaxNoiseHistory = 512;
    uint32_t noiseHistory(std::vector<float>& history) const; // returns the stride (passes/entry)
    // Fraction of pixels (0..1) that adaptive sampling has retired; 0 when it is off.
    float convergedFraction() const { return m_convergedFraction.load(); }
    // Increments each time accumulation restarts (camera/scene/depth change) and a frame from the
    // new state has been published. Lets callers tell a fresh frame from a stale sample count.
    uint32_t publishedGeneration() const { return m_publishedGeneration.load(); }

  private:
    struct Params {
        std::shared_ptr<const Scene> scene;
        Camera camera;
        int maxDepth = 8;
        bool directLighting = true;
        bool denoise = false;
        bool adaptive = false;
        float adaptiveThreshold = 0.02f;
        uint32_t adaptiveMinSamples = 16;
        DenoiseParams denoiseParams;
        PostParams post;
        uint32_t sampleLimit = 0;
    };

    struct FirstHit {
        Vec3 albedo{1, 1, 1};
        Vec3 normal;
        float depth = 0;
    };
    Vec3 trace(const Scene& scene, Ray ray, int maxDepth, bool nee, Rng& rng,
               FirstHit& first) const;
    void renderRows(const Scene& scene, const Camera& camera, int maxDepth, bool nee,
                    std::atomic<int>& nextRow, std::atomic<uint32_t>& rendered);
    void publish();
    void retireConvergedPixels();

    int m_width, m_height, m_threads;

    mutable std::mutex m_mutex; // guards m_pending, m_dirty, m_frame
    Params m_pending;
    bool m_dirty = true;
    bool m_republish = false; // display settings changed: re-tonemap/denoise without resetting
    std::vector<uint8_t> m_frame;

    // Worker-side state (only touched from step()).
    Params m_active;
    std::vector<Vec3> m_accum;
    std::vector<uint32_t> m_pixelSamples; // per-pixel sample counts
    std::vector<float> m_scratchError;
    std::vector<uint8_t> m_retired;          // adaptive: pixel no longer sampled
    std::vector<uint32_t> m_publishedCounts; // copy for copySampleCounts(), under m_mutex
    std::vector<float> m_accumLumSq; // sum of squared sample luminance, for the noise estimate
    GuideBuffers m_guideAccum;       // first-hit albedo/normal/depth sums
    std::vector<Vec3> m_scratchMean, m_scratchOut, m_scratchShown;
    uint32_t m_samples = 0;
    uint32_t m_generation = 0;

    // Stats, guarded by m_mutex.
    RenderStats m_stats;
    std::vector<float> m_noiseHistory;
    uint32_t m_noiseStride = 1;
    double m_lastPassSeconds = 0;
    uint32_t m_lastPassPaths = 0;

    std::atomic<float> m_convergedFraction{0.0f};
    std::atomic<uint32_t> m_publishedSamples{0};
    std::atomic<uint32_t> m_publishedGeneration{0};
    std::atomic<bool> m_running{false};
    std::thread m_thread;
};

} // namespace rt
