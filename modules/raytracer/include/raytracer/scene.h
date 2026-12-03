#pragma once

#include "raytracer/hdri.h"
#include "raytracer/math.h"

#include <memory>
#include <string>
#include <vector>

namespace rt {

enum class TextureType { Checker, Noise, Marble, Image };

// Colour patterns multiplied into a material's albedo. Checker/Noise/Marble are "solid" textures
// evaluated at the world-space hit point; Image uses the hit's (u, v).
struct Texture {
    TextureType type = TextureType::Checker;
    Vec3 colorA{1, 1, 1}; // checker "white" square / noise low end
    Vec3 colorB{0, 0, 0}; // checker "black" square / noise high end
    float scale = 1.0f;   // pattern frequency (features per world unit; Image: tile repeats)
    // Image data: tightly packed 8-bit RGB, width*height*3 bytes.
    int width = 0, height = 0;
    std::vector<uint8_t> rgb;

    static Texture image(int w, int h, std::vector<uint8_t> rgb, float repeat = 1.0f);
    Vec3 sample(const Vec3& point, float u, float v) const;
};

enum class MaterialType { Lambertian, Metal, Dielectric, Emissive };

struct Material {
    MaterialType type = MaterialType::Lambertian;
    Vec3 albedo{0.8f, 0.8f, 0.8f};
    float roughness = 0.0f; // metal fuzz
    float ior = 1.5f;       // dielectric index of refraction
    Vec3 emission{0, 0, 0}; // emissive radiance
    int texture = -1;       // index from Scene::addTexture(); -1 = flat albedo
};

struct Sphere {
    Vec3 center;
    float radius = 1.0f;
    int material = 0;
};

struct Triangle {
    Vec3 v0, v1, v2;
    int material = 0;
};

struct Hit {
    float t = 0;
    Vec3 point;
    float u = 0, v = 0; // surface parameters in [0,1] (spheres: longitude/latitude; triangles:
                        // planar projection along the dominant normal axis)
    Vec3 normal;        // always faces against the incoming ray
    bool frontFace = true;
    int material = 0;
    int light = -1; // index into the scene's light list if the surface is an emitter, else -1
};

// A point sampled on a light, as seen from a shading point.
struct LightSample {
    Vec3 direction;     // unit vector from the shading point towards the light
    float distance = 0; // distance to the sampled point (1e30 = "until it escapes")
    float pdf = 0;      // solid-angle density, already including the light-selection probability
    Vec3 radiance;      // emitted radiance
    int light = -1;
    bool environment = false; // sun or HDRI: the shadow ray must escape the scene entirely
};

// A homogeneous participating medium (fog / haze / smoke) filling an axis-aligned box. Light is
// scattered with a Henyey-Greenstein phase function; the box makes it possible to see the sky and
// sun beyond the fog (an infinite medium would extinguish everything). Disabled when sigmaT is 0.
struct Medium {
    Vec3 boxMin{-20, 0, -20}, boxMax{20, 6, 20};
    float sigmaT = 0.0f;     // extinction coefficient (per unit length)
    Vec3 albedo{1, 1, 1};    // fraction of extinguished light that is scattered (rest is absorbed)
    float anisotropy = 0.0f; // Henyey-Greenstein g in (-1, 1): >0 forward, <0 backward scattering

    bool enabled() const {
        return sigmaT > 0.0f && boxMax.x > boxMin.x && boxMax.y > boxMin.y && boxMax.z > boxMin.z;
    }
    // Part of the ray (within [tMin, tMax]) that lies inside the box.
    bool overlap(const Ray& ray, float tMin, float tMax, float& t0, float& t1) const;
    // Fraction of light surviving `distance` along the ray: exp(-sigmaT * length inside the box).
    float transmittance(const Ray& ray, float distance) const;
};

class Scene {
  public:
    int addMaterial(const Material& m);
    int addTexture(const Texture& t);
    // Albedo of the hit surface: the material colour times its texture (if any).
    Vec3 albedoAt(const Hit& hit) const;
    void addSphere(const Sphere& s);
    void addTriangle(const Triangle& t);
    // Two triangles; corners given in order around the quad.
    void addQuad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, int material);

    // Axis-aligned box from `min` to `max`, rotated by `yawDegrees` around its own vertical axis.
    // Built from 12 triangles with outward-facing normals.
    void addBox(Vec3 min, Vec3 max, int material, float yawDegrees = 0.0f);
    // Large flat square centred on `point`, facing along `normal` (a "plane" for floors and walls).
    void addPlane(Vec3 point, Vec3 normal, int material, float halfSize = 1000.0f);

    // Must be called after the last add*() and before intersect(). Builds a binned-SAH BVH.
    void build();
    // Flattened BVH for GPU upload: 8 words per node [min.xyz (float bits), left, max.xyz (float
    // bits), count | axis << 28] and the primitive reference list (top bit set = triangle).
    void exportBvh(std::vector<uint32_t>& nodeWords, std::vector<uint32_t>& primRefs) const;
    // BVH statistics (for tests and the benchmark).
    size_t bvhNodeCount() const { return m_nodes.size(); }
    int bvhDepth() const;

