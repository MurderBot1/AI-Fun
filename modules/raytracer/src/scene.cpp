#include "raytracer/scene.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace rt {

int Scene::addMaterial(const Material& m) {
    m_materials.push_back(m);
    return static_cast<int>(m_materials.size()) - 1;
}

int Scene::addTexture(const Texture& t) {
    m_textures.push_back(t);
    return static_cast<int>(m_textures.size()) - 1;
}

Vec3 Scene::albedoAt(const Hit& hit) const {
    const Material& m = m_materials[hit.material];
    if (m.texture < 0 || m.texture >= static_cast<int>(m_textures.size()))
        return m.albedo;
    return m.albedo * m_textures[m.texture].sample(hit.point, hit.u, hit.v);
}

namespace {
float hash3(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                 static_cast<uint32_t>(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0xFFFFFF) * (1.0f / 16777215.0f);
}

float smooth(float t) {
    return t * t * (3.0f - 2.0f * t);
}

// Trilinearly interpolated lattice noise in [0, 1].
float valueNoise(const Vec3& p) {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const int x = static_cast<int>(fx), y = static_cast<int>(fy), z = static_cast<int>(fz);
    const float tx = smooth(p.x - fx), ty = smooth(p.y - fy), tz = smooth(p.z - fz);
    float c[2][2][2];
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j)
            for (int k = 0; k < 2; ++k)
                c[i][j][k] = hash3(x + i, y + j, z + k);
    auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    return mix(mix(mix(c[0][0][0], c[1][0][0], tx), mix(c[0][1][0], c[1][1][0], tx), ty),
               mix(mix(c[0][0][1], c[1][0][1], tx), mix(c[0][1][1], c[1][1][1], tx), ty), tz);
}

float fbm(Vec3 p) {
    float sum = 0, amp = 0.5f;
    for (int o = 0; o < 4; ++o) {
        sum += amp * valueNoise(p);
        p = p * 2.0f;
        amp *= 0.5f;
    }
    return sum / 0.9375f; // normalise: 0.5 + 0.25 + 0.125 + 0.0625
}
} // namespace

Texture Texture::image(int w, int h, std::vector<uint8_t> rgb, float repeat) {
    Texture t;
    t.type = TextureType::Image;
    t.width = w;
    t.height = h;
    t.rgb = std::move(rgb);
    t.scale = repeat;
    return t;
}

Vec3 Texture::sample(const Vec3& p, float u, float v) const {
    switch (type) {
    case TextureType::Checker: {
        const int i = static_cast<int>(std::floor(p.x * scale)) +
                      static_cast<int>(std::floor(p.y * scale)) +
                      static_cast<int>(std::floor(p.z * scale));
        return (i & 1) ? colorB : colorA;
    }
    case TextureType::Noise:
        return lerp(colorA, colorB, std::min(1.0f, std::max(0.0f, fbm(p * scale))));
    case TextureType::Marble: {
        const float t = 0.5f + 0.5f * std::sin(p.x * scale + 6.0f * fbm(p * scale * 0.5f));
        return lerp(colorA, colorB, t);
    }
    case TextureType::Image: {
        if (width <= 0 || height <= 0 ||
            rgb.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 3)
            return colorA;
        float fu = u * scale, fv = v * scale;
        fu -= std::floor(fu);
        fv -= std::floor(fv);
        // v = 0 is the bottom of the image, but image row 0 is the top.
        const int x = std::min(width - 1, static_cast<int>(fu * width));
        const int y = std::min(height - 1, static_cast<int>((1.0f - fv) * height));
        const uint8_t* px = &rgb[(static_cast<size_t>(y) * width + x) * 3];
        const float k = 1.0f / 255.0f;
        return {px[0] * k, px[1] * k, px[2] * k};
    }
    }
    return colorA;
}

void Scene::addSphere(const Sphere& s) {
    m_spheres.push_back(s);
}

void Scene::addTriangle(const Triangle& t) {
    m_triangles.push_back(t);
}

