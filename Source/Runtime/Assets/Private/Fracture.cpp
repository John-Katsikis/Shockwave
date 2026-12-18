// The offline fracture tool (DS3, docs/Destruction.md): Voronoi cells of a convex mesh,
// written as a .glb with a small built-in writer (Assimp's exporter stays off in this build).
#include <Assets/Fracture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <utility>

namespace shockwave {
namespace {

struct DVertex {
    glm::dvec3 p{0.0};
    glm::dvec3 n{0.0, 1.0, 0.0};
    glm::dvec2 uv{0.0};
};
struct Polygon {
    std::vector<DVertex> v;
    bool inside = false;
};
struct Plane {
    glm::dvec3 n{0.0};
    double d = 0.0;
    double distance(const glm::dvec3& p) const { return glm::dot(n, p) - d; }
};

constexpr double kOnPlane = 1e-9;   // metres: a vertex this close to a cut is on it
constexpr double kSamePoint = 1e-7;   // metres: cap points this close are one point

DVertex lerp(const DVertex& a, const DVertex& b, double t) {
    DVertex out;
    out.p = a.p + (b.p - a.p) * t;
    out.n = a.n + (b.n - a.n) * t;
    out.uv = a.uv + (b.uv - a.uv) * t;
    return out;
}

// Texture coordinates on a cut face: the two axes the face points least along, 1 unit a metre.
glm::dvec2 planarUv(const glm::dvec3& p, const glm::dvec3& n) {
    const glm::dvec3 a = glm::abs(n);
    if (a.x >= a.y && a.x >= a.z) return {p.z, p.y};
    if (a.y >= a.z) return {p.x, p.z};
    return {p.x, p.y};
}

glm::dvec3 newellNormal(const std::vector<DVertex>& v) {
    glm::dvec3 n(0.0);
    for (size_t i = 0; i < v.size(); ++i) {
        const glm::dvec3& a = v[i].p;
        const glm::dvec3& b = v[(i + 1) % v.size()].p;
        n.x += (a.y - b.y) * (a.z + b.z);
        n.y += (a.z - b.z) * (a.x + b.x);
        n.z += (a.x - b.x) * (a.y + b.y);
    }
    return n;   // twice the area, along the face's normal
}

// Keeps the part of a closed convex polyhedron behind plane (distance <= 0) and closes the
// cut with a cap face. Clips each face with Sutherland-Hodgman; the cap's points are those
// on the plane, ordered by angle around its normal.
std::vector<Polygon> clip(const std::vector<Polygon>& faces, const Plane& plane) {
    bool anyOut = false, anyIn = false;
    for (const Polygon& f : faces)
        for (const DVertex& v : f.v) {
            const double d = plane.distance(v.p);
            anyOut |= d > kOnPlane;
            anyIn |= d < -kOnPlane;
        }
    if (!anyOut) return faces;   // the plane misses it
    if (!anyIn) return {};   // all of it is in front
    std::vector<Polygon> out;
    std::vector<glm::dvec3> cap;
    auto addCap = [&](const glm::dvec3& p) {
        for (const glm::dvec3& q : cap)
            if (glm::length(q - p) < kSamePoint) return;
        cap.push_back(p);
    };
    for (const Polygon& f : faces) {
        Polygon kept;
        kept.inside = f.inside;
        for (size_t i = 0; i < f.v.size(); ++i) {
            const DVertex& prev = f.v[(i + f.v.size() - 1) % f.v.size()];
            const DVertex& cur = f.v[i];
            const double dp = plane.distance(prev.p), dc = plane.distance(cur.p);
            const bool prevIn = dp <= kOnPlane, curIn = dc <= kOnPlane;
            if (curIn) {
                if (!prevIn) {
                    kept.v.push_back(lerp(prev, cur, dp / (dp - dc)));
                    addCap(kept.v.back().p);
                }
                kept.v.push_back(cur);
                if (std::abs(dc) <= kOnPlane) addCap(cur.p);
            } else if (prevIn) {
                kept.v.push_back(lerp(prev, cur, dp / (dp - dc)));
                addCap(kept.v.back().p);
            }
        }
        // A vertex on the plane next to one in front gives the same point twice: keep one.
        std::vector<DVertex> distinct;
        for (const DVertex& v : kept.v)
            if (distinct.empty() || glm::length(distinct.back().p - v.p) >= kSamePoint) distinct.push_back(v);
        while (distinct.size() > 1 && glm::length(distinct.front().p - distinct.back().p) < kSamePoint)
            distinct.pop_back();
        kept.v = std::move(distinct);
        if (kept.v.size() >= 3 && glm::length(newellNormal(kept.v)) > 1e-14) out.push_back(std::move(kept));
    }
    if (cap.size() >= 3) {
        glm::dvec3 centre(0.0);
        for (const glm::dvec3& p : cap) centre += p;
        centre /= double(cap.size());
        const glm::dvec3 axis = std::abs(plane.n.x) < 0.9 ? glm::dvec3(1, 0, 0) : glm::dvec3(0, 1, 0);
        const glm::dvec3 u = glm::normalize(glm::cross(axis, plane.n));
        const glm::dvec3 w = glm::cross(plane.n, u);   // u x w = n: counter-clockwise seen from outside
        std::vector<std::pair<double, glm::dvec3>> ordered;
        for (const glm::dvec3& p : cap)
            ordered.push_back({std::atan2(glm::dot(p - centre, w), glm::dot(p - centre, u)), p});
        std::stable_sort(
            ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        Polygon capFace;
        capFace.inside = true;
        for (const auto& [angle, p] : ordered) {
            DVertex v;
            v.p = p;
            v.n = plane.n;
            v.uv = planarUv(p, plane.n);
            capFace.v.push_back(v);
        }
        if (glm::length(newellNormal(capFace.v)) > 1e-14) out.push_back(std::move(capFace));
    }
    return out;
}

double polyhedronVolume(const std::vector<Polygon>& faces) {
    double six = 0.0;
    for (const Polygon& f : faces)
        for (size_t i = 1; i + 1 < f.v.size(); ++i) six += glm::dot(f.v[0].p, glm::cross(f.v[i].p, f.v[i + 1].p));
    return six / 6.0;
}

uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
double unit(uint64_t& state) { return double(splitmix64(state) >> 11) * (1.0 / 9007199254740992.0); }

std::string vec(const glm::dvec3& p) {
    char text[96];
    std::snprintf(text, sizeof(text), "(%.4f, %.4f, %.4f)", p.x, p.y, p.z);
    return text;
}

// Outward face planes of the mesh's triangles (degenerate ones skipped).
std::vector<std::pair<uint32_t, Plane>>
facePlanes(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices) {
    std::vector<std::pair<uint32_t, Plane>> planes;
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        const glm::dvec3 a = positions[indices[t]], b = positions[indices[t + 1]], c = positions[indices[t + 2]];
        const glm::dvec3 n = glm::cross(b - a, c - a);
        // A sliver's plane points anywhere; the face's other triangles give its plane.
        if (glm::length(n) < 1e-12 || glm::length(n) < 1e-5 * glm::length(b - a) * glm::length(c - a)) continue;
        Plane plane;
        plane.n = glm::normalize(n);
        plane.d = glm::dot(plane.n, a);
        planes.push_back({uint32_t(t / 3), plane});
    }
    return planes;
}

// --- the .glb writer -------------------------------------------------------------------

std::string number(double value) {
    if (value == 0.0) return "0";   // no "-0"
    char text[48];
    std::snprintf(text, sizeof(text), "%.9g", value);
    return text;
}

void putU32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(value >> (8 * i)));
}
void putF32(std::vector<uint8_t>& out, float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    putU32(out, bits);
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (uint8_t(c) < 0x20) continue;
        out += c;
    }
    return out + "\"";
}

}   // namespace

