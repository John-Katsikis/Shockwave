#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <string_view>

namespace shockwave {
// A game project: a folder holding a .swproject manifest (see docs/Projects.md),
// its assets and scenes. Paths resolve against the manifest, never the process
// working directory.
//
//   MyGame/
//     MyGame.swproject      name, game module, startup scene, runtime settings
//     Content/              images and models; scenes name them relative to here
//     Scenes/               .swscene files
//     Source/               the game module's C++ (optional)
//     Saved/                per-user editor state, autosaves, screenshots; not versioned
struct Project {
    std::filesystem::path file, root, startupScene, assetFolder, sceneFolder, theme;
    // The game circuit (docs/Circuits.md): a .swcircuit inside the assets folder that runs
    // for the whole game, alongside the C++ GameMode. Empty for none (game_circuit).
    std::filesystem::path gameCircuit;
    // The level catalog (docs/Levels.md): a .swlevels file in the project (levels). Empty:
    // the startup scene is the only level.
    std::filesystem::path levelCatalog;
    std::string name, gameModule;
    double tickRate = 60;
    int width = 1280, height = 720;
    bool vsync = true;
    double frameLimit = 0;   // frames per second, 0 = no cap beyond vsync
    // Asset optimisation (docs/Optimisation.md). A .swimport file next to an asset
    // overrides the first two for it.
    std::string textureCompression = "high";   // high, small or off (texture_compression)
    // Which importer reads .fbx models (fbx_importer, docs/Assets.md): auto, sdk or assimp.
    // A .swimport file next to a model overrides it too.
    std::string fbxImporter = "auto";
    // What the player imports (docs/AssetResidency.md): "all" at start, or "levels", each
    // level's assets when it needs them, unloaded when no level holds them (asset_loading).
    std::string assetLoading = "all";
    // "staged" (the default): a level change takes two frames, so a loading screen shows
    // and the travel can be cancelled before the current level ends. "instant": all in one
    // frame, as before S05 (level_travel, docs/LevelLifetime.md).
    std::string levelTravel = "staged";
    // Pipeline warm-up (S10, docs/ReleaseTier.md): glass and skin pipelines are built when
    // their materials load. false builds them at first draw, as before S10.
    bool pipelineWarmup = true;
    // AI (docs/AI.md): ai_enabled turns the AI module off for the whole game;
    // ai_rays_per_tick caps sight rays in a fixed tick, 0..4096; ai_queries_per_tick caps
    // cover and position searches (AI3), 0..256.
    bool aiEnabled = true;
    int aiRaysPerTick = 64;
    int aiQueriesPerTick = 4;
    int aiAttackTokens = 2;   // agents that may shoot at one target at once (AI4), 0..64
    // Match recording (RP1, docs/Replays.md): "off" never constructs a replay writer;
    // "manual" records only when asked (player --record-replay, editor Record button);
    // "always" records every hosted match into Saved/Replays/.
    std::string replayRecording = "off";
    // Kill cam (RP3, docs/Replays.md#kill-cam): seconds of recent match kept in memory on
    // every network peer; 0 turns kill cams off. 0 to 15.
    int killCamSeconds = 6;
    // Effect bundles' light flashes (PT4, docs/EffectBundles.md): at most this many at once,
    // 0 to 64; 0 turns them off (the rest of each bundle still plays).
    int effectLights = 8;
    // The particle pool (PT6, docs/Effects.md#budget): most particles alive at once across
    // every effect, 1000 to 100000.
    int maxParticles = 20000;
    // The game's own keys (docs/Projects.md#game-keys): lines named <game_module>_<name>, such
    // as arena_smart_bots, kept in file order for the game (GameContext::gameKey). Any other
    // unknown key is an error, so a mistyped engine key is still caught.
    std::vector<std::pair<std::string, std::string>> gameKeys;
    // Presentation physics (PX1, cosmetic_bodies, docs/Physics.md): the most debris and
    // ragdoll bodies at once, 0..4096. 0 turns cosmetic physics off.
    int cosmeticBodies = 256;
    // The application's own screens (app_shell, docs/AppShell.md): "off", "all", or which
    // of menu, level_select, pause, loading and error are on. Loading and error by default.
    std::string appShell = "loading error";
    // The language the game is written in (default_language, docs/Localization.md): text a
    // locale doesn't have falls back to it.
    std::string defaultLanguage = "en";
    // The game's save data schema (save_schema, docs/SaveGames.md#compatibility): raise it
    // when what the game keeps in saves changes meaning; older saves are then migrated
    // by the game, and newer ones refused.
    int saveSchema = 1;
    // Authored entities with a PersistentIdentity that were destroyed stay destroyed when
    // their level is entered again (remember_destroyed, docs/SaveGames.md).
    bool rememberDestroyed = true;
    int meshLods = 4;   // simpler levels of detail per mesh, 0..7 (mesh_lods)
    double lodErrorPixels = 1.0;   // how far a level may stray on screen, 0 = always full detail (lod_error_pixels)
    bool lowLatency = false;   // wait for each frame to reach the screen before the next (Engine::setLowLatency)
    int shadowQuality = 3;   // 0 off, 1 low, 2 medium, 3 high, 4 ultra (Renderer's ShadowQuality)
    std::string renderer = "vulkan";   // the renderer plugin the player starts with
    bool audioHrtf = true;   // spatial audio for headphones (HRTF); false pans for speakers
    bool audioHrtfHigh = true;   // HRTF quality: high (bilinear) or low (nearest)

