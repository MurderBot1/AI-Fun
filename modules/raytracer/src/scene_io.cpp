#include "raytracer/scene_io.h"

#include "raytracer/json.h"

#include <cmath>
#include <fstream>
#include <sstream>

namespace rt {

namespace {
constexpr size_t kMaxTriangles = 5000000;
constexpr size_t kMaxSpheres = 1000000;
constexpr size_t kMaxMaterials = 100000;
constexpr size_t kMaxTextures = 1000;
constexpr int kMaxImageSide = 8192;

const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::vector<uint8_t>& d) {
    std::string out;
    out.reserve((d.size() + 2) / 3 * 4);
    for (size_t i = 0; i < d.size(); i += 3) {
        const uint32_t v = (uint32_t(d[i]) << 16) |
                           (i + 1 < d.size() ? uint32_t(d[i + 1]) << 8 : 0) |
                           (i + 2 < d.size() ? uint32_t(d[i + 2]) : 0);
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += i + 1 < d.size() ? kB64[(v >> 6) & 63] : '=';
        out += i + 2 < d.size() ? kB64[v & 63] : '=';
    }
    return out;
}

bool base64Decode(const std::string& s, std::vector<uint8_t>& out) {
    out.clear();
    if (s.size() % 4 != 0)
        return false;
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z')
            return c - 'A';
        if (c >= 'a' && c <= 'z')
            return c - 'a' + 26;
        if (c >= '0' && c <= '9')
            return c - '0' + 52;
        if (c == '+')
            return 62;
        if (c == '/')
            return 63;
        return -1;
    };
    for (size_t i = 0; i < s.size(); i += 4) {
        int v[4];
        int pad = 0;
        for (int k = 0; k < 4; ++k) {
            if (s[i + k] == '=') {
                if (i + 4 != s.size() || k < 2) // padding only at the very end
                    return false;
                v[k] = 0;
                ++pad;
            } else {
                if (pad || (v[k] = val(s[i + k])) < 0)
                    return false;
            }
        }
        const uint32_t n = (uint32_t(v[0]) << 18) | (uint32_t(v[1]) << 12) | (uint32_t(v[2]) << 6) |
                           uint32_t(v[3]);
        out.push_back(static_cast<uint8_t>(n >> 16));
        if (pad < 2)
            out.push_back(static_cast<uint8_t>(n >> 8));
        if (pad < 1)
            out.push_back(static_cast<uint8_t>(n));
    }
    return true;
}

Json vec(const Vec3& v) {
    Json a = Json::array();
    a.push(v.x);
    a.push(v.y);
    a.push(v.z);
    return a;
}

const char* materialName(MaterialType t) {
    switch (t) {
    case MaterialType::Lambertian:
        return "lambertian";
    case MaterialType::Metal:
        return "metal";
    case MaterialType::Dielectric:
        return "dielectric";
    case MaterialType::Emissive:
        return "emissive";
    }
    return "lambertian";
}

const char* textureName(TextureType t) {
    switch (t) {
    case TextureType::Checker:
        return "checker";
    case TextureType::Noise:
        return "noise";
    case TextureType::Marble:
        return "marble";
    case TextureType::Image:
        return "image";
    }
    return "checker";
}

// ---- loading helpers: each returns false and sets `err` with the JSON path on a problem ----
struct Reader {
    std::string err;

    bool fail(const std::string& path, const std::string& what) {
        if (err.empty())
            err = path + ": " + what;
        return false;
    }

