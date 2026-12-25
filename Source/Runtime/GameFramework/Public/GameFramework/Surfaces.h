#pragma once

// Impacts by surface (DS1, docs/Surfaces.md): one table, Config/Surfaces.swsurfaces, says
// what a hit on each kind of surface leaves (a decal), shows (an effect) and sounds like.
//
//     swsurfaces 1
//     surface default decal Decals/bullet_generic.swmaterial size 0.08 life 20 effect Effects/impact_dust.efkefc
//     surface metal   decal Decals/bullet_metal.swmaterial size 0.06 life 30 sound Audio/Impacts/metal.wav
//
//     spawnImpact(game, hit.point, hit.normal, surfaceAt(game.world, assets, hit.entity));
//
// Which surface a hit is comes from Engine/Surfaces.h (PhysicsSurface, then the material's
// `surface`). An impact is presentation: on a client it runs from the shot event the game
// already gets, on the host and offline where the shot is resolved; call it once per shot
// (a listen host's PresentationDedup decides that, as it does for tracers). Without a table
// file it does nothing, so a game can turn impacts off by leaving the file out.

#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <glm/vec3.hpp>

#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct GameContext;
class Assets;

// One row: what a hit on this surface makes. Every part is optional.
struct SurfaceResponse {
    std::string name;
    std::string decal;   // a .swmaterial in Content; empty: no mark
    float size = 0.08f;   // metres across the mark
    float life = 20.0f;   // seconds the mark stays (it fades over the last 2)
    std::string effect;   // a particle effect in Content
    std::string sound;   // an audio clip in Content
    // An effect bundle (.swfx, PT4) played instead of the decal, effect and sound when set.
    std::string bundle;
    int line = 0;   // where it was defined
};

struct SurfaceTable {
    std::vector<SurfaceResponse> surfaces;
    bool loaded = false;   // a file was read: without one, impacts do nothing
    // The row for a surface; one not in the table is "default" (and warns once per name).
    // Null when there's no default either.
    const SurfaceResponse* find(std::string_view surface) const;
    const SurfaceResponse* exact(std::string_view surface) const;   // no fallback, no warning
    size_t warnings() const { return m_warned->size(); }   // unknown names warned about so far

private:
    mutable std::shared_ptr<std::set<std::string, std::less<>>> m_warned =
        std::make_shared<std::set<std::string, std::less<>>>();
};

// Config/Surfaces.swsurfaces under the project root.
std::filesystem::path surfaceTablePath(const std::filesystem::path& projectRoot);
// Strict: every problem is reported (codes SurfacesHeader, SurfacesSyntax, SurfacesRange,
// SurfacesDuplicate) and any fails. `file` is the name problems show.
bool parseSurfaces(
    std::string_view text, const std::string& file, SurfaceTable& out, std::vector<Diagnostic>& problems);
// The project's table. True with an empty, not-loaded table when there's no file.
bool loadSurfaces(const std::filesystem::path& projectRoot, SurfaceTable& out, std::vector<Diagnostic>& problems);
// What the table names that isn't in Content (SurfacesMissingFile, an error each).
void checkSurfaceFiles(
    const SurfaceTable& table, const std::filesystem::path& contentRoot, const std::string& file,
    std::vector<Diagnostic>& problems);
// The asset graph's provider for .swsurfaces (the decals, effects and sounds a table
// names), so cooks and --asset-dependencies follow it. Safe to call more than once.
void registerSurfaceAssets();
// The file's reference, as Markdown (player --surface-schema).
std::string surfaceSchemaText();

// The table Play uses: the player and the editor load it from the project before Play,
// tests set it directly. Empty (not loaded) by default: impacts off.
SurfaceTable& projectSurfaces();

struct ImpactOptions {
    float scale = 1.0f;   // multiplies the mark's size and the effect's
    Entity receiver{};   // what was hit: the mark sticks to it and goes with it
    bool gore = true;   // false skips the effect and sound of the flesh surface (a player's setting)
};
// The decal (facing out along the normal, with a DecalLifetime), the effect and the sound
// for a hit at `point` on `surface`; a row with a bundle plays that instead (its decal
// isn't returned). Returns the decal entity, or null when the row has none or there's no
// table. Changes the world's structure: call it outside the schedule
// or from an exclusive system.
Entity spawnImpact(
    GameContext& game, const glm::vec3& point, const glm::vec3& normal, std::string_view surface,
    const ImpactOptions& options = {});
inline Entity
spawnImpact(GameContext& game, const glm::vec3& point, const glm::vec3& normal, std::string_view surface, float scale) {
    ImpactOptions o;
    o.scale = scale;
    return spawnImpact(game, point, normal, surface, o);
}

}   // namespace shockwave