void Scene::addQuad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, int material) {
    addTriangle({a, b, c, material});
    addTriangle({a, c, d, material});
}

void Scene::addBox(Vec3 min, Vec3 max, int material, float yawDegrees) {
    const Vec3 c = (min + max) * 0.5f;
    const float rad = yawDegrees * 3.14159265358979f / 180.0f;
    const float cs = std::cos(rad), sn = std::sin(rad);
    auto corner = [&](int i) {
        const Vec3 p{(i & 1 ? max.x : min.x) - c.x, (i & 2 ? max.y : min.y) - c.y,
                     (i & 4 ? max.z : min.z) - c.z};
        return Vec3{c.x + p.x * cs + p.z * sn, c.y + p.y, c.z - p.x * sn + p.z * cs};
    };
    // Corner index bits: x=1, y=2, z=4. Each face is listed clockwise from outside and flipped when
    // added.
    static const int faces[6][4] = {{0, 2, 6, 4},  // -x
                                    {1, 5, 7, 3},  // +x
                                    {0, 4, 5, 1},  // -y
                                    {2, 3, 7, 6},  // +y
                                    {0, 1, 3, 2},  // -z
                                    {4, 6, 7, 5}}; // +z
    for (const auto& f : faces)
        addQuad(corner(f[0]), corner(f[3]), corner(f[2]), corner(f[1]), material);
}

