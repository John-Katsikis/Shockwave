#pragma once

// What a part of the scene looks like to a graph's rays and terrain lookups, as a number.

#include <Procedural/PcgExecute.h>
#include <Procedural/Random.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace shockwave::pcg {

// Rounded to the millimetre, because a rotation saved as angles comes back a hair different.
void hashRounded(PcgHash& hash, const glm::vec3& v);
void hashMatrix(PcgHash& hash, const glm::mat4& matrix);
// The heights of the terrain points in rect (x0, z0, x1, z1), and the paint with layers.
void hashTerrain(PcgHash& hash, const PcgTerrain& terrain, const glm::ivec4& rect, bool layers);
// The terrain points under x0, z0, x1, z1 metres of the world, and one more each way. Empty
// (x0 more than x1) where there are none.
glm::ivec4 terrainRect(const PcgTerrain& terrain, const glm::vec4& world);

// Reads the whole scene once; in() can be asked from any thread.
class SceneHash {
public:
    SceneHash(const PcgContext& context, const PcgProgram& program);
    // Of everything over x0, z0, x1, z1 metres: 0 when that's nowhere.
    uint64_t in(const glm::vec4& rect) const;

private:
    struct Thing {
        glm::vec4 rect;
        uint64_t hash;
    };
    std::vector<Thing> m_things;
    const std::vector<PcgTerrain>& m_terrains;
    PcgTerrainUse m_use = PcgTerrainUse::None;
};

}   // namespace shockwave::pcg
