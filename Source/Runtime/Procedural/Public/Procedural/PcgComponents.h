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
// layout or comments), the assets it names, and the volume's params, seed, size and place. 16 hex digits; empty
// with error when the graph doesn't compile.
std::string pcgVolumeHash(const World& world, Entity volume, std::string& error);

struct PcgBakeReport {
    size_t removed = 0, made = 0;
    std::vector<std::string> problems;   // a prefab that didn't load, say
};
// Replaces what the volume made before with result: an entity per spawn under the volume,
// with identities that stay the same while the result does. Entities put by hand under a
// generated one are kept, under the volume. Gives the volume an identity if it has none,
// and sets its bakedHash. A result that isn't ok changes nothing.
PcgBakeReport bakePcgVolume(World& world, const Assets& assets, Entity volume, const PcgResult& result);
// Removes what the volume made. Returns how many.
size_t clearPcgVolume(World& world, Entity volume);

// Generated entities whose volume isn't in the scene any more.
std::vector<Entity> pcgOrphans(const World& world);
size_t removePcgOrphans(World& world);
// After duplicating (renewPersistentIds): copies of generated entities under a copied
// volume belong to that volume, not to the original. Returns how many changed.
size_t relinkPcgGenerated(World& world, const std::vector<Entity>& entities);

}   // namespace shockwave
