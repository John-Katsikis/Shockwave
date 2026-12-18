// The fracture tool (DS3, docs/Destruction.md): a unit cube into 8 pieces whose volumes sum
// to 1 and are each closed and convex; the same seed gives the same bytes; a concave L-shape
// and an open box are refused with a message; the .glb loads back with a node per piece.
#include <Assets/Fracture.h>
#include <Assets/Model.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace shockwave;

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++failures;
}

// A box from lo to hi, four vertices a face (its own normal and UVs), outward triangles.
void addBox(std::vector<FractureVertex>& v, std::vector<uint32_t>& idx, glm::vec3 lo, glm::vec3 hi, int skipFace = -1) {
    const glm::vec3 c[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z},
                            {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
    const int faces[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}};
    const glm::vec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
    for (int f = 0; f < 6; ++f) {
        if (f == skipFace) continue;
        const uint32_t base = uint32_t(v.size());
        const glm::vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (int k = 0; k < 4; ++k) v.push_back({c[faces[f][k]], normals[f], uvs[k]});
        idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
}

std::vector<glm::vec3> positions(const FracturePiece& p) {
    std::vector<glm::vec3> out;
    for (const auto& v : p.vertices) out.push_back(v.position);
    return out;
}

}   // namespace

int main() {
    std::vector<FractureVertex> cube;
    std::vector<uint32_t> cubeIndices;
    addBox(cube, cubeIndices, glm::vec3(-0.5f), glm::vec3(0.5f));

    std::string error;
    check(checkClosedConvex(positions({cube, {}, {}, 0}), cubeIndices, error), "the unit cube is closed and convex");

    FractureSettings settings;
    settings.pieces = 8;
    settings.seed = 7;
    FractureResult result;
    const bool cut = fractureMesh(cube, cubeIndices, settings, result, error);
    check(cut, "a unit cube cuts into pieces" + (cut ? "" : ": " + error));
    check(
        result.pieces.size() == 8,
        "8 seeds inside a cube give 8 pieces (" + std::to_string(result.pieces.size()) + ")");
    double total = 0;
    bool allConvex = true, volumesAgree = true, bothMaterials = true;
    for (size_t i = 0; i < result.pieces.size(); ++i) {
        const FracturePiece& p = result.pieces[i];
        total += p.volume;
        std::vector<uint32_t> all = p.outside;
        all.insert(all.end(), p.inside.begin(), p.inside.end());
        std::string why;
        if (!checkClosedConvex(positions(p), all, why)) {
            allConvex = false;
            std::printf("     piece %zu: %s\n", i, why.c_str());
        }
        volumesAgree = volumesAgree && std::abs(meshVolume(p.vertices, all) - p.volume) < 1e-6;
        bothMaterials = bothMaterials && !p.inside.empty();
    }
    char sum[64];
    std::snprintf(sum, sizeof(sum), "%.8f", total);
    check(std::abs(total - 1.0) < 1e-4, std::string("the pieces' volumes sum to 1 (") + sum + ")");
    check(allConvex, "every piece is closed and convex");
    check(volumesAgree, "each piece's triangles hold its volume");
    check(bothMaterials, "every piece has cut (inside) faces");

    // Many seeds and counts, on the cube and on a slanted octahedron: always closed, convex
    // pieces that fill the shape.
    std::vector<FractureVertex> octa;
    std::vector<uint32_t> octaIndices;
    {
        const glm::vec3 p[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1.3f, 0}, {0, -1.3f, 0}, {0, 0, 0.7f}, {0, 0, -0.7f}};
        const int tris[8][3] = {{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}};
        for (const auto& t : tris) {
            const glm::vec3 n = glm::normalize(glm::cross(p[t[1]] - p[t[0]], p[t[2]] - p[t[0]]));
            for (int k = 0; k < 3; ++k) {
                octaIndices.push_back(uint32_t(octa.size()));
                octa.push_back({p[t[k]], n, glm::vec2(p[t[k]].x, p[t[k]].y)});
            }
        }
    }
    const double octaVolume = meshVolume(octa, octaIndices);
    int sweepBad = 0, sweepRuns = 0;
    for (int shape = 0; shape < 2; ++shape)
        for (uint64_t seed = 1; seed <= 12; ++seed)
            for (uint32_t pieces : {2u, 5u, 13u, 24u}) {
                FractureSettings s;
                s.seed = seed;
                s.pieces = pieces;
                FractureResult r;
                std::string why;
                const auto& v = shape ? octa : cube;
                const auto& idx = shape ? octaIndices : cubeIndices;
                if (!fractureMesh(v, idx, s, r, why)) {
                    if (why.find("no seed point") == std::string::npos) ++sweepBad;
                    continue;
                }
                ++sweepRuns;
                double sumVolume = 0;
                for (const FracturePiece& p : r.pieces) {
                    std::vector<uint32_t> all = p.outside;
                    all.insert(all.end(), p.inside.begin(), p.inside.end());
                    sumVolume += p.volume;
                    if (!checkClosedConvex(positions(p), all, why)) {
                        ++sweepBad;
                        std::printf(
                            "     shape %d seed %llu pieces %u: %s\n", shape, (unsigned long long)seed, pieces,
                            why.c_str());
                    }
                }
                if (std::abs(sumVolume - (shape ? octaVolume : 1.0)) > 1e-4) ++sweepBad;
            }
    check(
        sweepBad == 0 && sweepRuns > 80,
        "96 cuts of a cube and an octahedron: closed convex pieces that fill the shape (" + std::to_string(sweepRuns) +
            " ran)");

    const std::vector<uint8_t> first = fractureGlb(result);
    FractureResult again;
    fractureMesh(cube, cubeIndices, settings, again, error);
    check(fractureGlb(again) == first, "the same seed gives byte-identical output");
    settings.seed = 8;
    fractureMesh(cube, cubeIndices, settings, again, error);
    check(fractureGlb(again) != first, "another seed gives other pieces");

    settings.pieces = 1;
    fractureMesh(cube, cubeIndices, settings, again, error);
    check(
        again.pieces.size() == 1 && again.pieces[0].inside.empty() && std::abs(again.pieces[0].volume - 1.0) < 1e-9,
        "one piece is the whole cube, uncut");

    // An L: two boxes side by side make a notch, so a face has a vertex in front of it.
    std::vector<FractureVertex> l;
    std::vector<uint32_t> lIndices;
    addBox(l, lIndices, {0, 0, 0}, {2, 1, 1});
    addBox(l, lIndices, {0, 1, 0}, {1, 2, 1});
    error.clear();
    settings.pieces = 8;
    const bool lCut = fractureMesh(l, lIndices, settings, again, error);
    std::printf("     L-shape: %s\n", error.c_str());
    check(!lCut && !error.empty(), "an L-shape is refused with a message");
    // A proper L (one closed shell, no internal faces): the convexity check names the face.
    const std::vector<glm::vec3> lp = {{0, 0, 0}, {2, 0, 0}, {2, 1, 0}, {1, 1, 0}, {1, 2, 0}, {0, 2, 0},
                                       {0, 0, 1}, {2, 0, 1}, {2, 1, 1}, {1, 1, 1}, {1, 2, 1}, {0, 2, 1}};
    std::vector<uint32_t> li = {0, 2, 1, 0, 3, 2, 0, 5, 3, 3, 5, 4, 6, 7, 8, 6, 8, 9, 6, 9, 11, 9, 10, 11};
    for (uint32_t i = 0; i < 6; ++i) {   // the walls round the outline
        const uint32_t j = (i + 1) % 6;
        li.insert(li.end(), {i, j, j + 6, i, j + 6, i + 6});
    }
    error.clear();
    const bool lClosed = checkClosedConvex(lp, li, error);
    std::printf("     closed L: %s\n", error.c_str());
    check(
        !lClosed && error.find("isn't convex") != std::string::npos && error.find("face ") == 0,
        "a closed L-shape is refused, naming the face");

    std::vector<FractureVertex> open;
    std::vector<uint32_t> openIndices;
    addBox(open, openIndices, glm::vec3(-0.5f), glm::vec3(0.5f), 3);
    error.clear();
    std::vector<glm::vec3> openPositions;
    for (const auto& v : open) openPositions.push_back(v.position);
    check(
        !checkClosedConvex(openPositions, openIndices, error) && error.find("isn't closed") != std::string::npos,
        "an open box is refused: " + error);

    // The file loads back: a node per piece, each with its outside and inside meshes.
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "shockwave-fracture-test.glb";
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(first.data()), std::streamsize(first.size()));
    }
    ModelData model;
    const bool loaded = loadModel(file, model, error);
    check(loaded, "the .glb loads" + (loaded ? "" : ": " + error));
    size_t pieceNodes = 0, twoMeshes = 0;
    for (const ModelNode& n : model.nodes)
        if (!n.meshes.empty()) {
            ++pieceNodes;
            twoMeshes += n.meshes.size() == 2;
        }
    check(pieceNodes == 8 && twoMeshes == 8, "it has 8 piece nodes, each with an outside and an inside mesh");
    bool inside = false;
    for (const ModelMaterial& m : model.materials) inside = inside || m.name == "inside";
    check(inside, "the cut faces use the \"inside\" material");
    // fractureModel takes the loaded single mesh, after its node.
    ModelData single;
    single.meshes.resize(1);
    for (const auto& v : cube) {
        Vertex x;
        x.position = v.position;
        x.normal = v.normal;
        x.uv = v.uv;
        single.meshes[0].data.vertices.push_back(x);
    }
    single.meshes[0].data.indices = cubeIndices;
    ModelNode node;
    node.world = glm::mat4(2.0f);
    node.world[3][3] = 1.0f;
    node.meshes = {0};
    single.nodes.push_back(node);
    settings.seed = 3;
    error.clear();
    const bool scaled = fractureModel(single, settings, again, error);
    double scaledVolume = 0;
    for (const auto& p : again.pieces) scaledVolume += p.volume;
    check(scaled && std::abs(scaledVolume - 8.0) < 1e-3, "a model's node scale is applied (2x cube: 8 m3)");
    single.meshes.push_back(single.meshes[0]);
    check(
        !fractureModel(single, settings, again, error) && error.find("2 meshes") != std::string::npos,
        "a model with two meshes is refused");
    std::filesystem::remove(file);

    std::printf("%s\n", failures ? "fracture: FAILED" : "fracture: ok");
    return failures ? 1 : 0;
}
