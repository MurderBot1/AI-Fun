#include "raytracer/gltf.h"

#include "raytracer/base64.h"
#include "raytracer/json.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace rt {

namespace {
constexpr size_t kMaxTriangles = 5000000;
constexpr int kMaxNodeDepth = 64;
constexpr size_t kMaxBufferBytes = size_t(1) << 30;

struct Mat4 { // column-major, as in glTF
    float m[16];
    static Mat4 identity() {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }
};

Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k)
                s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

Vec3 transformPoint(const Mat4& a, const Vec3& p) {
    return {a.m[0] * p.x + a.m[4] * p.y + a.m[8] * p.z + a.m[12],
            a.m[1] * p.x + a.m[5] * p.y + a.m[9] * p.z + a.m[13],
            a.m[2] * p.x + a.m[6] * p.y + a.m[10] * p.z + a.m[14]};
}

float determinant3(const Mat4& a) {
    return a.m[0] * (a.m[5] * a.m[10] - a.m[9] * a.m[6]) -
           a.m[4] * (a.m[1] * a.m[10] - a.m[9] * a.m[2]) +
           a.m[8] * (a.m[1] * a.m[6] - a.m[5] * a.m[2]);
}

struct Loader {
    const Json* doc = nullptr;
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<Vec3> outVerts; // 3 per triangle, already transformed
    std::vector<int> outMaterial;
    std::vector<int> materialMap; // glTF material index -> scene material
    int defaultMaterial = -1;
    GltfResult* result = nullptr;
    Scene* scene = nullptr;
    std::string error;

    bool fail(const std::string& what) {
        if (error.empty())
            error = what;
        return false;
    }

    size_t countOf(const char* key) const { return doc->get(key).size(); }

    static bool index(const Json& j, size_t limit, size_t& out) {
        if (!j.isNumber())
            return false;
        const double v = j.asNumber();
        if (!(v >= 0) || v != std::floor(v) || v >= static_cast<double>(limit))
            return false;
        out = static_cast<size_t>(v);
        return true;
    }