bool checkClosedConvex(
    const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices, std::string& error) {
    if (indices.size() < 12 || indices.size() % 3) {
        error = "the mesh has fewer than four triangles: it can't be a closed shape";
        return false;
    }
    for (uint32_t i : indices)
        if (i >= positions.size()) {
            error = "the mesh has an index past its vertices";
            return false;
        }
    // Weld at 0.1 mm: a file may repeat a corner once per face for its normals and UVs.
    std::map<std::array<int64_t, 3>, uint32_t> weldIds;
    std::vector<uint32_t> weld(positions.size());
    std::vector<glm::vec3> unique;
    for (size_t i = 0; i < positions.size(); ++i) {
        const std::array<int64_t, 3> key = {
            int64_t(std::llround(positions[i].x * 1e4)), int64_t(std::llround(positions[i].y * 1e4)),
            int64_t(std::llround(positions[i].z * 1e4))};
        auto [it, added] = weldIds.try_emplace(key, uint32_t(unique.size()));
        if (added) unique.push_back(positions[i]);
        weld[i] = it->second;
    }
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> directed;   // edge -> the face that has it
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        const uint32_t w[3] = {weld[indices[t]], weld[indices[t + 1]], weld[indices[t + 2]]};
        if (w[0] == w[1] || w[1] == w[2] || w[2] == w[0]) continue;   // collapsed: no edges
        for (int e = 0; e < 3; ++e) {
            const auto edge = std::make_pair(w[e], w[(e + 1) % 3]);
            if (auto [it, added] = directed.try_emplace(edge, uint32_t(t / 3)); !added) {
                error = "faces " + std::to_string(it->second) + " and " + std::to_string(t / 3) +
                        " run the same way along the edge " + vec(unique[edge.first]) + " to " +
                        vec(unique[edge.second]) + ": the mesh isn't one closed, consistently wound shell";
                return false;
            }
        }
    }
    for (const auto& [edge, face] : directed)
        if (!directed.count({edge.second, edge.first})) {
            error = "face " + std::to_string(face) + " has an open edge " + vec(unique[edge.first]) + " to " +
                    vec(unique[edge.second]) + ": the mesh isn't closed";
            return false;
        }
    const auto planes = facePlanes(positions, indices);
    for (const auto& [face, plane] : planes)
        for (const glm::vec3& p : unique) {
            const double d = plane.distance(glm::dvec3(p));
            if (d > double(kFractureConvexTolerance)) {
                char amount[32];
                std::snprintf(amount, sizeof(amount), "%.4f", d);
                error = "face " + std::to_string(face) + " isn't convex: the vertex at " + vec(p) + " is " + amount +
                        " m in front of its plane (non-convex shapes stay with the artist: Blender's Cell Fracture)";
                return false;
            }
        }
    std::vector<FractureVertex> asVertices(positions.size());
    for (size_t i = 0; i < positions.size(); ++i) asVertices[i].position = positions[i];
    if (meshVolume(asVertices, indices) <= 0.0) {
        error = "the faces point inwards (the mesh's volume is negative): flip its normals";
        return false;
    }
    return true;
}

