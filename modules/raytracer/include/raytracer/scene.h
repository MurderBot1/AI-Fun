#pragma once

#include "raytracer/math.h"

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

    // Must be called after the last add*() and before intersect().
    void build();

    bool intersect(const Ray& ray, float tMin, float tMax, Hit& hit) const;
    // Brute-force reference used by the tests.
    bool intersectBruteForce(const Ray& ray, float tMin, float tMax, Hit& hit) const;

    // Emissive spheres and triangles, collected by build(). Used for next-event estimation.
    size_t lightCount() const { return m_lights.size(); }
    // Picks a light uniformly and samples a direction towards it. False if there are no lights or
    // the point cannot see any part of the chosen one.
    bool sampleLight(const Vec3& from, Rng& rng, LightSample& out) const;
    // Solid-angle density sampleLight() would have used to produce the hit on `light`
    // (including the selection probability). Used to weight BSDF-sampled hits (MIS).
    float lightPdf(const Vec3& from, const Vec3& hitPoint, const Vec3& hitNormal, int light) const;

    const Material& material(int index) const { return m_materials[index]; }
    size_t primitiveCount() const { return m_spheres.size() + m_triangles.size(); }

    Vec3 skyTop{0.45f, 0.65f, 1.0f};
    Vec3 skyBottom{1.0f, 1.0f, 1.0f};
    float skyIntensity = 1.0f;

    Vec3 sky(const Vec3& dir) const;

  private:
    struct Node {
        Vec3 bmin, bmax;
        uint32_t left = 0;  // inner: index of left child (right = left + 1); leaf: first primitive
        uint32_t count = 0; // 0 for inner nodes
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
    void buildNode(uint32_t nodeIndex, uint32_t begin, uint32_t end);

    struct Light {
        bool isSphere = true;
        uint32_t index = 0; // sphere or triangle index
    };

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