    bool intersect(const Ray& ray, float tMin, float tMax, Hit& hit) const;
    // Brute-force reference used by the tests.
    bool intersectBruteForce(const Ray& ray, float tMin, float tMax, Hit& hit) const;

    // Emissive spheres and triangles, collected by build(). Used for next-event estimation.
    // Includes the sun and the HDRI when they are set.
    size_t lightCount() const { return m_lights.size() + environmentLights(); }
    // Picks a light uniformly and samples a direction towards it. False if there are no lights or
    // the point cannot see any part of the chosen one.
    bool sampleLight(const Vec3& from, Rng& rng, LightSample& out) const;
    // Solid-angle density sampleLight() would have used to produce the hit on `light`
    // (including the selection probability). Used to weight BSDF-sampled hits (MIS).
    float lightPdf(const Vec3& from, const Vec3& hitPoint, const Vec3& hitNormal, int light) const;

    // Read access to what was added (for serialisation and tools).
    const std::vector<Material>& materials() const { return m_materials; }
    const std::vector<Texture>& textures() const { return m_textures; }
    const std::vector<Sphere>& spheres() const { return m_spheres; }
    // Mutable access for editors; call build() on the scene afterwards (and never while rendering).
    std::vector<Material>& editMaterials() { return m_materials; }
    std::vector<Sphere>& editSpheres() { return m_spheres; }
    const std::vector<Triangle>& triangles() const { return m_triangles; }

    // Where the HDRI came from (informational: saved scene files reload it from this path).
    std::string hdriPath;

    const Material& material(int index) const { return m_materials[index]; }
    size_t primitiveCount() const { return m_spheres.size() + m_triangles.size(); }

    Medium medium;

    Vec3 skyTop{0.45f, 0.65f, 1.0f};
    Vec3 skyBottom{1.0f, 1.0f, 1.0f};
    float skyIntensity = 1.0f;

    // A distant disc light (e.g. the sun). Disabled while radiance is black or the radius is 0.
    struct Sun {
        Vec3 direction{0.4f, 0.8f, 0.3f}; // points from the scene towards the sun
        Vec3 radiance{0, 0, 0};
        float angularRadius = 0.0f; // radians (the real sun is ~0.0047)
    } sun;
    bool sunEnabled() const {
        return maxComponent(sun.radiance) > 0.0f && sun.angularRadius > 0.0f;
    }

    // Replaces the gradient sky with an importance-sampled environment map.
    void setHdri(std::shared_ptr<const Hdri> hdri) { m_hdri = std::move(hdri); }
    const Hdri* hdri() const { return m_hdri && m_hdri->valid() ? m_hdri.get() : nullptr; }

    // Background radiance seen along `dir` (gradient, sun disc and HDRI).
    Vec3 sky(const Vec3& dir) const { return environmentRadiance(dir, 0.0f); }
    // Same, but the sun and HDRI parts are MIS-weighted against a BSDF sample that had solid-angle
    // density `bsdfPdf` (the gradient is never light-sampled, so it counts fully). 0 = no MIS.
    Vec3 environmentRadiance(const Vec3& dir, float bsdfPdf) const;

  private:
    struct Node {
        Vec3 bmin, bmax;
        uint32_t left = 0;  // inner: index of left child (right = left + 1); leaf: first primitive
        uint32_t count = 0; // 0 for inner nodes
        uint32_t axis = 0;  // inner: axis the children were split on (for front-to-back order)
    };
    struct Bounds {
        Vec3 min{1e30f, 1e30f, 1e30f};
        Vec3 max{-1e30f, -1e30f, -1e30f};
        void grow(const Vec3& p);
        void grow(const Bounds& b);
    };

    // Primitive reference: top bit set = triangle, otherwise sphere.
    static constexpr uint32_t kTriangleBit = 0x80000000u;

    Bounds primBounds(uint32_t ref) const;
    bool intersectPrim(uint32_t ref, const Ray& ray, float tMin, float tMax, Hit& hit) const;
    struct BuildPrim {
        uint32_t ref;
        Bounds bounds;
        Vec3 centroid;
    };
    void buildNode(uint32_t nodeIndex, uint32_t begin, uint32_t end, int depth,
                   std::vector<BuildPrim>& prims);

    struct Light {
        bool isSphere = true;
        uint32_t index = 0; // sphere or triangle index
    };

    size_t environmentLights() const { return (sunEnabled() ? 1 : 0) + (hdri() ? 1 : 0); }

    std::shared_ptr<const Hdri> m_hdri;
    std::vector<Light> m_lights;
    std::vector<int> m_sphereLight, m_triangleLight; // light index per primitive, or -1
    std::vector<Material> m_materials;
    std::vector<Texture> m_textures;
    std::vector<Sphere> m_spheres;
    std::vector<Triangle> m_triangles;
    std::vector<uint32_t> m_prims;
    std::vector<Node> m_nodes;
};

} // namespace rt