double meshVolume(const std::vector<FractureVertex>& vertices, const std::vector<uint32_t>& indices) {
    double six = 0.0;
    for (size_t t = 0; t + 2 < indices.size(); t += 3)
        six += glm::dot(
            glm::dvec3(vertices[indices[t]].position),
            glm::cross(glm::dvec3(vertices[indices[t + 1]].position), glm::dvec3(vertices[indices[t + 2]].position)));
    return six / 6.0;
}

bool fractureMesh(
    const std::vector<FractureVertex>& vertices, const std::vector<uint32_t>& indices, const FractureSettings& settings,
    FractureResult& out, std::string& error) {
    if (settings.pieces < 1 || settings.pieces > 256) {
        error = "pieces must be 1 to 256";
        return false;
    }
    std::vector<glm::vec3> positions(vertices.size());
    for (size_t i = 0; i < vertices.size(); ++i) positions[i] = vertices[i].position;
    if (!checkClosedConvex(positions, indices, error)) return false;

    std::vector<Polygon> whole;
    glm::dvec3 lo(1e30), hi(-1e30);
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        Polygon face;
        for (int k = 0; k < 3; ++k) {
            const FractureVertex& v = vertices[indices[t + k]];
            DVertex d;
            d.p = v.position;
            d.n = v.normal;
            d.uv = v.uv;
            face.v.push_back(d);
            lo = glm::min(lo, d.p);
            hi = glm::max(hi, d.p);
        }
        if (glm::length(newellNormal(face.v)) > 1e-14) whole.push_back(std::move(face));
    }
    const auto planes = facePlanes(positions, indices);

    // Seed points in the bounding box; those outside the shape are dropped.
    std::vector<glm::dvec3> seeds;
    uint64_t state = settings.seed;
    for (uint32_t i = 0; i < settings.pieces; ++i) {
        const glm::dvec3 t(unit(state), unit(state), unit(state));
        const glm::dvec3 p = lo + (hi - lo) * t;
        bool inside = true;
        for (const auto& [face, plane] : planes) inside = inside && plane.distance(p) < 0.0;
        if (inside) seeds.push_back(p);
    }
    out = {};
    out.seedsInside = uint32_t(seeds.size());
    if (seeds.empty()) {
        error = "no seed point landed inside the shape: try another --seed or more pieces";
        return false;
    }

    for (size_t i = 0; i < seeds.size(); ++i) {
        std::vector<Polygon> cell = whole;
        for (size_t j = 0; j < seeds.size() && !cell.empty(); ++j) {
            if (j == i || glm::length(seeds[j] - seeds[i]) < 1e-9) continue;
            Plane plane;
            plane.n = glm::normalize(seeds[j] - seeds[i]);
            plane.d = glm::dot(plane.n, (seeds[i] + seeds[j]) * 0.5);
            cell = clip(cell, plane);
        }
        const double volume = polyhedronVolume(cell);
        if (cell.empty() || volume < kMinFractureVolume) {
            ++out.dropped;
            continue;
        }
        FracturePiece piece;
        piece.volume = volume;
        for (const Polygon& f : cell) {
            // A cut leaves points along straight edges, which a neighbouring face shares. A fan
            // from a corner would then make flat triangles, so such a face fans from its centre.
            bool straight = false;
            for (size_t k = 0; k < f.v.size(); ++k) {
                const glm::dvec3& a = f.v[(k + f.v.size() - 1) % f.v.size()].p;
                const glm::dvec3& c = f.v[(k + 1) % f.v.size()].p;
                const glm::dvec3 e1 = f.v[k].p - a, e2 = c - f.v[k].p;
                straight = straight || glm::length(glm::cross(e1, e2)) < 1e-6 * glm::length(e1) * glm::length(e2);
            }
            auto emit = [&](const DVertex& d) {
                FractureVertex v;
                v.position = glm::vec3(d.p);
                const double length = glm::length(d.n);
                v.normal = length > 1e-12 ? glm::vec3(d.n / length) : glm::vec3(0, 1, 0);
                v.uv = glm::vec2(d.uv);
                piece.vertices.push_back(v);
            };
            auto& list = f.inside ? piece.inside : piece.outside;
            const uint32_t base = uint32_t(piece.vertices.size());
            for (const DVertex& d : f.v) emit(d);
            const uint32_t count = uint32_t(f.v.size());
            if (!straight) {
                for (uint32_t k = 1; k + 1 < count; ++k) list.insert(list.end(), {base, base + k, base + k + 1});
                continue;
            }
            DVertex centre;   // attributes are affine across a face, so the average is exact
            centre.p = glm::dvec3(0.0);
            centre.n = glm::dvec3(0.0);
            centre.uv = glm::dvec2(0.0);
            for (const DVertex& d : f.v) {
                centre.p += d.p / double(count);
                centre.n += d.n / double(count);
                centre.uv += d.uv / double(count);
            }
            emit(centre);
            for (uint32_t k = 0; k < count; ++k)
                list.insert(list.end(), {base + count, base + k, base + (k + 1) % count});
        }
        out.pieces.push_back(std::move(piece));
    }
    if (out.pieces.empty()) {
        error = "every piece was smaller than 1 cubic centimetre: the shape is too small to fracture";
        return false;
    }
    return true;
}

