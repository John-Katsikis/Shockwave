#pragma once

// Running a scene's procedural volumes (docs/Procedural.md): graphs find the ground with a
// physics world built from the scene's colliders for the occasion, as the cover bake does.
// Used by player --pcg-bake and the editor.

#include <Procedural/PcgComponents.h>

#include <memory>
#include <string>
#include <vector>

namespace shockwave {

class Assets;
class JobSystem;

// What graphs read while they run: a copy of the scene without anything volumes made, and
// physics for its rays. Doesn't refer to the world it was made from, so a run can go on in
// the background while that one changes; assets have to outlive it.
class PcgSource {
public:
    PcgSource(const World& world, const Assets& assets, JobSystem& jobs);
    ~PcgSource();
    PcgSource(const PcgSource&) = delete;
    PcgSource& operator=(const PcgSource&) = delete;

    // The context for one volume. Lives no longer than this.
    PcgContext context(Entity volume) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

struct PcgGenerateResult {
    std::vector<std::string> problems;   // "graph.swpcg:12: message", warnings too
    PcgResult run;
    PcgBakeReport bake;
    bool skipped = false;   // the volume is off
    bool ok = false;
};
// Compiles and runs a volume's graph and, unless dryRun, puts the result in world. Network
// objects it makes get keys that stay the same between bakes. On any error the world is
// left as it was.
PcgGenerateResult
generatePcgVolume(World& world, const Assets& assets, const PcgSource& source, Entity volume, bool dryRun = false);

}   // namespace shockwave