    bool number(const Json& j, const std::string& path, float& out, float lo, float hi) {
        if (!j.isNumber())
            return fail(path, "expected a number");
        const double v = j.asNumber();
        if (!(v >= lo) || !(v <= hi))
            return fail(path,
                        "out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
        out = static_cast<float>(v);
        return true;
    }

    bool vec3(const Json& j, const std::string& path, Vec3& out, float lo = -1e9f,
              float hi = 1e9f) {
        if (!j.isArray() || j.size() != 3)
            return fail(path, "expected [x, y, z]");
        float c[3];
        for (int i = 0; i < 3; ++i)
            if (!number(j.at(i), path + "[" + std::to_string(i) + "]", c[i], lo, hi))
                return false;
        out = {c[0], c[1], c[2]};
        return true;
    }

    // Optional member: leaves `out` untouched if absent.
    bool optNumber(const Json& o, const char* key, const std::string& base, float& out, float lo,
                   float hi) {
        return !o.has(key) || number(o.get(key), base + "." + key, out, lo, hi);
    }
    bool optVec3(const Json& o, const char* key, const std::string& base, Vec3& out,
                 float lo = -1e9f, float hi = 1e9f) {
        return !o.has(key) || vec3(o.get(key), base + "." + key, out, lo, hi);
    }
};

bool parseMaterialType(const std::string& s, MaterialType& t) {
    if (s == "lambertian")
        t = MaterialType::Lambertian;
    else if (s == "metal")
        t = MaterialType::Metal;
    else if (s == "dielectric")
        t = MaterialType::Dielectric;
    else if (s == "emissive")
        t = MaterialType::Emissive;
    else
        return false;
    return true;
}

bool parseTextureType(const std::string& s, TextureType& t) {
    if (s == "checker")
        t = TextureType::Checker;
    else if (s == "noise")
        t = TextureType::Noise;
    else if (s == "marble")
        t = TextureType::Marble;
    else if (s == "image")
        t = TextureType::Image;
    else
        return false;
    return true;
}

std::string joinPath(const std::string& dir, const std::string& rel) {
    if (rel.empty() || rel[0] == '/' || rel[0] == '\\' || (rel.size() > 1 && rel[1] == ':') ||
        dir.empty())
        return rel;
    return dir + "/" + rel;
}
} // namespace

std::string sceneToJson(const Scene& scene, const Camera* camera) {
    Json root = Json::object();
    root.set("format", "aifun-scene");
    root.set("version", 1);

    Json sky = Json::object();
    sky.set("top", vec(scene.skyTop));
    sky.set("bottom", vec(scene.skyBottom));
    sky.set("intensity", scene.skyIntensity);
    root.set("sky", sky);

    if (scene.sunEnabled()) {
        Json sun = Json::object();
        sun.set("direction", vec(scene.sun.direction));
        sun.set("radiance", vec(scene.sun.radiance));
        sun.set("angularRadius", scene.sun.angularRadius);
        root.set("sun", sun);
    }
    if (scene.hdri() && !scene.hdriPath.empty()) {
        Json h = Json::object();
        h.set("path", scene.hdriPath);
        h.set("intensity", scene.hdri()->intensity);
        h.set("yaw", scene.hdri()->yaw);
        root.set("hdri", h);
    }

    Json textures = Json::array();
    for (const Texture& t : scene.textures()) {
        Json j = Json::object();
        j.set("type", textureName(t.type));
        j.set("colorA", vec(t.colorA));
        j.set("colorB", vec(t.colorB));
        j.set("scale", t.scale);
        if (t.type == TextureType::Image) {
            j.set("width", t.width);
            j.set("height", t.height);
            j.set("data", base64Encode(t.rgb));
        }
        textures.push(j);
    }
    root.set("textures", textures);

    Json materials = Json::array();
    for (const Material& m : scene.materials()) {
        Json j = Json::object();
        j.set("type", materialName(m.type));
        j.set("albedo", vec(m.albedo));
        j.set("roughness", m.roughness);
        j.set("ior", m.ior);
        j.set("emission", vec(m.emission));
        j.set("texture", m.texture);
        materials.push(j);
    }
    root.set("materials", materials);

    Json spheres = Json::array();
    for (const Sphere& s : scene.spheres()) {
        Json j = Json::object();
        j.set("center", vec(s.center));
        j.set("radius", s.radius);
        j.set("material", s.material);
        spheres.push(j);
    }
    root.set("spheres", spheres);

    // Triangles are the bulk of a file, so each is one flat row: 9 coordinates + material.
    Json tris = Json::array();
    for (const Triangle& t : scene.triangles()) {
        Json row = Json::array();
        for (const Vec3* v : {&t.v0, &t.v1, &t.v2}) {
            row.push(v->x);
            row.push(v->y);
            row.push(v->z);
        }
        row.push(t.material);
        tris.push(row);
    }
    root.set("triangles", tris);

    if (camera) {
        Json c = Json::object();
        c.set("position", vec(camera->position));
        c.set("target", vec(camera->target));
        c.set("fov", camera->verticalFovDegrees);
        c.set("aperture", camera->aperture);
        c.set("focus", camera->focusDistance);
        root.set("camera", c);
    }
    return root.dump(true);
}

bool saveSceneFile(const std::string& path, const Scene& scene, const Camera* camera) {
    std::ofstream f(path, std::ios::binary);
    if (!f)
        return false;
    f << sceneToJson(scene, camera) << '\n';
    return static_cast<bool>(f);
}