bool fractureModel(const ModelData& model, const FractureSettings& settings, FractureResult& out, std::string& error) {
    if (model.meshes.size() != 1) {
        error = "the model has " + std::to_string(model.meshes.size()) +
                " meshes: the fracture tool takes one closed convex mesh";
        return false;
    }
    const ModelMesh& mesh = model.meshes[0];
    if (mesh.skinned()) {
        error = "the mesh is skinned: the fracture tool takes a static mesh";
        return false;
    }
    glm::mat4 place(1.0f);
    int instances = 0;
    for (const ModelNode& n : model.nodes)
        for (uint32_t m : n.meshes)
            if (m == 0) {
                place = n.world;
                ++instances;
            }
    if (instances > 1) {
        error = "the mesh is placed " + std::to_string(instances) + " times: the fracture tool takes one shape";
        return false;
    }
    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(place)));
    std::vector<FractureVertex> vertices(mesh.data.vertices.size());
    for (size_t i = 0; i < vertices.size(); ++i) {
        const Vertex& v = mesh.data.vertices[i];
        vertices[i].position = glm::vec3(place * glm::vec4(v.position, 1.0f));
        const glm::vec3 n = normalMatrix * v.normal;
        vertices[i].normal = glm::length(n) > 1e-12f ? glm::normalize(n) : glm::vec3(0, 1, 0);
        vertices[i].uv = v.uv;
    }
    if (!fractureMesh(vertices, mesh.data.indices, settings, out, error)) return false;
    if (mesh.material < model.materials.size() && !model.materials[mesh.material].name.empty())
        out.outsideMaterial = model.materials[mesh.material].name;
    return true;
}

