#include "raytracer/renderer.h"

#include <algorithm>
#include <chrono>

namespace rt {

std::shared_ptr<Scene> makeDemoScene() {
    auto scene = std::make_shared<Scene>();

    Material ground;
    ground.albedo = {0.45f, 0.5f, 0.45f};
    const int groundMat = scene->addMaterial(ground);

    Material diffuse;
    diffuse.albedo = {0.8f, 0.25f, 0.2f};
    const int diffuseMat = scene->addMaterial(diffuse);

    Material metal;
    metal.type = MaterialType::Metal;
    metal.albedo = {0.85f, 0.75f, 0.5f};
    metal.roughness = 0.05f;
    const int metalMat = scene->addMaterial(metal);

    Material glass;
    glass.type = MaterialType::Dielectric;
    glass.ior = 1.5f;
    const int glassMat = scene->addMaterial(glass);

    Material light;
    light.type = MaterialType::Emissive;
    light.emission = {12.0f, 11.0f, 9.0f};
    const int lightMat = scene->addMaterial(light);

    scene->addQuad({-30, 0, -30}, {-30, 0, 30}, {30, 0, 30}, {30, 0, -30}, groundMat);
    scene->addSphere({{-2.2f, 1.0f, 0.0f}, 1.0f, diffuseMat});
    scene->addSphere({{0.0f, 1.0f, 0.0f}, 1.0f, glassMat});
    scene->addSphere({{2.2f, 1.0f, 0.0f}, 1.0f, metalMat});
    scene->addSphere({{0.0f, 6.0f, -1.0f}, 1.5f, lightMat});

    Rng rng(42);
    for (int i = 0; i < 40; ++i) {
        const float x = rng.nextFloat() * 14.0f - 7.0f;
        const float z = rng.nextFloat() * 10.0f - 7.0f;
        if (std::fabs(x) < 3.5f && std::fabs(z) < 1.6f)
            continue;
        Material m;
        m.albedo = {rng.nextFloat(), rng.nextFloat(), rng.nextFloat()};
        if (rng.nextFloat() < 0.35f) {
            m.type = MaterialType::Metal;
            m.roughness = rng.nextFloat() * 0.4f;
        }
        scene->addSphere({{x, 0.25f, z}, 0.25f, scene->addMaterial(m)});
    }

    scene->build();
    return scene;
}

Renderer::Renderer(int width, int height, int threads)
    : m_width(std::max(1, width)), m_height(std::max(1, height)) {
    m_threads =
        threads > 0 ? threads : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    const size_t n = static_cast<size_t>(m_width) * m_height;
    m_accum.assign(n, Vec3{});
    m_accumLumSq.assign(n, 0.0f);
    m_pixelSamples.assign(n, 0);
    m_retired.assign(n, 0);
    m_publishedCounts.assign(n, 0);
    m_guideAccum.albedo.assign(n, Vec3{});
    m_guideAccum.normal.assign(n, Vec3{});
    m_guideAccum.depth.assign(n, 0.0f);
    m_frame.assign(static_cast<size_t>(m_width) * m_height * 4, 0);
}

Renderer::~Renderer() {
    stop();
}

void Renderer::setScene(std::shared_ptr<const Scene> scene) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.scene = std::move(scene);
    m_dirty = true;
}

void Renderer::setCamera(const Camera& camera) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.camera = camera;
    m_dirty = true;
}

void Renderer::setMaxDepth(int depth) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.maxDepth = std::max(1, depth);
    m_dirty = true;
}

void Renderer::setDirectLighting(bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.directLighting = enabled;
    m_dirty = true;
}

void Renderer::setAdaptive(bool enabled, float threshold, uint32_t minSamples) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.adaptive = enabled;
    m_pending.adaptiveThreshold = std::max(1e-4f, threshold);
    m_pending.adaptiveMinSamples = std::max(2u, minSamples);
    m_dirty = true;
}

size_t Renderer::copySampleCounts(std::vector<uint32_t>& counts) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    counts = m_publishedCounts;
    size_t active = 0;
    for (uint32_t c : counts)
        active += c < m_publishedSamples.load();
    return counts.size() - active;
}

