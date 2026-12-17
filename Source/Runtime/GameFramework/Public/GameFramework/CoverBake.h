#pragma once

// Baking a scene's AI cover (AI3, docs/AI.md#cover-and-positions): the navigation mesh for
// the scene's inputs (the cached one, or a fresh bake) and a physics world built from its
// colliders for the rays. Used by player --bake-cover and the editor's Navigation panel.

#include <AI/AITactics.h>

#include <cstdint>
#include <string>
#include <vector>

namespace shockwave {

class Assets;
class JobSystem;
class World;

struct CoverBakeResult {
    std::vector<AICover> points;
    uint64_t navMeshHash = 0;   // the mesh they were baked from
    int crouch = 0, standing = 0;
    double ms = 0;
};

// Reads the world (it isn't changed). False with error when the scene has no navigation or
// the mesh doesn't bake.
bool bakeCover(World& world, JobSystem& jobs, const Assets* assets, CoverBakeResult& out, std::string& error);

}   // namespace shockwave
