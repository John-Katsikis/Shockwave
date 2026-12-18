#pragma once

// The offline fracture tool for simple convex shapes (DS3, docs/Destruction.md): cuts one
// closed convex mesh into Voronoi cells around seeded points and writes the pieces as a
// .glb a Destructible's `pieces` can use. Non-convex shapes stay with the artist (Blender's
// Cell Fracture). Nothing here runs in a game: player --fracture and the tests call it.

#include <Assets/Model.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace shockwave {

struct FractureSettings {
    uint32_t pieces = 8;   // seed points picked in the bounding box; those outside are dropped
    uint64_t seed = 1;   // the same seed gives the same pieces, byte for byte
};

struct FractureVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
};

// One cell: a closed convex polyhedron, as triangles of the model's surface (outside, with
// the model's normals and UVs carried through the cuts) and of the new cut faces (inside:
// flat normals, planar UVs at 1 unit per metre).
struct FracturePiece {
    std::vector<FractureVertex> vertices;
    std::vector<uint32_t> outside, inside;   // counter-clockwise triangles into vertices
    double volume = 0.0;   // cubic metres
};

struct FractureResult {
    std::vector<FracturePiece> pieces;
    uint32_t seedsInside = 0;   // seed points that landed inside the mesh
    uint32_t dropped = 0;   // cells under kMinFractureVolume
    std::string outsideMaterial = "outside";   // the model's material name, when it has one
};

constexpr double kMinFractureVolume = 1e-6;   // cubic metres: smaller cells are dropped
constexpr float kFractureConvexTolerance = 0.001f;   // metres: a vertex may sit this far in front of a face

// The single mesh of model (after its node's transform), checked closed and convex, cut
// into cells. false with a message naming the failing face or the reason otherwise.
bool fractureModel(const ModelData& model, const FractureSettings& settings, FractureResult& out, std::string& error);
// The same for a mesh given as triangles (counter-clockwise, outward).
bool fractureMesh(
    const std::vector<FractureVertex>& vertices, const std::vector<uint32_t>& indices, const FractureSettings& settings,
    FractureResult& out, std::string& error);
// Whether the triangles form one closed convex shell: every edge shared by exactly two
// triangles (positions welded at 0.1 mm) and every vertex on or behind every face's plane
// within kFractureConvexTolerance. error names the face that failed.
bool checkClosedConvex(
    const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices, std::string& error);
// The pieces as a binary glTF: one node and mesh per piece, each mesh with two primitives,
// material 0 the outside and material 1 "inside". Deterministic: the same pieces give the
// same bytes.
std::vector<uint8_t> fractureGlb(const FractureResult& result);
// Volume of a closed polyhedron given as triangles (divergence theorem); for tests.
double meshVolume(const std::vector<FractureVertex>& vertices, const std::vector<uint32_t>& indices);

}   // namespace shockwave