RenderStats Renderer::stats() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stats;
}

uint32_t Renderer::noiseHistory(std::vector<float>& history) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    history = m_noiseHistory;
    return m_noiseStride;
}

void Renderer::setDenoise(bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.denoise = enabled;
    m_republish = true; // display-only: no need to restart accumulation
}

void Renderer::setDenoiseParams(const DenoiseParams& params) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.denoiseParams = params;
    m_republish = true;
}

void Renderer::setPost(const PostParams& params) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.post = params;
    m_republish = true;
}

void Renderer::setSampleLimit(uint32_t limit) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.sampleLimit = limit; // does not restart accumulation
}

namespace {
constexpr float kInvPi = 0.31830988618f;

float schlick(float cosine, float ior) {
    float r0 = (1.0f - ior) / (1.0f + ior);
    r0 *= r0;
    return r0 + (1.0f - r0) * std::pow(1.0f - cosine, 5.0f);
}

// Henyey-Greenstein phase function (a solid-angle pdf); cosTheta is between the direction the light
// was travelling and the direction it scatters into, so g > 0 favours going straight on.
float hgPhase(float cosTheta, float g) {
    const float denom = 1.0f + g * g - 2.0f * g * cosTheta;
    return (1.0f - g * g) / (4.0f * 3.14159265f * denom * std::sqrt(std::max(denom, 1e-6f)));
}

// Samples a scattered direction around the travel direction `w`.
Vec3 hgSample(const Vec3& w, float g, Rng& rng) {
    float cosT;
    const float u1 = rng.nextFloat(), u2 = rng.nextFloat();
    if (std::fabs(g) < 1e-3f) {
        cosT = 1.0f - 2.0f * u1;
    } else {
        const float sq = (1.0f - g * g) / (1.0f - g + 2.0f * g * u1);
        cosT = (1.0f + g * g - sq * sq) / (2.0f * g);
    }
    cosT = std::max(-1.0f, std::min(1.0f, cosT));
    const float sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
    const float phi = 6.2831853f * u2;
    const Vec3 a = std::fabs(w.x) > 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 v = normalize(cross(w, a));
    const Vec3 u = cross(v, w);
    return normalize(u * (sinT * std::cos(phi)) + v * (sinT * std::sin(phi)) + w * cosT);
}
} // namespace

