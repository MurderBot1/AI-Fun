#include "raytracer/obj.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

namespace rt {

namespace {
// Parses the vertex index of an "f" token ("7", "7/2", "7//3", "7/2/3", "-1"). Returns false if
// it is malformed or out of range.
bool parseIndex(const std::string& token, size_t vertexCount, size_t& out) {
    const char* begin = token.c_str();
    char* end = nullptr;
    const long v = std::strtol(begin, &end, 10);
    if (end == begin || (*end != '\0' && *end != '/') || v == 0)
        return false;
    const long idx = v > 0 ? v - 1 : static_cast<long>(vertexCount) + v;
    if (idx < 0 || static_cast<size_t>(idx) >= vertexCount)
        return false;
    out = static_cast<size_t>(idx);
    return true;
}
} // namespace

ObjResult loadObj(std::istream& in, Scene& scene, int material, const ObjOptions& options) {
    ObjResult result;
    std::vector<Vec3> verts;
    std::vector<size_t> tris; // 3 indices per triangle
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        std::istringstream ls(line);
        std::string tag;
        if (!(ls >> tag))
            continue;
        if (tag == "v") {
            float x, y, z;
            if (!(ls >> x >> y >> z)) {
                result.error = "line " + std::to_string(lineNo) + ": bad vertex";
                return result;
            }
            verts.push_back({x, y, z});
        } else if (tag == "f") {
            std::vector<size_t> face;
            std::string tok;
            while (ls >> tok) {
                size_t idx;
                if (!parseIndex(tok, verts.size(), idx)) {
                    result.error =
                        "line " + std::to_string(lineNo) + ": bad face index '" + tok + "'";
                    return result;
                }
                face.push_back(idx);
            }
            if (face.size() < 3) {
                result.error = "line " + std::to_string(lineNo) + ": face needs 3+ vertices";
                return result;
            }
            for (size_t i = 1; i + 1 < face.size(); ++i) {
                tris.push_back(face[0]);
                tris.push_back(face[i]);
                tris.push_back(face[i + 1]);
            }
        }
    }
    if (tris.empty()) {
        result.error = "no faces found";
        return result;
    }

    float scale = options.scale;
    Vec3 shift = options.offset;
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (size_t i : tris) {
        const Vec3& p = verts[i];
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    Vec3 pivot{0, 0, 0}; // subtracted before scaling
    if (options.fitHeight > 0.0f && hi.y > lo.y) {
        scale = options.fitHeight / (hi.y - lo.y);
        pivot = {(lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f};
    }
    auto xf = [&](const Vec3& p) { return (p - pivot) * scale + shift; };

    for (size_t i = 0; i + 2 < tris.size(); i += 3)
        scene.addTriangle(
            {xf(verts[tris[i]]), xf(verts[tris[i + 1]]), xf(verts[tris[i + 2]]), material});
    result.ok = true;
    result.triangles = tris.size() / 3;
    return result;
}

ObjResult loadObjFile(const std::string& path, Scene& scene, int material,
                      const ObjOptions& options) {
    std::ifstream f(path);
    if (!f) {
        ObjResult r;
        r.error = "cannot open " + path;
        return r;
    }
    return loadObj(f, scene, material, options);
}

} // namespace rt