    // Reads accessor `ai` as `components` floats per element (positions) or one unsigned integer
    // per element (indices).
    bool readAccessor(size_t ai, int components, bool wantIndices, std::vector<float>* floats,
                      std::vector<uint32_t>* ints) {
        const Json& acc = doc->get("accessors").at(ai);
        const std::string what = "accessors[" + std::to_string(ai) + "]";
        if (acc.has("sparse"))
            return fail(what + ": sparse accessors are not supported");
        size_t view, count;
        if (!index(acc.get("bufferView"), countOf("bufferViews"), view))
            return fail(what + ": missing or invalid bufferView");
        const double countD = acc.get("count").asNumber(-1);
        if (!(countD >= 0) || countD > 1e8 || countD != std::floor(countD))
            return fail(what + ": invalid count");
        count = static_cast<size_t>(countD);
        const int ct = static_cast<int>(acc.get("componentType").asNumber(0));
        const std::string type = acc.get("type").asString();
        const int need = wantIndices ? 1 : components;
        const int have = type == "SCALAR" ? 1
                         : type == "VEC2" ? 2
                         : type == "VEC3" ? 3
                         : type == "VEC4" ? 4
                                          : 0;
        if (have != need)
            return fail(what + ": unexpected element type " + type);
        const int compSize = ct == 5120 || ct == 5121   ? 1
                             : ct == 5122 || ct == 5123 ? 2
                             : ct == 5125 || ct == 5126 ? 4
                                                        : 0;
        if (!compSize)
            return fail(what + ": unknown componentType");
        if (wantIndices ? (ct != 5121 && ct != 5123 && ct != 5125) : ct != 5126)
            return fail(what + ": unsupported componentType " + std::to_string(ct));

        const Json& bv = doc->get("bufferViews").at(view);
        size_t buf;
        if (!index(bv.get("buffer"), buffers.size(), buf))
            return fail("bufferViews[" + std::to_string(view) + "]: invalid buffer");
        const double off = bv.get("byteOffset").asNumber(0) + acc.get("byteOffset").asNumber(0);
        const double len = bv.get("byteLength").asNumber(-1);
        double stride = bv.get("byteStride").asNumber(0);
        if (stride == 0)
            stride = static_cast<double>(compSize) * have;
        const std::vector<uint8_t>& data = buffers[buf];
        if (!(off >= 0) || !(len >= 0) || !(stride >= compSize * have) || stride > 1e6 ||
            off + len > static_cast<double>(data.size()))
            return fail(what + ": buffer view outside its buffer");
        if (count > 0 && static_cast<double>(acc.get("byteOffset").asNumber(0)) +
                                 stride * static_cast<double>(count - 1) + compSize * have >
                             len)
            return fail(what + ": accessor reads past its buffer view");

        const size_t base = static_cast<size_t>(off), st = static_cast<size_t>(stride);
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* p = data.data() + base + i * st;
            if (wantIndices) {
                uint32_t v = 0;
                if (ct == 5121)
                    v = p[0];
                else if (ct == 5123) {
                    uint16_t t;
                    std::memcpy(&t, p, 2);
                    v = t;
                } else
                    std::memcpy(&v, p, 4);
                ints->push_back(v);
            } else {
                for (int c = 0; c < components; ++c) {
                    float f;
                    std::memcpy(&f, p + c * 4, 4);
                    if (!std::isfinite(f))
                        return fail(what + ": non-finite value");
                    floats->push_back(f);
                }
            }
        }
        return true;
    }

    bool loadMaterials() {
        const Json& mats = doc->get("materials");
        for (size_t i = 0; i < mats.size(); ++i) {
            const Json& m = mats.at(i);
            const Json& pbr = m.get("pbrMetallicRoughness");
            Material out;
            const Json& bc = pbr.get("baseColorFactor");
            if (bc.size() >= 3)
                out.albedo = {float(bc.at(0).asNumber(1)), float(bc.at(1).asNumber(1)),
                              float(bc.at(2).asNumber(1))};
            else
                out.albedo = {1, 1, 1};
            const double metallic = pbr.get("metallicFactor").asNumber(1.0);
            const double rough = pbr.get("roughnessFactor").asNumber(1.0);
            const Json& em = m.get("emissiveFactor");
            const Json& ext = m.get("extensions");
            if (em.size() >= 3 &&
                (em.at(0).asNumber() > 0 || em.at(1).asNumber() > 0 || em.at(2).asNumber() > 0)) {
                out.type = MaterialType::Emissive;
                const float strength = float(ext.get("KHR_materials_emissive_strength")
                                                 .get("emissiveStrength")
                                                 .asNumber(1.0));
                out.emission = {float(em.at(0).asNumber()) * strength,
                                float(em.at(1).asNumber()) * strength,
                                float(em.at(2).asNumber()) * strength};
            } else if (ext.get("KHR_materials_transmission").get("transmissionFactor").asNumber(0) >
                       0.5) {
                out.type = MaterialType::Dielectric;
                out.ior = float(std::min(
                    3.0, std::max(1.0, ext.get("KHR_materials_ior").get("ior").asNumber(1.5))));
            } else if (metallic > 0.5) {
                out.type = MaterialType::Metal;
                out.roughness = float(std::min(1.0, std::max(0.0, rough)));
            }
            for (float* c : {&out.albedo.x, &out.albedo.y, &out.albedo.z})
                *c = std::min(1.0f, std::max(0.0f, *c));
            if (pbr.has("baseColorTexture"))
                result->warnings.push_back(
                    "materials[" + std::to_string(i) +
                    "]: base colour texture ignored (using the colour factor)");
            materialMap.push_back(scene->addMaterial(out));
            ++result->materials;
        }
        return true;
    }

    int materialFor(const Json& prim) {
        size_t mi;
        if (index(prim.get("material"), materialMap.size(), mi))
            return materialMap[mi];
        if (defaultMaterial < 0) {
            Material m;
            m.albedo = {0.8f, 0.8f, 0.8f};
            defaultMaterial = scene->addMaterial(m);
            ++result->materials;
        }
        return defaultMaterial;
    }

    bool addPrimitive(const Json& prim, const Mat4& xf) {
        const int mode = static_cast<int>(prim.get("mode").asNumber(4));
        if (mode != 4 && mode != 5 && mode != 6) {
            result->warnings.push_back("primitive mode " + std::to_string(mode) +
                                       " skipped (not triangles)");
            return true;
        }
        size_t posAcc;
        if (!index(prim.get("attributes").get("POSITION"), countOf("accessors"), posAcc))
            return fail("primitive without a valid POSITION accessor");
        std::vector<float> pos;
        if (!readAccessor(posAcc, 3, false, &pos, nullptr))
            return false;
        const size_t vertexCount = pos.size() / 3;
        std::vector<uint32_t> idx;
        size_t ia;
        if (prim.has("indices")) {
            if (!index(prim.get("indices"), countOf("accessors"), ia))
                return fail("primitive has an invalid indices accessor");
            if (!readAccessor(ia, 1, true, nullptr, &idx))
                return false;
        } else {
            for (size_t i = 0; i < vertexCount; ++i)
                idx.push_back(static_cast<uint32_t>(i));
        }
        for (uint32_t v : idx)
            if (v >= vertexCount)
                return fail("index " + std::to_string(v) + " out of range for " +
                            std::to_string(vertexCount) + " vertices");

        std::vector<uint32_t> tri; // 3 per triangle
        if (mode == 4) {
            for (size_t i = 0; i + 2 < idx.size(); i += 3)
                tri.insert(tri.end(), {idx[i], idx[i + 1], idx[i + 2]});
        } else if (mode == 5) {
            for (size_t i = 0; i + 2 < idx.size(); ++i) {
                if (i % 2 == 0)
                    tri.insert(tri.end(), {idx[i], idx[i + 1], idx[i + 2]});
                else
                    tri.insert(tri.end(), {idx[i + 1], idx[i], idx[i + 2]});
            }
        } else {
            for (size_t i = 1; i + 1 < idx.size(); ++i)
                tri.insert(tri.end(), {idx[0], idx[i], idx[i + 1]});
        }
        if (outMaterial.size() + tri.size() / 3 > kMaxTriangles)
            return fail("model has too many triangles");

        const bool flip = determinant3(xf) < 0.0f; // mirrored transforms reverse the winding
        const int mat = materialFor(prim);
        auto P = [&](uint32_t i) {
            return transformPoint(xf, {pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]});
        };
        for (size_t t = 0; t + 2 < tri.size(); t += 3) {
            outVerts.push_back(P(tri[t]));
            outVerts.push_back(P(tri[t + (flip ? 2 : 1)]));
            outVerts.push_back(P(tri[t + (flip ? 1 : 2)]));
            outMaterial.push_back(mat);
        }
        return true;
    }

    Mat4 localMatrix(const Json& node) {
        if (node.get("matrix").size() == 16) {
            Mat4 r;
            for (int i = 0; i < 16; ++i)
                r.m[i] = float(node.get("matrix").at(i).asNumber());
            return r;
        }
        float t[3] = {0, 0, 0}, s[3] = {1, 1, 1}, q[4] = {0, 0, 0, 1};
        for (int i = 0; i < 3; ++i) {
            t[i] = float(node.get("translation").at(i).asNumber(0));
            s[i] = float(node.get("scale").at(i).asNumber(1));
        }
        if (node.get("rotation").size() == 4)
            for (int i = 0; i < 4; ++i)
                q[i] = float(node.get("rotation").at(i).asNumber(i == 3 ? 1 : 0));
        const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (n > 0)
            for (float& v : q)
                v /= n;
        const float x = q[0], y = q[1], z = q[2], w = q[3];
        Mat4 r = Mat4::identity();
        r.m[0] = (1 - 2 * (y * y + z * z)) * s[0];
        r.m[1] = (2 * (x * y + z * w)) * s[0];
        r.m[2] = (2 * (x * z - y * w)) * s[0];
        r.m[4] = (2 * (x * y - z * w)) * s[1];
        r.m[5] = (1 - 2 * (x * x + z * z)) * s[1];
        r.m[6] = (2 * (y * z + x * w)) * s[1];
        r.m[8] = (2 * (x * z + y * w)) * s[2];
        r.m[9] = (2 * (y * z - x * w)) * s[2];
        r.m[10] = (1 - 2 * (x * x + y * y)) * s[2];
        r.m[12] = t[0];
        r.m[13] = t[1];
        r.m[14] = t[2];
        return r;
    }

    bool visit(size_t ni, const Mat4& parent, int depth) {
        if (depth > kMaxNodeDepth)
            return fail("node hierarchy is too deep (or cyclic)");
        const Json& node = doc->get("nodes").at(ni);
        const Mat4 world = mul(parent, localMatrix(node));
        size_t mi;
        if (index(node.get("mesh"), countOf("meshes"), mi)) {
            const Json& prims = doc->get("meshes").at(mi).get("primitives");
            for (size_t p = 0; p < prims.size(); ++p)
                if (!addPrimitive(prims.at(p), world))
                    return false;
        }
        const Json& children = node.get("children");
        for (size_t c = 0; c < children.size(); ++c) {
            size_t ci;
            if (!index(children.at(c), countOf("nodes"), ci))
                return fail("node has an invalid child index");
            if (!visit(ci, world, depth + 1))
                return false;
        }
        return true;
    }
};