    std::filesystem::path statePath() const { return root / "Saved"; }
    // Project-relative with forward slashes ("Scenes/main.swscene"); paths outside the
    // project come back absolute.
    std::string relative(const std::filesystem::path& path) const;
    // gameCircuit as circuits name it, inside the assets folder ("Circuits/Game.swcircuit");
    // empty when there's none.
    std::string gameCircuitPath() const;
};
// "off", "low", "medium", "high", "ultra" for 0..4; parse returns -1 for anything else.
const char* shadowQualityName(int quality);
int parseShadowQuality(const std::string& name);

// Strict versioned manifest. Failure leaves the destination unchanged.
bool loadProject(const std::filesystem::path& path, Project& project, std::string& error);
// Writes the manifest (through a temporary file, so a crash can't leave half of one).
bool saveProject(const Project& project, std::string& error);

// The manifest a path belongs to: the path itself if it's a .swproject, the one in it
// if it's a folder (the first by name if there are several), or else the nearest one in a folder
// above, so a scene file finds its project.
std::optional<std::filesystem::path> findProjectFile(const std::filesystem::path& path);

// Lays out a new project in folder (created if needed): <Name>.swproject (the name
// without spaces or punctuation), Content/, Scenes/ and a .gitignore for Saved/. The
// startup scene is Scenes/main.swscene;
// writing it is up to the caller, since loadProject wants it to exist. Refuses a folder
// that already holds a project.
bool createProject(
    const std::filesystem::path& folder, const std::string& name, const std::string& gameModule, Project& project,
    std::string& error);

// Complete independent C++ starter, shared by the editor hub and player --new-project.
// Refuses nonempty destinations; reads all template files before writing anything.
// gameModule must contain only lowercase ASCII letters, digits and underscores,
// starting with a letter. templateFolder is the installed templates/Blank directory.
// libraries: folders copied into the new project's Content, from the installed templates/Effects
// (PT5, docs/EffectLibrary.md) and templates/Procedural (PG6, docs/Procedural.md).
bool createGameProject(
    const std::filesystem::path& folder, const std::string& name, const std::string& gameModule,
    const std::filesystem::path& templateFolder, Project& project, std::string& error,
    const std::vector<std::filesystem::path>& libraries = {});
// Stable default module id derived from the project name, prefixed with "project_".
std::string projectModuleId(std::string_view name);
}   // namespace shockwave