Vec3 Renderer::trace(const Scene& scene, Ray ray, int maxDepth, bool nee, Rng& rng,
                     FirstHit& first) const {
    Vec3 radiance{0, 0, 0};
    Vec3 throughput{1, 1, 1};
    nee = nee && scene.lightCount() > 0;
    // Set when the previous bounce was a light-sampled diffuse one: emission found by the BSDF ray
    // is then weighted against the light-sampling strategy (power heuristic).
    bool prevDiffuse = false;
    float prevBsdfPdf = 0.0f;
    Vec3 prevOrigin;

    for (int depth = 0; depth < maxDepth; ++depth) {
        Hit hit;
        const bool found = scene.intersect(ray, 1e-3f, 1e30f, hit);

        // Participating medium: sample a free-flight distance; if it ends before the next surface
        // the light scatters inside the medium. (Surviving the flight needs no weight: the
        // transmittance cancels against the probability of getting that far.)
        if (scene.medium.enabled()) {
            float m0, m1;
            if (scene.medium.overlap(ray, 0.0f, found ? hit.t : 1e30f, m0, m1)) {
                const float d = -std::log(1.0f - rng.nextFloat()) / scene.medium.sigmaT;
                if (d < m1 - m0) {
                    const Vec3 p = ray.at(m0 + d);
                    if (depth == 0) {
                        first.albedo = {1, 1, 1};
                        first.normal = {0, 0, 0}; // not filtered by the denoiser
                        first.depth = m0 + d;
                    }
                    throughput = throughput * scene.medium.albedo;
                    const float g = scene.medium.anisotropy;
                    if (nee) {
                        LightSample ls;
                        if (scene.sampleLight(p, rng, ls) && ls.pdf > 0.0f) {
                            Hit sh;
                            const bool visible =
                                ls.environment
                                    ? !scene.intersect({p, ls.direction}, 1e-3f, 1e30f, sh)
                                : ls.distance < 1e29f
                                    ? !scene.intersect({p, ls.direction}, 1e-3f,
                                                       ls.distance * 0.999f, sh)
                                    : (scene.intersect({p, ls.direction}, 1e-3f, 1e30f, sh) &&
                                       sh.light == ls.light);
                            if (visible) {
                                const float phase = hgPhase(dot(ray.direction, ls.direction), g);
                                const float pl2 = ls.pdf * ls.pdf;
                                const float w = pl2 / (pl2 + phase * phase);
                                const float T = scene.medium.transmittance(
                                    {p, ls.direction}, std::min(ls.distance, 1e29f));
                                radiance += throughput * ls.radiance * (phase * w * T / ls.pdf);
                            }
                        }
                    }
                    const Vec3 dir = hgSample(ray.direction, g, rng);
                    if (nee) {
                        prevDiffuse = true;
                        prevBsdfPdf = hgPhase(dot(ray.direction, dir), g);
                        prevOrigin = p;
                    } else {
                        prevDiffuse = false;
                    }
                    ray = {p, dir};
                    continue;
                }
            }
        }

        if (!found) {
            if (depth == 0) {
                first.albedo = {1, 1, 1};
                first.normal = -ray.direction;
                first.depth = 1e4f;
            }
            radiance += throughput *
                        scene.environmentRadiance(ray.direction, prevDiffuse ? prevBsdfPdf : 0.0f);
            break;
        }

        const Material& mat = scene.material(hit.material);
        if (depth == 0) {
            first.depth = hit.t;
            if (mat.type == MaterialType::Lambertian) {
                first.albedo = scene.albedoAt(hit);
                first.normal = hit.normal;
            } else if (mat.type == MaterialType::Emissive) {
                first.albedo = {1, 1, 1};
                first.normal = hit.normal;
            } // metal / glass: normal stays zero = not filtered
        }
        if (prevDiffuse && hit.light >= 0) {
            const float pl = scene.lightPdf(prevOrigin, hit.point, hit.normal, hit.light);
            const float pb2 = prevBsdfPdf * prevBsdfPdf;
            radiance += throughput * mat.emission * (pb2 / (pb2 + pl * pl));
        } else {
            radiance += throughput * mat.emission;
        }
        prevDiffuse = false;

        switch (mat.type) {
        case MaterialType::Emissive:
            return radiance;
        case MaterialType::Lambertian: {
            const Vec3 albedo = scene.albedoAt(hit);
            Vec3 dir = hit.normal + rng.unitVector();
            if (dot(dir, dir) < 1e-8f)
                dir = hit.normal;
            dir = normalize(dir);
            if (nee) {
                LightSample ls;
                if (scene.sampleLight(hit.point, rng, ls)) {
                    const float cosS = dot(hit.normal, ls.direction);
                    Hit sh;
                    if (cosS > 0.0f && ls.pdf > 0.0f) {
                        const bool visible =
                            ls.environment
                                ? !scene.intersect({hit.point, ls.direction}, 1e-3f, 1e30f, sh)
                            : ls.distance < 1e29f
                                ? !scene.intersect({hit.point, ls.direction}, 1e-3f,
                                                   ls.distance * 0.999f, sh)
                                : (scene.intersect({hit.point, ls.direction}, 1e-3f, 1e30f, sh) &&
                                   sh.light == ls.light);
                        if (visible) {
                            const float pb = cosS * kInvPi;
                            const float pl2 = ls.pdf * ls.pdf;
                            const float w = pl2 / (pl2 + pb * pb);
                            const float T =
                                scene.medium.enabled()
                                    ? scene.medium.transmittance({hit.point, ls.direction},
                                                                 std::min(ls.distance, 1e29f))
                                    : 1.0f;
                            radiance += throughput * albedo * ls.radiance *
                                        (cosS * kInvPi * w * T / ls.pdf);
                        }
                    }
                }
                prevDiffuse = true;
                prevBsdfPdf = std::max(dot(hit.normal, dir), 0.0f) * kInvPi;
                prevOrigin = hit.point;
            }
            ray = {hit.point, dir};
            throughput = throughput * albedo;
            break;
        }
        case MaterialType::Metal: {
            const Vec3 albedo = scene.albedoAt(hit);
            Vec3 dir = reflect(ray.direction, hit.normal) + rng.inUnitSphere() * mat.roughness;
            if (dot(dir, hit.normal) <= 0.0f)
                return radiance; // scattered into the surface: absorbed
            ray = {hit.point, normalize(dir)};
            throughput = throughput * albedo;
            break;
        }
        case MaterialType::Dielectric: {
            const float ratio = hit.frontFace ? 1.0f / mat.ior : mat.ior;
            const float cosT = std::min(dot(-ray.direction, hit.normal), 1.0f);
            const float sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
            Vec3 dir;
            if (ratio * sinT > 1.0f || schlick(cosT, ratio) > rng.nextFloat()) {
                dir = reflect(ray.direction, hit.normal);
            } else {
                const Vec3 perp = (ray.direction + hit.normal * cosT) * ratio;
                const Vec3 par = hit.normal * -std::sqrt(std::fabs(1.0f - dot(perp, perp)));
                dir = perp + par;
            }
            ray = {hit.point, normalize(dir)};
            break;
        }
        }

        // Russian roulette keeps long paths cheap without biasing the result.
        if (depth >= 3) {
            const float p = std::min(0.95f, std::max(0.05f, maxComponent(throughput)));
            if (rng.nextFloat() > p)
                break;
            throughput *= 1.0f / p;
        }
    }
    return radiance;
}