bool loadBuffers(Loader& L, const Json& doc, const std::string& baseDir,
                 const std::vector<uint8_t>* glbBin) {
    const Json& bufs = doc.get("buffers");
    for (size_t i = 0; i < bufs.size(); ++i) {
        const Json& b = bufs.at(i);
        const std::string where = "buffers[" + std::to_string(i) + "]";
        std::vector<uint8_t> data;
        if (!b.has("uri")) {
            if (i != 0 || !glbBin)
                return L.fail(where + ": no uri and no binary chunk");
            data = *glbBin;
        } else {
            const std::string& uri = b.get("uri").asString();
            if (uri.rfind("data:", 0) == 0) {
                const size_t comma = uri.find(";base64,");
                if (comma == std::string::npos || !base64Decode(uri.substr(comma + 8), data))
                    return L.fail(where + ": invalid base64 data URI");
            } else {
                // Only plain relative file names beside the model (no absolute paths or "..").
                if (uri.empty() || uri[0] == '/' || uri[0] == '\\' ||
                    uri.find("..") != std::string::npos || uri.find(':') != std::string::npos ||
                    uri.find('%') != std::string::npos)
                    return L.fail(where + ": unsupported buffer uri '" + uri + "'");
                std::ifstream f(baseDir.empty() ? uri : baseDir + "/" + uri, std::ios::binary);
                if (!f)
                    return L.fail(where + ": cannot open " + uri);
                std::ostringstream ss;
                ss << f.rdbuf();
                const std::string s = ss.str();
                data.assign(s.begin(), s.end());
            }
        }
        const double declared = b.get("byteLength").asNumber(-1);
        if (!(declared >= 0) || declared > static_cast<double>(data.size()) ||
            data.size() > kMaxBufferBytes)
            return L.fail(where + ": byteLength does not match the data");
        L.buffers.push_back(std::move(data));
    }
    return true;
}
} // namespace

