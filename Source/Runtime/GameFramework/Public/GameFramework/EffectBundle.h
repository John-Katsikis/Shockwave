#pragma once

// Effect bundles (PT4, docs/EffectBundles.md): one file says everything a moment needs, and
// one call plays it: particles, a flash of light, a sound, a mark on the surface, a camera
// shake and a noise the AI hears.
//
//     swfx 1
//     particles Effects/explosion_small.efkefc scale 1.0
//     light color 1.0 0.7 0.35 intensity 40 range 9 time 0.18 fade 0.12
//     light_offset 0 0.4 0
//     sound Audio/Explosions/small_01.ogg volume 1.0 pitch_random 0.08
//     sound Audio/Explosions/small_02.ogg volume 1.0 pitch_random 0.08   # one is picked
//     decal Decals/scorch.swmaterial size 1.6 life 45
//     shake trauma 0.5 radius 12
//     noise radius 40
//
//     playBundle(game, "Effects/explosion_small.swfx", {.position = hit.point, .normal = hit.normal});
//
// A bundle is presentation: nothing is sent over the network. The game plays it from the
// events every machine already gets; a listen host decides once per shot with
// PresentationDedup (Multiplayer/PresentationDedup.h), as for tracers and impacts.

#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <glm/vec3.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct GameContext;

struct BundleParticles {
    std::string path;   // a particle effect in Content
    float scale = 1.0f;
    int line = 0;
};
struct BundleLight {
    glm::vec3 color{1.0f};
    float intensity = 10.0f;   // at the peak
    float range = 6.0f;   // metres
    float time = 0.1f;   // seconds at the peak
    float fade = 0.1f;   // seconds from the peak to nothing
    int line = 0;
};
struct BundleSound {
    std::string path;   // an audio clip in Content
    float volume = 1.0f;
    float pitchRandom = 0.0f;   // the pitch varies up to this much either way (0.08: 8%)
    int line = 0;
};
struct BundleDecal {
    std::string path;   // a .swmaterial in Content
    float size = 0.5f;   // metres across
    float life = 30.0f;   // seconds; it fades over the last 2. 0 lasts until removed
    int line = 0;
};
struct BundleShake {
    float trauma = 0.3f;   // added to the primary camera's CameraShake within a third of radius
    float radius = 10.0f;   // metres; none at or past it
    int line = 0;
};
struct BundleNoise {
    float radius = 20.0f;   // metres the AI hears it from (game.ai().reportNoise)
    int line = 0;
};

inline constexpr size_t kMaxBundleParticles = 4;
inline constexpr size_t kMaxBundleSounds = 8;

struct EffectBundle {
    std::vector<BundleParticles> particles;
    std::optional<BundleLight> light;
    glm::vec3 lightOffset{0.0f};   // from the position, along the bundle's up (the normal)
    std::vector<BundleSound> sounds;   // one is picked per play
    std::optional<BundleDecal> decal;
    std::optional<BundleShake> shake;
    std::optional<BundleNoise> noise;
    // PT6: how its particles are played (Effects::PlayOptions).
    int priority = 1;
    float maxDistance = 0.0f;
    float bounds = 0.0f;
    bool lowRes = false;   // PT7b: low_res 1, its smoke may draw at half resolution
};

// Strict: every problem is reported, with its line (codes BundleHeader, BundleSyntax,
// BundleRange, BundleTooMany) and any fails. `file` is the name problems show.
bool parseEffectBundle(
    std::string_view text, const std::string& file, EffectBundle& out, std::vector<Diagnostic>& problems);
bool readEffectBundle(
    const std::filesystem::path& path, const std::string& file, EffectBundle& out, std::vector<Diagnostic>& problems);
// The Content paths it names that aren't there (BundleMissingFile, an error each).
void checkEffectBundleFiles(
    const EffectBundle& bundle, const std::filesystem::path& contentRoot, const std::string& file,
    std::vector<Diagnostic>& problems);
// The file's reference, as Markdown (player --effect-bundle-schema), from the parser's table.
std::string effectBundleSchemaText();
// The asset graph's provider for .swfx (the files a bundle names), so cooks follow it.
void registerEffectBundleAssets();

// Which of a bundle's sounds a play picks, and its pitch: the same seed, the same choice.
struct BundleSoundChoice {
    int index = -1;   // -1: the bundle has none
    float pitch = 1.0f;
};
BundleSoundChoice chooseBundleSound(const EffectBundle& bundle, uint32_t seed);
// The trauma a shake adds at `distance` metres: all of it within a third of the radius,
// falling linearly to none at the radius.
float bundleShakeTrauma(const BundleShake& shake, float distance);

// What Play uses, set by the player and editor from the project before Play (tests set
// them directly).
struct EffectBundleSettings {
    std::filesystem::path contentRoot;   // empty: the engine's Content folder
    uint32_t maxLights = 8;   // the project's effect_lights; 0: no flashes
};
EffectBundleSettings& effectBundleSettings();

// Bundles read once and kept, read again when the file changes (hot reload). Null when it
// can't be read or has problems (logged once per change).
std::shared_ptr<const EffectBundle> findEffectBundle(const std::filesystem::path& contentRoot, std::string_view path);
void clearEffectBundles();

struct BundlePlay {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};   // for the decal, and the particles' and light's up
    float scale = 1.0f;   // multiplies the particles' scale and the decal's size
    Entity source{};   // who caused it, for the AI's noise
    int team = -1;   // the source's team for the noise (agents of other teams hear it)
    Entity receiver{};   // what the decal sticks to, if anything
    uint32_t seed = 0;   // picks the sound and pitch; same seed, same choice
    int priority = -1;   // the particles' priority, 0 to 2 (PT6); -1: the bundle's
};
// Plays everything in the bundle (a Content path, as Effects/boom.swfx). Presentation only:
// safe on a network client. False when the bundle can't be read. Changes the world's
// structure (flash and decal entities): call it outside the schedule or from an exclusive
// system, as spawnImpact.
bool playBundle(GameContext& game, std::string_view bundle, const BundlePlay& play);
bool playBundle(GameContext& game, const EffectBundle& bundle, const BundlePlay& play);

}   // namespace shockwave