void Renderer::renderRows(const Scene& scene, const Camera& camera, int maxDepth, bool nee,
                          std::atomic<int>& nextRow, std::atomic<uint32_t>& rendered) {
    const float aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    for (int y = nextRow++; y < m_height; y = nextRow++) {
        for (int x = 0; x < m_width; ++x) {
            const uint64_t pixel = static_cast<uint64_t>(y) * m_width + x;
            if (m_retired[pixel])
                continue;
            // Seeded by the pixel's own sample number, so results do not depend on thread count or
            // on which other pixels adaptive sampling has retired.
            const uint32_t sampleIndex = m_pixelSamples[pixel];
            Rng rng(pixel * 0x9E3779B97F4A7C15ULL + sampleIndex, pixel);
            const float u = (x + rng.nextFloat()) / m_width;
            const float v = 1.0f - (y + rng.nextFloat()) / m_height; // image row 0 is the top
            FirstHit first;
            Vec3 c = trace(scene, camera.getRay(u, v, aspect, rng), maxDepth, nee, rng, first);
            m_guideAccum.albedo[pixel] += first.albedo;
            m_guideAccum.normal[pixel] += first.normal;
            m_guideAccum.depth[pixel] += first.depth;
            // Clamp fireflies and reject NaNs from degenerate paths.
            if (!(c.x == c.x && c.y == c.y && c.z == c.z))
                c = {0, 0, 0};
            const float m = maxComponent(c);
            if (m > 12.0f)
                c = c * (12.0f / m);
            m_accum[pixel] += c;
            const float lum = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
            m_accumLumSq[pixel] += lum * lum;
            ++m_pixelSamples[pixel];
            rendered.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

// Decides which pixels stop being sampled. Runs single-threaded between sampling passes, so the
// outcome depends only on the accumulated data (deterministic) and may look at neighbours.
void Renderer::retireConvergedPixels() {
    const size_t n = m_accum.size();
    const uint32_t minSamples = m_active.adaptiveMinSamples;
    // Relative standard error of each pixel's mean luminance, or +inf if it is too early to tell.
    m_scratchError.assign(n, 1e30f);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t cnt = m_pixelSamples[i];
        if (cnt < minSamples)
            continue;
        const Vec3 sum = m_accum[i];
        const float meanLum = (sum.x * 0.2126f + sum.y * 0.7152f + sum.z * 0.0722f) / cnt;
        // A pixel that has seen no light at all has "zero variance" only because it has not
        // found the light yet (rare-event paths); give it more samples before believing that.
        if (maxComponent(sum) <= 0.0f && cnt < minSamples * 4)
            continue;
        const float var = std::max(0.0f, m_accumLumSq[i] / cnt - meanLum * meanLum);
        const float stdErr = std::sqrt(var / static_cast<float>(cnt - 1));
        m_scratchError[i] = stdErr / std::max(meanLum, 0.05f);
    }
    // A pixel only retires if its whole 3x3 neighbourhood is also converged: an unlucky pixel
    // with a measured variance of zero next to noisy ones is not trusted.
    for (int y = 0; y < m_height; ++y)
        for (int x = 0; x < m_width; ++x) {
            const size_t i = static_cast<size_t>(y) * m_width + x;
            if (m_retired[i])
                continue;
            float worst = 0.0f;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= m_width || yy >= m_height)
                        continue;
                    worst = std::max(worst, m_scratchError[static_cast<size_t>(yy) * m_width + xx]);
                }
            if (worst < m_active.adaptiveThreshold)
                m_retired[i] = 1;
        }
}