GltfResult loadGltf(const std::string& bytes, const std::string& baseDir, Scene& scene,
                    const GltfOptions& options) {
    GltfResult result;
    std::string jsonText;
    std::vector<uint8_t> glbBin;
    bool isGlb = false;
    if (bytes.size() >= 12 && bytes.compare(0, 4, "glTF") == 0) {
        isGlb = true;
        auto u32 = [&](size_t o) {
            uint32_t v;
            std::memcpy(&v, bytes.data() + o, 4);
            return v;
        };
        if (u32(4) != 2) {
            result.error = "unsupported glb version";
            return result;
        }
        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            const size_t len = u32(pos), type = u32(pos + 4);
            pos += 8;
            if (len > bytes.size() - pos) {
                result.error = "glb chunk runs past the end of the file";
                return result;
            }
            if (type == 0x4E4F534A)
                jsonText.assign(bytes, pos, len);
            else if (type == 0x004E4942 && glbBin.empty())
                glbBin.assign(bytes.begin() + pos, bytes.begin() + pos + len);
            pos += (len + 3) & ~size_t(3);
        }
        if (jsonText.empty()) {
            result.error = "glb has no JSON chunk";
            return result;
        }
    } else {
        jsonText = bytes;
    }

    Json doc;
    std::string err;
    if (!Json::parse(jsonText, doc, err)) {
        result.error = err;
        return result;
    }
    if (!doc.isObject() || doc.get("asset").get("version").asString().rfind("2", 0) != 0) {
        result.error = "not a glTF 2.0 document";
        return result;
    }
    for (size_t i = 0; i < doc.get("extensionsRequired").size(); ++i) {
        const std::string e = doc.get("extensionsRequired").at(i).asString();
        if (e != "KHR_materials_emissive_strength" && e != "KHR_materials_ior" &&
            e != "KHR_materials_transmission") {
            result.error = "required extension not supported: " + e;
            return result;
        }
    }

    Loader L;
    L.doc = &doc;
    L.result = &result;
    L.scene = &scene;
    if (!loadBuffers(L, doc, baseDir, isGlb ? &glbBin : nullptr) || !L.loadMaterials()) {
        result.error = L.error;
        return result;
    }

    // Default scene's root nodes (or every node that is nobody's child if there are no scenes).
    std::vector<size_t> roots;
    const Json& scenes = doc.get("scenes");
    size_t si;
    if (scenes.size() > 0) {
        if (!Loader::index(doc.get("scene"), scenes.size(), si))
            si = 0;
        for (size_t r = 0; r < scenes.at(si).get("nodes").size(); ++r) {
            size_t ni;
            if (!Loader::index(scenes.at(si).get("nodes").at(r), doc.get("nodes").size(), ni)) {
                result.error = "scene has an invalid node index";
                return result;
            }
            roots.push_back(ni);
        }
    } else {
        std::vector<bool> child(doc.get("nodes").size(), false);
        for (size_t n = 0; n < doc.get("nodes").size(); ++n)
            for (size_t c = 0; c < doc.get("nodes").at(n).get("children").size(); ++c) {
                size_t ci;
                if (Loader::index(doc.get("nodes").at(n).get("children").at(c), child.size(), ci))
                    child[ci] = true;
            }
        for (size_t n = 0; n < child.size(); ++n)
            if (!child[n])
                roots.push_back(n);
    }
    for (size_t r : roots)
        if (!L.visit(r, Mat4::identity(), 0)) {
            result.error = L.error;
            return result;
        }
    if (L.outMaterial.empty()) {
        result.error = "no triangles found";
        return result;
    }

    // Placement: explicit scale/offset, or fit to a height (same convention as the OBJ loader).
    Vec3 lo = L.outVerts[0], hi = L.outVerts[0];
    for (const Vec3& p : L.outVerts) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    float scale = options.scale;
    Vec3 pivot{0, 0, 0};
    if (options.fitHeight > 0.0f && hi.y > lo.y) {
        scale = options.fitHeight / (hi.y - lo.y);
        pivot = {(lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f};
    }
    for (size_t t = 0; t < L.outMaterial.size(); ++t) {
        auto xf = [&](const Vec3& p) { return (p - pivot) * scale + options.offset; };
        scene.addTriangle({xf(L.outVerts[t * 3]), xf(L.outVerts[t * 3 + 1]),
                           xf(L.outVerts[t * 3 + 2]), L.outMaterial[t]});
    }
    result.triangles = L.outMaterial.size();
    result.ok = true;
    return result;
}

GltfResult loadGltfFile(const std::string& path, Scene& scene, const GltfOptions& options) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        GltfResult r;
        r.error = "cannot open " + path;
        return r;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const size_t slash = path.find_last_of("/\\");
    return loadGltf(ss.str(), slash == std::string::npos ? "" : path.substr(0, slash), scene,
                    options);
}

} // namespace rt
