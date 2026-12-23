#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace editor {

// The editor's own settings, per user rather than per project: recent projects, the UI
// theme, viewport and snapping choices. Kept in the user's config folder
// ($XDG_CONFIG_HOME/shockwave/editor.swprefs, usually ~/.config/shockwave) as commented
// key = value lines, so it can be read and edited by hand.
struct Preferences {
    std::vector<std::string> recentProjects;   // .swproject paths, most recent first
    std::vector<std::string> recentScenes;   // .swscene paths, most recent first
    bool reopenLastProject = true;

    std::string theme;   // a .swtheme path; empty uses the project's theme
    bool detachablePanels = true;   // panels can be dragged out of the main window (applies at startup)
    bool vsync = true;
    float frameLimit = 0.0f;   // the editor's own frame cap, fps; 0 = none
    bool lowLatency = false;
    float renderScale = 1.0f;
    std::string renderer = "vulkan";   // the renderer plugin (Build > Renderer)
    std::string gpu;   // the GPU to render on, by name or number; empty picks automatically
    bool autoReloadGameCode = true;   // reload the game module whenever it's rebuilt
    bool autoReloadRenderer = true;   // reload the renderer plugin whenever it's rebuilt
    int shadowQuality = 3;   // shockwave::ShadowQuality: 0 off .. 4 ultra
    // As spelled in .swgraphics (docs/GraphicsSchema.md).
    std::string antiAliasing = "none";
    std::string bloomQuality = "high";
    std::string ambientOcclusion = "off";
    std::string contactShadows = "off";   // V4
    std::string reflectionsQuality = "off";   // V1
    float motionBlur = 0.0f;   // V3: 0..1
    bool depthOfField = true;   // V2: scenes' post-process profiles may blur
    float bloomScale = 1.0f;
    float masterVolume = 1.0f;

    float cameraSpeed = 8.0f;
    float fieldOfView = 70.0f;   // degrees
    bool showGrid = true;
    bool showStats = false;
    bool showCameraIcons = true;
    bool playFromSceneCamera = true;   // Play looks through the scene's Camera

    bool snap = false;
    float snapMove = 0.5f;   // units
    float snapRotate = 15.0f;   // degrees
    float snapScale = 0.1f;

    int autosaveMinutes = 5;   // 0 turns autosave off
    // TW4 (docs/TeamWorkflow.md#locking): "none", or "git" for status marks and Git LFS
    // locks on Content tiles. Off by default.
    std::string sourceControl = "none";
    // TW1 (docs/TeamWorkflow.md#identities): every entity made in the editor gets a
    // PersistentIdentity, so links to it are "@<id>" and survive merges. On by default.
    bool identityForNewEntities = true;
    // PG4 (docs/Procedural.md#terrain-and-foliage): generate the volumes a terrain stroke puts
    // out of date again as soon as it ends. Off by default: the Terrain window has a button.
    bool pcgRegenerateAfterSculpt = false;
    // TW6 (docs/TeamWorkflow.md#shared-texture-cache): a folder the team shares compressed
    // textures through; empty uses SHOCKWAVE_SHARED_CACHE, and with neither it's off. Writing
    // to it is off for people (the build machine turns it on).
    std::string sharedCache;
    bool sharedCacheWrite = false;

    void addRecentProject(const std::string& path);
    void addRecentScene(const std::string& path);
};

// Where preferences live on this machine.
std::filesystem::path defaultPreferencesPath();
// A missing file isn't an error: the defaults stay.
bool loadPreferences(const std::filesystem::path& path, Preferences& prefs, std::string& error);
bool savePreferences(const std::filesystem::path& path, const Preferences& prefs, std::string& error);

}   // namespace editor