bool Renderer::step() {
    bool republish = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_active.sampleLimit = m_pending.sampleLimit;
        // Display-only settings take effect immediately, without restarting accumulation.
        m_active.denoise = m_pending.denoise;
        m_active.denoiseParams = m_pending.denoiseParams;
        m_active.post = m_pending.post;
        republish = m_republish;
        m_republish = false;
        if (m_dirty) {
            m_active = m_pending;
            m_dirty = false;
            std::fill(m_accum.begin(), m_accum.end(), Vec3{});
            std::fill(m_accumLumSq.begin(), m_accumLumSq.end(), 0.0f);
            std::fill(m_pixelSamples.begin(), m_pixelSamples.end(), 0u);
            std::fill(m_retired.begin(), m_retired.end(), uint8_t{0});
            std::fill(m_guideAccum.albedo.begin(), m_guideAccum.albedo.end(), Vec3{});
            std::fill(m_guideAccum.normal.begin(), m_guideAccum.normal.end(), Vec3{});
            std::fill(m_guideAccum.depth.begin(), m_guideAccum.depth.end(), 0.0f);
            m_samples = 0;
            ++m_generation;
            m_stats = RenderStats{};
            m_noiseHistory.clear();
            m_noiseStride = 1;
        }
    }
    if (!m_active.scene)
        return false;
    if (m_active.sampleLimit != 0 && m_samples >= m_active.sampleLimit) {
        if (republish && m_samples > 0)
            publish();
        return false;
    }

    const auto passStart = std::chrono::steady_clock::now();
    std::atomic<int> nextRow{0};
    std::atomic<uint32_t> rendered{0};
    const int workers = std::min(m_threads, m_height);
    std::vector<std::thread> pool;
    for (int i = 1; i < workers; ++i)
        pool.emplace_back([&] {
            renderRows(*m_active.scene, m_active.camera, m_active.maxDepth, m_active.directLighting,
                       nextRow, rendered);
        });
    renderRows(*m_active.scene, m_active.camera, m_active.maxDepth, m_active.directLighting,
               nextRow, rendered);
    for (auto& t : pool)
        t.join();

    m_lastPassSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - passStart).count();
    m_lastPassPaths = rendered.load();
    if (m_active.adaptive && rendered.load() == 0) { // every pixel has converged: nothing to do
        if (republish && m_samples > 0)
            publish();
        return false;
    }
    if (m_active.adaptive)
        retireConvergedPixels();
    ++m_samples;
    publish();
    return true;
}