SceneLoadResult sceneFromJson(const std::string& text, const std::string& baseDir) {
    SceneLoadResult result;
    Json root;
    if (!Json::parse(text, root, result.error))
        return result;
    Reader r;
    auto bad = [&](const std::string& path, const std::string& what) {
        r.fail(path, what);
        result.error = r.err;
        return result;
    };

    if (!root.isObject() || root.get("format").asString() != "aifun-scene")
        return bad("$", "not an aifun-scene file");
    if (root.get("version").asNumber(-1) != 1)
        return bad("$.version", "unsupported version (this build reads version 1)");

    auto scene = std::make_shared<Scene>();

    if (root.has("sky")) {
        const Json& sky = root.get("sky");
        if (!sky.isObject())
            return bad("$.sky", "expected an object");
        if (!r.optVec3(sky, "top", "$.sky", scene->skyTop, 0, 1e6f) ||
            !r.optVec3(sky, "bottom", "$.sky", scene->skyBottom, 0, 1e6f) ||
            !r.optNumber(sky, "intensity", "$.sky", scene->skyIntensity, 0, 1e6f)) {
            result.error = r.err;
            return result;
        }
    }
    if (root.has("sun")) {
        const Json& sun = root.get("sun");
        if (!sun.isObject())
            return bad("$.sun", "expected an object");
        if (!r.optVec3(sun, "direction", "$.sun", scene->sun.direction) ||
            !r.optVec3(sun, "radiance", "$.sun", scene->sun.radiance, 0, 1e7f) ||
            !r.optNumber(sun, "angularRadius", "$.sun", scene->sun.angularRadius, 0, 1.5f)) {
            result.error = r.err;
            return result;
        }
        if (dot(scene->sun.direction, scene->sun.direction) < 1e-12f)
            return bad("$.sun.direction", "must not be the zero vector");
    }

    const Json& textures = root.get("textures");
    if (root.has("textures") && !textures.isArray())
        return bad("$.textures", "expected an array");
    if (textures.size() > kMaxTextures)
        return bad("$.textures", "too many textures");
    for (size_t i = 0; i < textures.size(); ++i) {
        const std::string path = "$.textures[" + std::to_string(i) + "]";
        const Json& j = textures.at(i);
        if (!j.isObject())
            return bad(path, "expected an object");
        Texture t;
        if (!parseTextureType(j.get("type").asString(), t.type))
            return bad(path + ".type", "unknown texture type");
        if (!r.optVec3(j, "colorA", path, t.colorA, 0, 1e6f) ||
            !r.optVec3(j, "colorB", path, t.colorB, 0, 1e6f) ||
            !r.optNumber(j, "scale", path, t.scale, 1e-6f, 1e6f)) {
            result.error = r.err;
            return result;
        }
        if (t.type == TextureType::Image) {
            float w = 0, h = 0;
            if (!r.number(j.get("width"), path + ".width", w, 1, kMaxImageSide) ||
                !r.number(j.get("height"), path + ".height", h, 1, kMaxImageSide)) {
                result.error = r.err;
                return result;
            }
            t.width = static_cast<int>(w);
            t.height = static_cast<int>(h);
            if (!j.get("data").isString() || !base64Decode(j.get("data").asString(), t.rgb))
                return bad(path + ".data", "invalid base64");
            if (t.rgb.size() != static_cast<size_t>(t.width) * static_cast<size_t>(t.height) * 3)
                return bad(path + ".data", "size does not match width*height*3");
        }
        scene->addTexture(t);
    }

    const Json& materials = root.get("materials");
    if (!materials.isArray() || materials.size() == 0)
        return bad("$.materials", "expected a non-empty array");
    if (materials.size() > kMaxMaterials)
        return bad("$.materials", "too many materials");
    for (size_t i = 0; i < materials.size(); ++i) {
        const std::string path = "$.materials[" + std::to_string(i) + "]";
        const Json& j = materials.at(i);
        if (!j.isObject())
            return bad(path, "expected an object");
        Material m;
        if (!parseMaterialType(j.get("type").asString(), m.type))
            return bad(path + ".type", "unknown material type");
        float tex = -1;
        if (!r.optVec3(j, "albedo", path, m.albedo, 0, 1e6f) ||
            !r.optVec3(j, "emission", path, m.emission, 0, 1e7f) ||
            !r.optNumber(j, "roughness", path, m.roughness, 0, 1) ||
            !r.optNumber(j, "ior", path, m.ior, 1.0f, 10.0f) ||
            !r.optNumber(j, "texture", path, tex, -1, 1e6f)) {
            result.error = r.err;
            return result;
        }
        m.texture = static_cast<int>(tex);
        if (m.texture >= static_cast<int>(scene->textures().size()))
            return bad(path + ".texture", "texture index out of range");
        scene->addMaterial(m);
    }
    const int materialCount = static_cast<int>(scene->materials().size());

    const Json& spheres = root.get("spheres");
    if (root.has("spheres") && !spheres.isArray())
        return bad("$.spheres", "expected an array");
    if (spheres.size() > kMaxSpheres)
        return bad("$.spheres", "too many spheres");
    for (size_t i = 0; i < spheres.size(); ++i) {
        const std::string path = "$.spheres[" + std::to_string(i) + "]";
        const Json& j = spheres.at(i);
        Sphere s;
        float mat = 0;
        if (!j.isObject() || !r.vec3(j.get("center"), path + ".center", s.center) ||
            !r.number(j.get("radius"), path + ".radius", s.radius, 1e-6f, 1e9f) ||
            !r.number(j.get("material"), path + ".material", mat, 0,
                      static_cast<float>(materialCount - 1))) {
            if (r.err.empty())
                r.fail(path, "expected an object");
            result.error = r.err;
            return result;
        }
        s.material = static_cast<int>(mat);
        scene->addSphere(s);
    }

    const Json& tris = root.get("triangles");
    if (root.has("triangles") && !tris.isArray())
        return bad("$.triangles", "expected an array");
    if (tris.size() > kMaxTriangles)
        return bad("$.triangles", "too many triangles");
    for (size_t i = 0; i < tris.size(); ++i) {
        const std::string path = "$.triangles[" + std::to_string(i) + "]";
        const Json& row = tris.at(i);
        if (!row.isArray() || row.size() != 10)
            return bad(path, "expected 9 coordinates followed by a material index");
        float c[9], mat;
        for (int k = 0; k < 9; ++k)
            if (!r.number(row.at(k), path + "[" + std::to_string(k) + "]", c[k], -1e9f, 1e9f)) {
                result.error = r.err;
                return result;
            }
        if (!r.number(row.at(9), path + "[9]", mat, 0, static_cast<float>(materialCount - 1))) {
            result.error = r.err;
            return result;
        }
        scene->addTriangle(
            {{c[0], c[1], c[2]}, {c[3], c[4], c[5]}, {c[6], c[7], c[8]}, static_cast<int>(mat)});
    }

    if (root.has("hdri")) {
        const Json& h = root.get("hdri");
        auto hdri = std::make_shared<Hdri>();
        std::string err;
        const std::string path = h.get("path").asString();
        if (!h.isObject() || path.empty()) {
            result.warnings.push_back("$.hdri: expected an object with a path; ignored");
        } else if (!loadHdrFile(joinPath(baseDir, path), *hdri, err)) {
            result.warnings.push_back("$.hdri: " + err + "; using the gradient sky instead");
        } else {
            float intensity = 1.0f, yaw = 0.0f;
            if (!r.optNumber(h, "intensity", "$.hdri", intensity, 0, 1e6f) ||
                !r.optNumber(h, "yaw", "$.hdri", yaw, -100.0f, 100.0f)) {
                result.error = r.err;
                return result;
            }
            hdri->intensity = intensity;
            hdri->yaw = yaw;
            scene->setHdri(hdri);
            scene->hdriPath = path;
        }
    }

    if (root.has("camera")) {
        const Json& c = root.get("camera");
        if (!c.isObject())
            return bad("$.camera", "expected an object");
        Camera cam;
        if (!r.optVec3(c, "position", "$.camera", cam.position) ||
            !r.optVec3(c, "target", "$.camera", cam.target) ||
            !r.optNumber(c, "fov", "$.camera", cam.verticalFovDegrees, 1, 170) ||
            !r.optNumber(c, "aperture", "$.camera", cam.aperture, 0, 1e3f) ||
            !r.optNumber(c, "focus", "$.camera", cam.focusDistance, 1e-3f, 1e6f)) {
            result.error = r.err;
            return result;
        }
        result.hasCamera = true;
        result.camera = cam;
    }

    scene->build();
    result.scene = scene;
    result.ok = true;
    return result;
}

SceneLoadResult loadSceneFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        SceneLoadResult r;
        r.error = "cannot open " + path;
        return r;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const size_t slash = path.find_last_of("/\\");
    return sceneFromJson(ss.str(), slash == std::string::npos ? "" : path.substr(0, slash));
}

} // namespace rt
