#pragma once

// Procedural volumes in a scene, and baking what their graphs make into it.

#include <Engine/World.h>
#include <Procedural/PcgExecute.h>

#include <glm/glm.hpp>

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace shockwave {

class Assets;

// Fills its box with a .swpcg graph. Its Transform places and turns the box. Saved as the
// "PcgVolume" component. Needs a PersistentIdentity, which what it makes refers to.
struct PcgVolume {
    std::string graph;   // inside Content: "Procedural/Rocks.swpcg"
    glm::vec3 halfExtents{10.0f};   // metres, before the Transform's scale
    int seed = 1;
    std::string params;   // name=value; name=value: the graph's params, where this volume differs
    bool enabled = true;   // false: generating does nothing, and what's there stays
    std::string bakedHash;   // what the last bake was made from (pcgVolumeHash)
    float cellSize = 64.0f;   // metres, 16 to 512: a volume wider than this is made in cells (PcgCells.h)
    // AtPlay: made when a level starts and never saved, from the level's seed if it has one.
    enum class Mode { Baked, AtPlay };
    Mode mode = Mode::Baked;
};

// On every entity a volume made. Generating again removes exactly these, so nothing placed
// by hand is ever touched. Saved as "PcgGenerated".
struct PcgGenerated {
    std::string volume;   // the volume's PersistentIdentity id
};

// Registers the components, and .swpcg files with the asset graph.
void registerProceduralComponents();

// The world graphs read: a copy without anything volumes made, so a graph never stacks on
// its own last result and the order volumes are baked in doesn't matter.
World pcgSourceWorld(const World& world);

// The hash of everything a bake is made from except the scene around it: the graph (not its
// layout or comments), the assets it names, the volume's params, seed, size and place, the
// splines it names and, when it reads terrain, the heights under the volume (and the paint).
// 16 hex digits; empty with error when the graph doesn't compile.
std::string pcgVolumeHash(const World& world, const Assets& assets, Entity volume, std::string& error);
// That without the ground, for PcgExecuteOptions::cellsHash: a volume's cells look at the
// ground they stand on themselves. Empty when they can't be kept: a game's own node ran.
std::string pcgCellsHash(const World& world, const Assets& assets, Entity volume);
// Whether the volume's box is over or under any of the scene's terrain.
bool pcgOverTerrain(const World& world, const Assets& assets, Entity volume);

// The scene's terrains and foliage, as graphs read them.
std::vector<PcgTerrain> pcgTerrains(const World& world, const Assets& assets);
std::vector<PcgFoliage> pcgFoliages(const World& world, const Assets& assets);

// A foliage asset with a volume's instances put in or taken out, for the caller to publish
// (Assets::addFoliage) and save (writeFoliage).
struct PcgFoliageChange {
    std::string asset;
    std::shared_ptr<const FoliageData> data;
};

struct PcgBakeReport {
    size_t removed = 0, made = 0;
    size_t instances = 0;   // of foliage
    std::vector<PcgFoliageChange> foliage;
    std::vector<std::string> problems;   // a prefab that didn't load, say
};
// Replaces what the volume made before with result: an entity per spawn under the volume,
// with identities that stay the same while the result does. Entities put by hand under a
// generated one are kept, under the volume. Gives the volume an identity if it has none,
// and sets its bakedHash. Foliage goes to report.foliage. A result that isn't ok changes nothing.
PcgBakeReport bakePcgVolume(World& world, const Assets& assets, Entity volume, const PcgResult& result);
// Removes what the volume made. Returns how many.
size_t clearPcgVolume(World& world, Entity volume);
// The foliage assets with instances the volume with this identity made, without them.
std::vector<PcgFoliageChange> clearPcgFoliage(const Assets& assets, std::string_view volume);
size_t pcgFoliageCount(const Assets& assets, std::string_view volume);   // how many there are

// Levels terrain (its corner at corner) along a curve; rect is the points that changed, as
// applyTerrainBrush gives them. False when none did.
bool applyPcgFlatten(TerrainData& terrain, const glm::vec3& corner, const PcgFlatten& flatten, glm::ivec4& rect);
bool pcgFlattens(const PcgProgram& program);   // it has a Terrain.FlattenAlong node

// Generated entities whose volume isn't in the scene any more.
std::vector<Entity> pcgOrphans(const World& world);
size_t removePcgOrphans(World& world);
// After duplicating (renewPersistentIds): copies of generated entities under a copied
// volume belong to that volume, not to the original. Returns how many changed.
size_t relinkPcgGenerated(World& world, const std::vector<Entity>& entities);

}   // namespace shockwave