void Renderer::publish() {
    const size_t n = m_accum.size();
    m_scratchMean.resize(n);
    for (size_t i = 0; i < n; ++i) // retired pixels have fewer samples than the rest
        m_scratchMean[i] =
            m_accum[i] * (1.0f / static_cast<float>(std::max(1u, m_pixelSamples[i])));

    const std::vector<Vec3>* shown = &m_scratchMean;
    if (m_active.denoise) {
        GuideBuffers g;
        g.albedo.resize(n);
        g.normal.resize(n);
        g.depth.resize(n);
        g.variance.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const uint32_t cnt = std::max(1u, m_pixelSamples[i]);
            const float inv = 1.0f / static_cast<float>(cnt);
            g.albedo[i] = m_guideAccum.albedo[i] * inv;
            g.depth[i] = m_guideAccum.depth[i] * inv;
            const Vec3 m = m_scratchMean[i];
            const float meanLum = 0.2126f * m.x + 0.7152f * m.y + 0.0722f * m.z;
            // Var(mean) = sample variance / N; needs at least two samples to mean anything.
            g.variance[i] = cnt > 1 ? std::max(0.0f, m_accumLumSq[i] * inv - meanLum * meanLum) /
                                          static_cast<float>(cnt - 1)
                                    : 1e4f;
            // Averaged normals shrink where samples disagree; a mostly-mirror pixel (or edge mix)
            // ends up short and is left unfiltered.
            const Vec3 nm = m_guideAccum.normal[i] * inv;
            const float len = length(nm);
            g.normal[i] = len < 0.5f ? Vec3{0, 0, 0} : nm / len;
        }
        denoise(m_scratchMean, g, m_width, m_height, m_samples, m_active.denoiseParams,
                m_scratchOut);
        shown = &m_scratchOut;
    }

    // Noise: mean relative standard error of luminance over the whole image.
    double noiseSum = 0;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t cnt = m_pixelSamples[i];
        if (cnt < 2)
            continue;
        const Vec3 sum = m_accum[i];
        const float meanLum = (sum.x * 0.2126f + sum.y * 0.7152f + sum.z * 0.0722f) / cnt;
        const float var = std::max(0.0f, m_accumLumSq[i] / cnt - meanLum * meanLum);
        noiseSum +=
            std::min(1.0f, std::sqrt(var / static_cast<float>(cnt - 1)) / std::max(meanLum, 0.05f));
    }
    const float noise = static_cast<float>(noiseSum / static_cast<double>(std::max<size_t>(1, n)));

    m_scratchShown = *shown;
    applyPost(m_scratchShown, m_width, m_height, m_active.post);

    std::lock_guard<std::mutex> lock(m_mutex);
    m_stats.samples = m_samples;
    m_stats.renderSeconds += m_lastPassSeconds;
    m_stats.lastPassMs = m_lastPassSeconds * 1000.0;
    m_stats.totalPaths += m_lastPassPaths;
    m_stats.pathsPerSecond = m_lastPassSeconds > 0 ? m_lastPassPaths / m_lastPassSeconds : 0.0;
    m_stats.noise = noise;
    if (m_samples % m_noiseStride == 0) {
        m_noiseHistory.push_back(noise);
        if (m_noiseHistory.size() > kMaxNoiseHistory) { // keep every other entry, double the stride
            for (size_t i = 0; i < m_noiseHistory.size() / 2; ++i)
                m_noiseHistory[i] = m_noiseHistory[i * 2 + 1];
            m_noiseHistory.resize(m_noiseHistory.size() / 2);
            m_noiseStride *= 2;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        const Vec3 c = m_scratchShown[i];
        for (int ch = 0; ch < 3; ++ch) {
            const float v = std::min(1.0f, std::max(0.0f, c[ch]));
            m_frame[i * 4 + ch] = static_cast<uint8_t>(std::pow(v, 1.0f / 2.2f) * 255.0f + 0.5f);
        }
        m_frame[i * 4 + 3] = 255;
    }
    m_publishedCounts = m_pixelSamples;
    size_t retired = 0;
    for (uint8_t r : m_retired)
        retired += r;
    m_convergedFraction = static_cast<float>(retired) / static_cast<float>(std::max<size_t>(1, n));
    m_publishedSamples = m_samples;
    m_publishedGeneration = m_generation;
}

uint32_t Renderer::copyFrame(std::vector<uint8_t>& rgba) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    rgba = m_frame;
    return m_publishedSamples.load();
}

void Renderer::start() {
    if (m_running.exchange(true))
        return;
    m_thread = std::thread([this] {
        while (m_running) {
            if (!step())
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
}

void Renderer::stop() {
    m_running = false;
    if (m_thread.joinable())
        m_thread.join();
}

} // namespace rt