std::vector<uint8_t> fractureGlb(const FractureResult& result) {
    std::vector<uint8_t> bin;
    std::string views, accessors, meshes, nodes, sceneNodes;
    uint32_t viewCount = 0;
    auto addView = [&](size_t offset, size_t length, bool indices) {
        if (viewCount) views += ",";
        views += "{\"buffer\":0,\"byteOffset\":" + std::to_string(offset) +
                 ",\"byteLength\":" + std::to_string(length) + ",\"target\":" + (indices ? "34963" : "34962") + "}";
        return viewCount++;
    };
    auto addAccessor = [&](uint32_t view, uint32_t componentType, size_t count, const char* type,
                           const std::string& extra) {
        if (!accessors.empty()) accessors += ",";
        accessors += "{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" + std::to_string(componentType) +
                     ",\"count\":" + std::to_string(count) + ",\"type\":\"" + type + "\"" + extra + "}";
    };
    uint32_t accessorCount = 0;
    for (size_t i = 0; i < result.pieces.size(); ++i) {
        const FracturePiece& piece = result.pieces[i];
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        for (const FractureVertex& v : piece.vertices) {
            lo = glm::min(lo, v.position);
            hi = glm::max(hi, v.position);
        }
        size_t at = bin.size();
        for (const FractureVertex& v : piece.vertices)
            for (int k = 0; k < 3; ++k) putF32(bin, v.position[k]);
        uint32_t view = addView(at, bin.size() - at, false);
        addAccessor(
            view, 5126, piece.vertices.size(), "VEC3",
            ",\"min\":[" + number(lo.x) + "," + number(lo.y) + "," + number(lo.z) + "],\"max\":[" + number(hi.x) + "," +
                number(hi.y) + "," + number(hi.z) + "]");
        const uint32_t position = accessorCount++;
        at = bin.size();
        for (const FractureVertex& v : piece.vertices)
            for (int k = 0; k < 3; ++k) putF32(bin, v.normal[k]);
        view = addView(at, bin.size() - at, false);
        addAccessor(view, 5126, piece.vertices.size(), "VEC3", "");
        const uint32_t normal = accessorCount++;
        at = bin.size();
        for (const FractureVertex& v : piece.vertices)
            for (int k = 0; k < 2; ++k) putF32(bin, v.uv[k]);
        view = addView(at, bin.size() - at, false);
        addAccessor(view, 5126, piece.vertices.size(), "VEC2", "");
        const uint32_t uv = accessorCount++;

        std::string primitives;
        const std::vector<uint32_t>* lists[2] = {&piece.outside, &piece.inside};
        for (uint32_t material = 0; material < 2; ++material) {
            if (lists[material]->empty()) continue;
            at = bin.size();
            for (uint32_t index : *lists[material]) putU32(bin, index);
            view = addView(at, bin.size() - at, true);
            addAccessor(view, 5125, lists[material]->size(), "SCALAR", "");
            const uint32_t indices = accessorCount++;
            if (!primitives.empty()) primitives += ",";
            primitives += "{\"attributes\":{\"POSITION\":" + std::to_string(position) +
                          ",\"NORMAL\":" + std::to_string(normal) + ",\"TEXCOORD_0\":" + std::to_string(uv) +
                          "},\"indices\":" + std::to_string(indices) + ",\"material\":" + std::to_string(material) +
                          "}";
        }
        const std::string name = quoted("piece_" + std::to_string(i));
        if (i) {
            meshes += ",";
            nodes += ",";
            sceneNodes += ",";
        }
        meshes += "{\"name\":" + name + ",\"primitives\":[" + primitives + "]}";
        nodes += "{\"name\":" + name + ",\"mesh\":" + std::to_string(i) + "}";
        sceneNodes += std::to_string(i);
    }
    std::string json =
        "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Shockwave player --fracture\"},\"scene\":0,"
        "\"scenes\":[{\"nodes\":[" +
        sceneNodes + "]}],\"nodes\":[" + nodes + "],\"meshes\":[" + meshes +
        "],\"materials\":[{\"name\":" + quoted(result.outsideMaterial) +
        ",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.8,0.8,0.8,1],\"metallicFactor\":0,\"roughnessFactor\":0.8}},"
        "{\"name\":\"inside\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.55,0.45,0.35,1],\"metallicFactor\":0,"
        "\"roughnessFactor\":0.9}}],\"buffers\":[{\"byteLength\":" +
        std::to_string(bin.size()) + "}],\"bufferViews\":[" + views + "],\"accessors\":[" + accessors + "]}";
    while (json.size() % 4) json += ' ';
    while (bin.size() % 4) bin.push_back(0);

    std::vector<uint8_t> glb;
    putU32(glb, 0x46546C67u);   // "glTF"
    putU32(glb, 2);
    putU32(glb, uint32_t(12 + 8 + json.size() + 8 + bin.size()));
    putU32(glb, uint32_t(json.size()));
    putU32(glb, 0x4E4F534Au);   // "JSON"
    glb.insert(glb.end(), json.begin(), json.end());
    putU32(glb, uint32_t(bin.size()));
    putU32(glb, 0x004E4942u);   // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

}   // namespace shockwave