void Scene::addPlane(Vec3 point, Vec3 normal, int material, float halfSize) {
    const Vec3 n = normalize(normal);
    const Vec3 a = std::fabs(n.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 u = normalize(cross(a, n)) * halfSize;
    const Vec3 v = cross(n, normalize(u)) * halfSize;
    // (u, v, n) is right-handed, so this winding faces along +n.
    addQuad(point - u - v, point + u - v, point + u + v, point - u + v, material);
}

namespace {
constexpr float kPiS = 3.14159265358979f;

// Power-heuristic weight of the BSDF strategy against a light strategy (1 when no MIS applies).
float bsdfWeight(float bsdfPdf, float lightPdf) {
    if (bsdfPdf <= 0.0f)
        return 1.0f;
    const float b2 = bsdfPdf * bsdfPdf;
    return b2 / (b2 + lightPdf * lightPdf);
}
} // namespace

bool Medium::overlap(const Ray& ray, float tMin, float tMax, float& t0, float& t1) const {
    t0 = tMin;
    t1 = tMax;
    for (int a = 0; a < 3; ++a) {
        const float o = ray.origin[a], d = ray.direction[a];
        if (std::fabs(d) < 1e-12f) {
            if (o < boxMin[a] || o > boxMax[a])
                return false;
            continue;
        }
        float near = (boxMin[a] - o) / d, far = (boxMax[a] - o) / d;
        if (near > far)
            std::swap(near, far);
        t0 = near > t0 ? near : t0;
        t1 = far < t1 ? far : t1;
        if (t1 <= t0)
            return false;
    }
    return true;
}

float Medium::transmittance(const Ray& ray, float distance) const {
    float t0, t1;
    if (!enabled() || !overlap(ray, 0.0f, distance, t0, t1))
        return 1.0f;
    return std::exp(-sigmaT * (t1 - t0));
}

Vec3 Scene::environmentRadiance(const Vec3& dir, float bsdfPdf) const {
    Vec3 out{0, 0, 0};
    const float pick = lightCount() > 0 ? 1.0f / static_cast<float>(lightCount()) : 0.0f;
    if (const Hdri* h = hdri()) {
        const Vec3 r = h->radiance(dir) * skyIntensity;
        out += r * bsdfWeight(bsdfPdf, pick * h->pdf(dir));
    } else {
        const float t = 0.5f * (dir.y + 1.0f);
        out += lerp(skyBottom, skyTop, t) * skyIntensity;
    }
    if (sunEnabled()) {
        const float cosMax = std::cos(sun.angularRadius);
        if (dot(dir, normalize(sun.direction)) >= cosMax) {
            const float pdf = pick / (2.0f * kPiS * (1.0f - cosMax));
            out += sun.radiance * bsdfWeight(bsdfPdf, pdf);
        }
    }
    return out;
}

void Scene::Bounds::grow(const Vec3& p) {
    min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
    max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
}

void Scene::Bounds::grow(const Bounds& b) {
    grow(b.min);
    grow(b.max);
}

Scene::Bounds Scene::primBounds(uint32_t ref) const {
    Bounds b;
    if (ref & kTriangleBit) {
        const Triangle& t = m_triangles[ref & ~kTriangleBit];
        b.grow(t.v0);
        b.grow(t.v1);
        b.grow(t.v2);
    } else {
        const Sphere& s = m_spheres[ref];
        const Vec3 r{s.radius, s.radius, s.radius};
        b.grow(s.center - r);
        b.grow(s.center + r);
    }
    return b;
}

void Scene::build() {
    m_prims.clear();
    m_nodes.clear();
    m_lights.clear();
    m_sphereLight.assign(m_spheres.size(), -1);
    m_triangleLight.assign(m_triangles.size(), -1);
    auto emits = [&](int mat) {
        const Material& m = m_materials[mat];
        return m.type == MaterialType::Emissive && maxComponent(m.emission) > 0.0f;
    };
    for (uint32_t i = 0; i < m_spheres.size(); ++i)
        if (emits(m_spheres[i].material) && m_spheres[i].radius > 0.0f) {
            m_sphereLight[i] = static_cast<int>(m_lights.size());
            m_lights.push_back({true, i});
        }
    for (uint32_t i = 0; i < m_triangles.size(); ++i) {
        const Triangle& t = m_triangles[i];
        if (emits(t.material) && length(cross(t.v1 - t.v0, t.v2 - t.v0)) > 0.0f) {
            m_triangleLight[i] = static_cast<int>(m_lights.size());
            m_lights.push_back({false, i});
        }
    }
    for (uint32_t i = 0; i < m_spheres.size(); ++i)
        m_prims.push_back(i);
    for (uint32_t i = 0; i < m_triangles.size(); ++i)
        m_prims.push_back(i | kTriangleBit);
    if (m_prims.empty())
        return;

    std::vector<BuildPrim> prims(m_prims.size());
    for (size_t i = 0; i < prims.size(); ++i) {
        prims[i].ref = m_prims[i];
        prims[i].bounds = primBounds(m_prims[i]);
        prims[i].centroid = (prims[i].bounds.min + prims[i].bounds.max) * 0.5f;
    }
    m_nodes.reserve(m_prims.size() * 2);
    m_nodes.emplace_back();
    buildNode(0, 0, static_cast<uint32_t>(prims.size()), 0, prims);
    for (size_t i = 0; i < prims.size(); ++i) // leaves index into the final, reordered list
        m_prims[i] = prims[i].ref;
}

namespace {
float surfaceArea(const Vec3& mn, const Vec3& mx) {
    const Vec3 d = mx - mn;
    return d.x < 0 ? 0.0f : 2.0f * (d.x * d.y + d.y * d.z + d.z * d.x);
}
constexpr int kMaxLeaf = 4;
constexpr int kMaxBuildDepth = 48; // traversal stack holds 64 entries; deeper nodes split by median
constexpr int kBins = 16;
} // namespace

// Fills m_nodes[nodeIndex] for prims[begin, end), splitting recursively with a binned surface area
// heuristic: pick the split that minimises expected traversal + intersection cost.
void Scene::buildNode(uint32_t nodeIndex, uint32_t begin, uint32_t end, int depth,
                      std::vector<BuildPrim>& prims) {
    Bounds bounds, centroids;
    for (uint32_t i = begin; i < end; ++i) {
        bounds.grow(prims[i].bounds);
        centroids.grow(prims[i].centroid);
    }
    m_nodes[nodeIndex].bmin = bounds.min;
    m_nodes[nodeIndex].bmax = bounds.max;

    const uint32_t n = end - begin;
    const Vec3 extent = centroids.max - centroids.min;
    const int axis =
        extent.x > extent.y ? (extent.x > extent.z ? 0 : 2) : (extent.y > extent.z ? 1 : 2);

    auto makeLeaf = [&] {
        m_nodes[nodeIndex].left = begin;
        m_nodes[nodeIndex].count = n;
    };
    // All centroids coincide: no spatial split can separate them.
    if (n <= 1 || extent[axis] <= 0.0f) {
        if (n <= static_cast<uint32_t>(kMaxLeaf) * 4 || depth >= kMaxBuildDepth) {
            makeLeaf();
            return;
        }
    }

    uint32_t mid = begin + n / 2;
    bool splitDone = false;
    if (extent[axis] > 0.0f && depth < kMaxBuildDepth) {
        struct Bin {
            Bounds bounds;
            uint32_t count = 0;
        } bins[kBins];
        const float lo = centroids.min[axis], scale = kBins / extent[axis];
        auto binOf = [&](const BuildPrim& p) {
            return std::min(kBins - 1, static_cast<int>((p.centroid[axis] - lo) * scale));
        };
        for (uint32_t i = begin; i < end; ++i) {
            Bin& b = bins[binOf(prims[i])];
            ++b.count;
            b.bounds.grow(prims[i].bounds);
        }
        // Sweep from the right to get the area/count of everything past each split plane.
        float rightArea[kBins - 1];
        uint32_t rightCount[kBins - 1];
        Bounds acc;
        uint32_t cnt = 0;
        for (int i = kBins - 1; i > 0; --i) {
            acc.grow(bins[i].bounds);
            cnt += bins[i].count;
            rightArea[i - 1] = surfaceArea(acc.min, acc.max);
            rightCount[i - 1] = cnt;
        }
        float bestCost = 1e30f;
        int bestSplit = -1;
        acc = Bounds{};
        cnt = 0;
        for (int i = 0; i < kBins - 1; ++i) {
            acc.grow(bins[i].bounds);
            cnt += bins[i].count;
            if (cnt == 0 || rightCount[i] == 0)
                continue;
            const float cost = surfaceArea(acc.min, acc.max) * cnt + rightArea[i] * rightCount[i];
            if (cost < bestCost) {
                bestCost = cost;
                bestSplit = i;
            }
        }
        if (bestSplit >= 0) {
            const float nodeArea = std::max(surfaceArea(bounds.min, bounds.max), 1e-20f);
            const float splitCost = 1.0f + bestCost / nodeArea; // 1 = relative traversal cost
            if (n <= static_cast<uint32_t>(kMaxLeaf) && splitCost >= static_cast<float>(n)) {
                makeLeaf(); // not worth splitting
                return;
            }
            const auto it =
                std::partition(prims.begin() + begin, prims.begin() + end,
                               [&](const BuildPrim& p) { return binOf(p) <= bestSplit; });
            mid = static_cast<uint32_t>(it - prims.begin());
            splitDone = mid > begin && mid < end;
        }
    }
    if (!splitDone) { // degenerate or too deep: median split along the widest axis
        mid = begin + n / 2;
        std::nth_element(prims.begin() + begin, prims.begin() + mid, prims.begin() + end,
                         [&](const BuildPrim& a, const BuildPrim& b) {
                             return a.centroid[axis] < b.centroid[axis];
                         });
    }

    const uint32_t first = static_cast<uint32_t>(m_nodes.size());
    m_nodes.emplace_back();
    m_nodes.emplace_back();
    m_nodes[nodeIndex].left = first;
    m_nodes[nodeIndex].count = 0;
    m_nodes[nodeIndex].axis = static_cast<uint32_t>(axis);
    buildNode(first, begin, mid, depth + 1, prims);
    buildNode(first + 1, mid, end, depth + 1, prims);
}

int Scene::bvhDepth() const {
    if (m_nodes.empty())
        return 0;
    int best = 0;
    std::vector<std::pair<uint32_t, int>> stack{{0, 1}};
    while (!stack.empty()) {
        const auto [idx, d] = stack.back();
        stack.pop_back();
        best = std::max(best, d);
        if (m_nodes[idx].count == 0) {
            stack.push_back({m_nodes[idx].left, d + 1});
            stack.push_back({m_nodes[idx].left + 1, d + 1});
        }
    }
    return best;
}

bool Scene::intersectPrim(uint32_t ref, const Ray& ray, float tMin, float tMax, Hit& hit) const {
    float t, hu, hv;
    Vec3 outward;
    int mat, light;
    if (ref & kTriangleBit) {
        // Moller-Trumbore.
        const Triangle& tri = m_triangles[ref & ~kTriangleBit];
        const Vec3 e1 = tri.v1 - tri.v0, e2 = tri.v2 - tri.v0;
        const Vec3 p = cross(ray.direction, e2);
        const float det = dot(e1, p);
        if (std::fabs(det) < 1e-9f)
            return false;
        const float inv = 1.0f / det;
        const Vec3 s = ray.origin - tri.v0;
        const float u = dot(s, p) * inv;
        if (u < 0.0f || u > 1.0f)
            return false;
        const Vec3 q = cross(s, e1);
        const float v = dot(ray.direction, q) * inv;
        if (v < 0.0f || u + v > 1.0f)
            return false;
        t = dot(e2, q) * inv;
        outward = normalize(cross(e1, e2));
        {
            // Planar projection along the dominant axis of the face normal.
            const Vec3 pt = ray.at(t);
            const float ax = std::fabs(outward.x), ay = std::fabs(outward.y),
                        az = std::fabs(outward.z);
            if (ay >= ax && ay >= az) {
                hu = pt.x;
                hv = pt.z;
            } else if (ax >= az) {
                hu = pt.z;
                hv = pt.y;
            } else {
                hu = pt.x;
                hv = pt.y;
            }
            hu -= std::floor(hu);
            hv -= std::floor(hv);
        }
        mat = tri.material;
        light = m_triangleLight.empty() ? -1 : m_triangleLight[ref & ~kTriangleBit];
    } else {
        const Sphere& sp = m_spheres[ref];
        const Vec3 oc = ray.origin - sp.center;
        const float b = dot(oc, ray.direction);
        // disc = r^2 - |oc - (oc.d)d|^2 (direction is unit length). The textbook b^2 - (|oc|^2 -
        // r^2) loses all precision when the origin is far from the sphere and reports phantom hits.
        const Vec3 perp = oc - ray.direction * b;
        const float disc = sp.radius * sp.radius - dot(perp, perp);
        if (disc < 0.0f)
            return false;
        const float sq = std::sqrt(disc);
        t = -b - sq;
        if (t < tMin || t > tMax)
            t = -b + sq;
        outward = (ray.at(t) - sp.center) / sp.radius;
        hu = 0.5f + std::atan2(outward.z, outward.x) * (0.5f * 0.31830988618f);
        hv = 0.5f + std::asin(std::max(-1.0f, std::min(1.0f, outward.y))) * 0.31830988618f;
        mat = sp.material;
        light = m_sphereLight.empty() ? -1 : m_sphereLight[ref];
    }
    if (t < tMin || t > tMax)
        return false;

    hit.t = t;
    hit.point = ray.at(t);
    hit.frontFace = dot(ray.direction, outward) < 0.0f;
    hit.normal = hit.frontFace ? outward : -outward;
    hit.material = mat;
    hit.light = light;
    hit.u = hu;
    hit.v = hv;
    return true;
}

namespace {
constexpr float kPi = 3.14159265358979f;

// Orthonormal basis around unit vector w.
void basis(const Vec3& w, Vec3& u, Vec3& v) {
    const Vec3 a = std::fabs(w.x) > 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    v = normalize(cross(w, a));
    u = cross(v, w);
}
} // namespace

bool Scene::sampleLight(const Vec3& from, Rng& rng, LightSample& out) const {
    const size_t total = lightCount();
    if (total == 0)
        return false;
    const float pick = 1.0f / static_cast<float>(total);
    const int idx =
        std::min(static_cast<int>(total) - 1, static_cast<int>(rng.nextFloat() * total));
    out.environment = false;

    if (idx >= static_cast<int>(m_lights.size())) { // sun or HDRI
        out.environment = true;
        out.light = -1;
        out.distance = 1e30f;
        const bool isSun = sunEnabled() && idx == static_cast<int>(m_lights.size());
        if (isSun) {
            const float cosMax = std::cos(sun.angularRadius);
            const float cosT = 1.0f - rng.nextFloat() * (1.0f - cosMax);
            const float sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
            const float phi = 2.0f * kPi * rng.nextFloat();
            Vec3 u, v;
            const Vec3 w = normalize(sun.direction);
            basis(w, u, v);
            out.direction =
                normalize(u * (sinT * std::cos(phi)) + v * (sinT * std::sin(phi)) + w * cosT);
            out.pdf = pick / (2.0f * kPi * (1.0f - cosMax));
            out.radiance = sun.radiance;
            return true;
        }
        Vec3 dir, rad;
        float pdf;
        if (!hdri()->sample(rng, dir, rad, pdf))
            return false;
        out.direction = dir;
        out.pdf = pick * pdf;
        out.radiance = rad * skyIntensity;
        return true;
    }
    const Light& l = m_lights[idx];

    if (l.isSphere) {
        const Sphere& s = m_spheres[l.index];
        const Vec3 toC = s.center - from;
        const float d2 = dot(toC, toC);
        if (d2 <= s.radius * s.radius * 1.0001f)
            return false; // inside the light: plain BSDF sampling handles it
        const float d = std::sqrt(d2);
        const float sin2 = s.radius * s.radius / d2;
        const float cosMax = std::sqrt(std::max(0.0f, 1.0f - sin2));
        // Uniformly sample the cone of directions subtended by the sphere.
        const float cosT = 1.0f - rng.nextFloat() * (1.0f - cosMax);
        const float sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
        const float phi = 2.0f * kPi * rng.nextFloat();
        Vec3 u, v;
        const Vec3 w = toC / d;
        basis(w, u, v);
        out.direction =
            normalize(u * (sinT * std::cos(phi)) + v * (sinT * std::sin(phi)) + w * cosT);
        out.distance = 1e30f;
        out.pdf = pick / (2.0f * kPi * (1.0f - cosMax));
        out.radiance = m_materials[s.material].emission;
    } else {
        const Triangle& t = m_triangles[l.index];
        float a = rng.nextFloat(), b = rng.nextFloat();
        if (a + b > 1.0f) {
            a = 1.0f - a;
            b = 1.0f - b;
        }
        const Vec3 q = t.v0 + (t.v1 - t.v0) * a + (t.v2 - t.v0) * b;
        const Vec3 n = cross(t.v1 - t.v0, t.v2 - t.v0);
        const float area = 0.5f * length(n);
        const Vec3 toQ = q - from;
        const float d2 = dot(toQ, toQ);
        if (d2 < 1e-8f)
            return false;
        const float d = std::sqrt(d2);
        out.direction = toQ / d;
        const float cosL = std::fabs(dot(normalize(n), out.direction));
        if (cosL < 1e-6f)
            return false;
        out.distance = d;
        out.pdf = pick * d2 / (cosL * area);
        out.radiance = m_materials[t.material].emission;
    }
    out.light = idx;
    return true;
}

float Scene::lightPdf(const Vec3& from, const Vec3& hitPoint, const Vec3& hitNormal,
                      int light) const {
    if (light < 0 || light >= static_cast<int>(m_lights.size()))
        return 0.0f;
    const float pick = 1.0f / static_cast<float>(lightCount());
    const Light& l = m_lights[light];
    if (l.isSphere) {
        const Sphere& s = m_spheres[l.index];
        const Vec3 toC = s.center - from;
        const float d2 = dot(toC, toC);
        const float sin2 = s.radius * s.radius / d2;
        if (sin2 >= 1.0f)
            return 0.0f;
        const float cosMax = std::sqrt(1.0f - sin2);
        return pick / (2.0f * kPi * (1.0f - cosMax));
    }
    const Triangle& t = m_triangles[l.index];
    const float area = 0.5f * length(cross(t.v1 - t.v0, t.v2 - t.v0));
    const Vec3 d = hitPoint - from;
    const float d2 = dot(d, d);
    const float cosL = std::fabs(dot(hitNormal, normalize(d)));
    if (cosL < 1e-6f || area <= 0.0f)
        return 0.0f;
    return pick * d2 / (cosL * area);
}

bool Scene::intersectBruteForce(const Ray& ray, float tMin, float tMax, Hit& hit) const {
    bool any = false;
    for (uint32_t i = 0; i < m_spheres.size(); ++i)
        if (intersectPrim(i, ray, tMin, tMax, hit)) {
            any = true;
            tMax = hit.t;
        }
    for (uint32_t i = 0; i < m_triangles.size(); ++i)
        if (intersectPrim(i | kTriangleBit, ray, tMin, tMax, hit)) {
            any = true;
            tMax = hit.t;
        }
    return any;
}

namespace {
// Slab test; returns true if the ray overlaps the box within [tMin, tMax].
bool hitBox(const Vec3& bmin, const Vec3& bmax, const Ray& ray, const Vec3& invDir, float tMin,
            float tMax) {
    for (int a = 0; a < 3; ++a) {
        float t0 = (bmin[a] - ray.origin[a]) * invDir[a];
        float t1 = (bmax[a] - ray.origin[a]) * invDir[a];
        if (t0 > t1)
            std::swap(t0, t1);
        tMin = t0 > tMin ? t0 : tMin;
        tMax = t1 < tMax ? t1 : tMax;
        if (tMax < tMin)
            return false;
    }
    return true;
}
} // namespace

void Scene::exportBvh(std::vector<uint32_t>& nodeWords, std::vector<uint32_t>& primRefs) const {
    auto bits = [](float f) {
        uint32_t u;
        std::memcpy(&u, &f, sizeof u);
        return u;
    };
    nodeWords.clear();
    nodeWords.reserve(m_nodes.size() * 8);
    for (const Node& n : m_nodes) {
        nodeWords.insert(nodeWords.end(),
                         {bits(n.bmin.x), bits(n.bmin.y), bits(n.bmin.z), n.left, bits(n.bmax.x),
                          bits(n.bmax.y), bits(n.bmax.z), n.count | (n.axis << 28)});
    }
    primRefs = m_prims;
}

bool Scene::intersect(const Ray& ray, float tMin, float tMax, Hit& hit) const {
    if (m_nodes.empty())
        return false;

    const Vec3 invDir{1.0f / ray.direction.x, 1.0f / ray.direction.y, 1.0f / ray.direction.z};
    uint32_t stack[128]; // build depth is capped at ~48 + log2(n) of median splits
    int sp = 0;
    stack[sp++] = 0;
    bool any = false;

    while (sp > 0) {
        const Node& node = m_nodes[stack[--sp]];
        if (!hitBox(node.bmin, node.bmax, ray, invDir, tMin, tMax))
            continue;
        if (node.count > 0) {
            for (uint32_t i = 0; i < node.count; ++i)
                if (intersectPrim(m_prims[node.left + i], ray, tMin, tMax, hit)) {
                    any = true;
                    tMax = hit.t;
                }
        } else {
            // Visit the child on the ray's side of the split first: a close hit shrinks tMax and
            // lets the far child be skipped by the box test.
            if (ray.direction[node.axis] >= 0.0f) {
                stack[sp++] = node.left + 1;
                stack[sp++] = node.left;
            } else {
                stack[sp++] = node.left;
                stack[sp++] = node.left + 1;
            }
        }
    }
    return any;
}

} // namespace rt
