#pragma once

#include "FileWatch.h"
#include "PackageWindow.h"
#include "Preferences.h"
#include "LevelsPanel.h"
#include "ReleaseWindow.h"
#include "SceneTemplates.h"
#include "SourceControl.h"

#include <Assets/AssetFolder.h>
#include <Audio/Audio.h>
#include <Core/Log.h>
#include <Engine/BakedLighting.h>
#include <Engine/ReflectionProbes.h>
#include <Engine/SceneMerge.h>
#include <Engine/Engine.h>
#include <GameFramework/AssetMove.h>
#include <GameFramework/GameModule.h>
#include <GameFramework/GameModuleLibrary.h>
#include <Multiplayer/NetworkSettings.h>
#include <Multiplayer/OnlineMatch.h>
#include <Network/NetworkCapture.h>
#include <GameFramework/LevelAssets.h>
#include <GameFramework/LevelHost.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/ReplayLibrary.h>
#include <Effects/Effects.h>
#include <Engine/PostProcess.h>
#include <Animation/AnimationWorld.h>
#include <GameUI/GameUI.h>
#include <Navigation/Navigation.h>
#include <Physics/Physics.h>
#include <Procedural/PcgComponents.h>
#include <Procedural/PcgNodes.h>
#include <Projects/Project.h>
#include <Sequencer/SequenceEdit.h>
#include <SteamServices/SteamServices.h>

#include <imgui.h>
#include <ImGuizmo.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace editor {

SW_LOG_CATEGORY(LogEditor);

// Drag and drop payloads between panels. Meshes and textures travel by asset name.
inline constexpr const char* kEntityPayload = "SW_ENTITY";
inline constexpr const char* kMeshPayload = "SW_MESH";
inline constexpr const char* kModelPayload = "SW_MODEL";
inline constexpr const char* kAudioPayload = "SW_AUDIO";
inline constexpr const char* kTexturePayload = "SW_TEXTURE";
inline constexpr const char* kUIDocumentPayload = "SW_UI_DOCUMENT";
inline constexpr const char* kPrefabPayload = "SW_PREFAB";   // path inside Content
inline constexpr const char* kCircuitPayload = "SW_CIRCUIT";   // path inside Content
inline constexpr const char* kMaterialPayload = "SW_MATERIAL";   // path inside Content
inline constexpr const char* kPcgGraphPayload = "SW_PCG_GRAPH";   // path inside Content (PG2)
inline constexpr const char* kMaterialGraphPayload = "SW_MATERIAL_GRAPH";   // path inside Content (W4)
// Labels for shockwave::ShadowQuality, indexed by its value.
inline constexpr const char* kShadowQualityNames[] = {"Off", "Low", "Medium", "High", "Ultra"};

struct EditorOptions {
    std::string path;   // project folder, .swproject or .swscene; empty: last project
    Preferences prefs;
    std::filesystem::path prefsPath;   // where prefs are saved back
    std::string assetFolder;   // --assets: imported instead of the project's assets
    std::string contentFolder;   // --content-folder: inside project Content
    bool showPreferences = false;   // --preferences: open settings on startup
    bool showGraphicsGuide = false;   // --graphics-guide: open the implementation guide
    bool showNetwork = false;   // --network: open the Network window
    bool showLighting = false;   // --lighting: open the Lighting window
    bool showRelease = false;   // --release: open Project > Release readiness
    bool showLevels = false;   // --levels: open Project > Levels
    bool showResidency = false;   // --residency: open Window > Resource residency
    bool showRuntimeFlow = false;   // --runtime-flow: open Window > Runtime flow
    bool showDiagnostics = false;   // --diagnostics: open Window > Diagnostics
    bool showPlayerSettings = false;   // --player-settings: open Window > Player Settings
    // --preview-language / --preview-ui-scale: Player Settings previews to start with.
    std::optional<std::string> previewLanguage;
    float previewUiScale = 0;
    bool focusContent = false;   // startup tab selection for CLI previews
    std::string theme;   // --theme: wins over the project's and the preferences' theme
    int selectOnStart = -1;   // entity to select at startup, in scene order (screenshots, tests)
    bool playOnStart = false;   // press Play straight away (tests)
    // --level-cycles N (tests, docs/LevelLifetime.md): Play, travel to another level and
    // Stop, N times, then check the authored scene, undo, selection and camera are as they
    // were; exit 1 if not.
    int levelCycles = 0;
    // --level-authoring (tests, docs/Levels.md#authoring-in-the-editor): with the Levels
    // window's own actions, add a new level, place a spawn, exit and checkpoint in it, save,
    // duplicate the entry's next level, then Validate and print the findings by kind; exit 1
    // on any error.
    bool levelAuthoring = false;
    // --package-release (tests, docs/Cooking.md#in-the-editor): Build > Package game with
    // Release ticked, pressed once; prints the result and exits 1 if it failed.
    bool packageRelease = false;
    // --foliage-stroke (tests, docs/Foliage.md#painting): paints one stroke on the scene's
    // first Foliage with its first type, then checks undo, redo and save; exit 1 on failure.
    bool foliageStroke = false;
    std::string circuitOnStart;   // --circuit: open it in the Circuits window (screenshots)
    std::string materialGraphOnStart;   // --material-graph: open it in the Material graph window
    // --material-graph-test (tests, docs/MaterialGraph.md#the-editor): with the window's own
    // code, add a node to the graph --material-graph opened, wait for the background compile,
    // check a broken node's problem lands on it, undo, save and read the file back; exit 1 on failure.
    bool materialGraphTest = false;
    std::string materialOnStart;   // --material: open it in the Material window
    // --material-preview-test (tests, docs/ModernLook.md#polish): the
    // preview sphere of the material --material opened draws with its material, and
    // not once turned off; exit 1 on failure.
    bool materialPreviewTest = false;
    std::string pcgGraphOnStart;   // --pcg-graph: open it in the Procedural graphs window
    // --pcg-graph-test (tests, docs/Procedural.md#the-graph-window): with the window's own
    // code, preview the graph --pcg-graph opened, look at each node's points, change it, undo,
    // save, and generate what the preview showed; exit 1 on failure.
    bool pcgGraphTest = false;
    std::string sequencerOnStart;   // --sequencer: open this .swsequence in the Sequencer window
    // --sequencer-test (tests, docs/Sequences.md#the-sequencer-panel): with the panel's own
    // code, scrub the sequence --sequencer opened, add a binding, a track, keys and an event,
    // undo and redo, end the preview (the scene must be as before), save and read it back.
    bool sequencerTest = false;
    // --outside-change-test (tests, docs/TeamWorkflow.md#outside-changes): at frame 30 another
    // "program" rewrites the open scene on disk (an entity moved); the editor must reload it,
    // keep the selection and say so; then, with an unsaved edit, a second outside change
    // must stop Save. Prints one line; exit 1 on any problem.
    bool outsideChangeTest = false;
};

// The Shockwave Editor: projects, scenes and a live viewport in a docked Dear ImGui UI.
//
//   Commands   the scene and save state, Play / Pause / Stop, the mode
//   Viewport   transform tools above the scene, an editor grid and gizmos; looks through the scene's
//              Camera while playing (F8 switches between that and the editor camera)
//   Hierarchy  the scene's entities as a tree, with multi-select, rename and drag to parent
//   Inspector  the selected entity's components, generated from their registered fields
//   Content    the project's assets and scenes, plus the engine's built-in assets
//   Console    what the editor did, with warnings and errors called out
//   Input      controllers plugged in, live, and the project's action bindings (Window > Input)
//   Status bar scene, save state, play state, selection and frame time at a glance
//
// Everything belongs to a project (shockwave/Project.h): with none open, the editor shows
// the project hub. Per-user settings live in Preferences; per-user, per-project state
// (camera positions, autosaves) in the project's Saved folder.
//
// The scene is an engine World, the same thing a game runs. Play starts a PlaySession:
// the project's gameplay and Jolt physics run on it each tick, and Stop puts back the
// scene as authored. Gameplay is the project's game module, loaded as a plugin: rebuild
// it and the editor reloads it in place, scene and undo history intact (EditorCode.cpp).
// The renderer is a plugin too, and can be swapped or reloaded the same way.
//
// The UI runs on the main thread (ImGui is single-threaded); systems and drawing fan out
// across the job system like any game.
class Editor : public shockwave::Application {
public:
    explicit Editor(EditorOptions options);
    ~Editor() override { disconnectConsole(); }

    void onStart() override;
    void onPump(double rawFrameDt) override;
    void onUpdate(double dt) override;
    void onFrame(double dt) override;
    void onGui() override;
    void onRender(shockwave::Renderer& renderer, double alpha) override;
    bool onQuitRequested() override;
    // The GPU device was lost (S12): unsaved changes go to the autosave (offered back when
    // the scene is next opened), then the editor says so and closes.
    void onRendererLost(const std::string& reason) override;
    void onShutdown() override;

private:
    // Something that would throw away unsaved changes, waiting on the user's answer.
    enum class PendingAction {
        None,
        NewBasicScene,
        NewEmptyScene,
        OpenSceneDialog,
        OpenScene,
        OpenProject,
        CloseProject,
        Quit
    };
    using PlayState = shockwave::PlaySession::State;
    enum class LogLevel { Info, Warning, Error };
    struct LogEntry {
        std::string time;   // HH:MM:SS
        LogLevel level;
        std::string text;
    };
    enum class ContentRoot { Assets, Scenes, Engine };
    enum class CreateKind {
        Empty,
        Cube,
        Sphere,
        Plane,
        WaterPlane,
        Camera,
        Environment,
        DirectionalLight,
        PointLight,
        SpotLight
    };

    // ---- Projects (Editor.cpp) ----
    bool openProject(const std::filesystem::path& path, const std::filesystem::path& sceneToOpen = {});
    void closeProject();
    bool createNewProject(const std::filesystem::path& folder, const std::string& name);
    void loadEditorState();
    void saveEditorState();
    void rememberCamera();
    std::filesystem::path autosavePath() const;
    void scanScenes();   // and the asset folder tree, for the Content panel

    // ---- Panels and windows ----
    // Workspace.cpp: the frame around the panels.
    void drawMenuBar();
    void drawCommandBar();
    void drawStatusBar();
    void drawDockspace();
    void buildDefaultLayout(ImGuiID dockspace);
    void drawCreateMenuItems(shockwave::Entity parent);
    void drawStatsWindow();
    void drawFrameTimeGraph();
    void drawPreferencesWindow();
    void previewAudio(const std::string& clip, shockwave::AudioPlayback options = {});
    void stopAudioPreview();
    shockwave::Entity spawnAudio(const std::string& clip, const glm::vec3& position);
    // AudioPanel.cpp: spatial audio (docs/SpatialAudio.md).
    void drawAudioCreateItems(shockwave::Entity parent);
    void drawAudioIcons(const ImVec2& pos, const ImVec2& size);
    void drawAISenses(const ImVec2& pos, const ImVec2& size);
    // Procedural volumes (PG1, ProceduralPanel.cpp).
    // Splines (SplinePanel.cpp, docs/Procedural.md#splines).
    struct SplineTool {
        bool on = false;   // the toolbar's Points, instead of the gizmo
        shockwave::Entity entity;
        int point = -1;   // the picked one
        bool dragging = false, changed = false;
        int how = -1;   // across, up and down, or onto the ground; -1 before the first move
        glm::vec3 from{0.0f}, grab{0.0f};
    };
    shockwave::Entity createSpline();
    shockwave::Entity splineBeingShaped() const;
    void setSplinePoints(shockwave::Entity e, std::vector<glm::vec3> worldPoints);
    bool insertSplinePoint(shockwave::Entity e, size_t before, const glm::vec3& at);
    bool deleteSplinePoint();
    void toggleSplineClosed(shockwave::Entity e);
    void drawSplineToolButtons();
    void
    drawSpline(shockwave::Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color, float thickness, bool edges);
    void drawSplines(const ImVec2& pos, const ImVec2& size);
    float splineUnderMouse(
        const shockwave::SplineCurve& curve, const ImVec2& mouse, const ImVec2& pos, const ImVec2& size,
        float within) const;
    shockwave::Entity splineAt(const ImVec2& mouse, const ImVec2& pos, const ImVec2& size);
    bool dragSplinePoint(const ImVec2& mouse, const ImVec2& pos, const ImVec2& size, glm::vec3& at);
    bool updateSplineTool(const ImVec2& pos, const ImVec2& size, bool hovered);   // true: takes the click
    void drawSplineNotes(shockwave::Entity e);
    SplineTool m_splineTool;

    shockwave::Entity createProceduralVolume();   // in front of the camera, with the first graph
    shockwave::Entity createProceduralVolume(const std::string& graph, const glm::vec3& at);
    std::vector<std::string> proceduralGraphs() const;   // every .swpcg in Content
    void generateProcedural(shockwave::Entity e);
    void clearProcedural(shockwave::Entity e);
    void generateProcedural(const std::vector<shockwave::Entity>& volumes);   // as one undo step
    // Levels the terrain where the volume's graph has Terrain.FlattenAlong (PG4).
    void applyProceduralTerrain(shockwave::Entity e);
    // Volumes over or under terrain that are out of date: sculpting it does that.
    std::vector<shockwave::Entity> staleProceduralVolumes();
    void updateProceduralTerrain();   // pcg_regenerate_after_sculpt, once a stroke has ended
    void drawProceduralTerrain();   // Regenerate (N volumes), in the Terrain window
    void drawProceduralFoliage(const std::string& asset, const shockwave::FoliageData& data);   // the Foliage window's
    // Publishes foliage a volume changed, as part of the undo step pushUndo just made.
    void commitProceduralFoliage(const std::vector<shockwave::PcgFoliageChange>& changes);
    bool m_terrainEdited = false;   // since updateProceduralTerrain last looked
    std::vector<shockwave::Entity> m_pcgStale;
    double m_pcgStaleNext = 0.0;
    void drawProceduralVolumeNotes(shockwave::Entity e);
    void drawProceduralParams(shockwave::Entity e);
    void drawProceduralVolume(shockwave::Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color);
    // Window > Procedural graphs (PG2, PcgEditorPanel.cpp).
    void drawPcgWindow();
    void drawPcgSidePanel();
    void drawPcgInspection();
    void drawPcgPorts();
    void drawPcgCanvas(bool focused, bool fit);
    void drawPcgPinRow(const std::string& node, const shockwave::PcgPinDesc& pin);
    bool pcgValueField(const shockwave::PcgPinDesc& pin, std::string& text, bool canvas, float width);
    void openPcgGraph(const std::string& path);   // inside Content
    std::string newPcgGraph(const std::string& folder);   // makes and opens one; its path, or ""
    bool savePcgGraph();
    shockwave::Entity pcgPreviewVolume();   // the one the open graph is previewed for
    void updatePcgPreview();   // every frame: starts and collects the background run
    void stopPcgPreview();
    void pcgSceneEdited(bool copyAgain = true);   // the preview reads the scene: run it again
    void drawPcgPreview(const ImVec2& pos, const ImVec2& size);
    void runPcgGraphTest();   // --pcg-graph-test
    bool m_showPcgGraphs = false;
    bool m_pcgGraphsChanged = false;   // a saved .swpcg was compiled again
    std::shared_ptr<struct PcgEditorState> m_pcgEditor;   // created when the window first opens
    void bakeAICover();   // Navigation panel > Bake cover (AI3)
    void drawAIWindow();   // Window > AI (AIPanel.cpp)
    void drawEffectBundlesWindow();   // Window > Effect bundles (EffectsPanel.cpp, PT4)
    void drawSpatialAudioNotes(const shockwave::ComponentInfo& info, shockwave::Entity e);
    void drawAudioStats();
    void drawAudioProjectSettings();   // rows inside the Project settings grid
    // NetworkPanel.cpp: the Multiplayer section of Project settings (docs/Networking.md).
    void drawNetworkProjectSettings();
    void loadNetworkSettingsEdit();
    void checkNetworkSetup();
    void startSteam();
    // Window > Network (docs/Networking.md): Host, Find / Join, Invite and Leave through
    // OnlineMatch on the open scene, the peer table and metrics, Copy diagnostics, Capture
    // packets, Run local test and Assign missing network keys. updateOnlineMatch runs
    // every frame after the pump: it plays the match's start and stops Play when it ends.
    void drawNetworkWindow();
    void updateOnlineMatch();
    std::filesystem::path editorReplayFile() const;   // Saved/Replays/<scene>-<time>.swreplay (RP1)
    bool prepareOnlineMatch();
    std::string networkDiagnostics();
    void drawNetworkObjectNotes(shockwave::Entity e);
    void assignMissingNetworkKeysTool();
    void applyAudioSettings(const shockwave::Project& project);
    void drawProjectSettingsWindow();
    void drawControlsWindow();
    void drawAboutWindow();
    void drawUnsavedChangesModal();
    void drawRecoveryModal();
    // ProjectHub.cpp: shown when no project is open.
    void drawProjectHub();
    // ViewportPanel.cpp
    void drawViewport();
    void drawViewportToolbar();
    void drawViewportOverlay(const ImVec2& pos, const ImVec2& size);
    void useGizmo(ImGuizmo::OPERATION operation);
    void drawGizmo(const ImVec2& pos, const ImVec2& size);
    void drawOutline(shockwave::Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color);
    void drawReflectionProbe(shockwave::Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color);
    void drawDecalBox(shockwave::Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color);
    void drawPostProcessVolume(shockwave::Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color);
    // A Decal on the surface at point, facing out along normal (G08, A03): a material or a
    // texture, by Content path. Undoable; selects it.
    shockwave::Entity
    placeDecal(const std::string& asset, bool material, const glm::vec3& point, const glm::vec3& normal);
    void drawCameraIcons(const ImVec2& pos, const ImVec2& size);
    shockwave::Entity cameraIconAt(const ImVec2& mouse, const ImVec2& pos, const ImVec2& size) const;
    void drawLightIcons(const ImVec2& pos, const ImVec2& size);
    void saveViewportScreenshot();
    void updateCamera(bool hovered);
    // hit and normal, if given, get the world point under the cursor and the surface's
    // normal there, facing the camera.
    shockwave::Entity pick(
        const ImVec2& mouse, const ImVec2& pos, const ImVec2& size, std::string* part = nullptr,
        glm::vec3* hit = nullptr, glm::vec3* normal = nullptr);
    void mouseRay(const ImVec2& mouse, const ImVec2& pos, const ImVec2& size, glm::vec3& origin, glm::vec3& dir) const;
    bool worldToScreen(const glm::vec3& p, const ImVec2& pos, const ImVec2& size, ImVec2& out) const;
    void acceptViewportDrop(const ImVec2& pos, const ImVec2& size);
    const shockwave::Bounds* meshBounds(shockwave::MeshHandle mesh);
    bool entityBounds(shockwave::Entity e, shockwave::Bounds& out);   // local space
    glm::mat4 projection(float aspect) const;   // reverse-Z, what the renderer uses
    glm::mat4 gizmoProjection(float aspect) const;   // conventional depth, for ImGuizmo
    bool lookingThroughSceneCamera() const;
    // HierarchyPanel.cpp
    void drawHierarchy();
    using ChildMap = std::unordered_map<uint32_t, std::vector<shockwave::Entity>>;
    void drawHierarchyNode(shockwave::Entity e, const ChildMap& children, int depth);
    bool drawHierarchyRow(shockwave::Entity e, bool hasChildren);   // true if open
    void drawEntityContextMenu(shockwave::Entity e);
    // InspectorPanel.cpp
    void drawInspector();
    void drawComponent(const shockwave::ComponentInfo& info, shockwave::Entity e);
    void drawField(const shockwave::Field& field, void* data, shockwave::Entity e);
    void drawEntityField(const std::string& label, shockwave::Entity* value, shockwave::Entity owner, bool isParent);
    void drawAddComponentPopup(shockwave::Entity e);
    void drawComponentNotes(const shockwave::ComponentInfo& info, shockwave::Entity e);
    // AssetBrowser.cpp: the Content panel.
    void drawContentBrowser();
    void drawContentTree();
    void drawContentItems();
    // ConsolePanel.cpp
    void drawConsole();
    // GameUIPanel.cpp: game UI preview, input during Play, Inspector notes, stats.
    void updateGameUI(double dt);
    void feedGameUIPointer(const ImVec2& pos, const ImVec2& size, bool hovered);
    void drawUIDocumentNotes(shockwave::Entity e);
    void drawGameUIStats();
    // AnimationPanel.cpp: Animators posed while editing, clip picking, skeletons, stats.
    void updateAnimation(double dt);
    void restartAnimation();   // when Play starts and stops
    void addAnimatorIfAnimated(shockwave::Entity e);   // a placed model with clips plays them
    void drawModelAnimationNotes(shockwave::Entity e);
    void drawFractureTool(shockwave::Entity e);   // DS3, in the Destructible section
    int m_fracturePieces = 8;
    void drawAnimatorNotes(shockwave::Entity e);
    void drawAnimationGraphNotes(shockwave::Entity e);
    void drawSkeletons(const ImVec2& pos, const ImVec2& size);
    void drawIKNotes(shockwave::Entity e);   // FootIK, HandIK, LookAt problems and the targets toggle
    void drawSequencePlayerNotes(shockwave::Entity e);   // its problems; Play, Stop and Skip during Play
    void drawRagdollNotes(shockwave::Entity e);   // Ragdoll problems and its running bodies
    void drawIKTargets(const ImVec2& pos, const ImVec2& size);
    void drawAnimationStats();
    // Adds an entity showing the document; writes a starter document first if it's missing.
    shockwave::Entity createUIDocument(const std::string& document);
    std::string newUIDocumentPath() const;   // "UI/hud.rml", or the first free "UI/hud2.rml"...
    // NavigationPanel.cpp: bake, viewport overlay, Create items, Inspector notes, stats.
    void updateNavigation(double dt);
    bool bakeNavigation();   // saves next to the scene when it has a file
    void renderNavigation(shockwave::Renderer& renderer);
    void reportNavigationProblems();   // when Play starts
    void drawNavigationCreateItems();
    // Level spawn, exit and checkpoint, for the Create menu (EditorScenes.cpp).
    void drawLevelCreateItems(shockwave::Entity parent);
    shockwave::Entity createLevelSpawn(shockwave::Entity parent);
    shockwave::Entity createLevelExit(shockwave::Entity parent);
    shockwave::Entity createCheckpoint(shockwave::Entity parent);
    shockwave::Entity placeLevelEntity(const std::string& name, shockwave::Entity parent);
    void runLevelAuthoring();   // --level-authoring
    void runPackageRelease();   // --package-release
    bool m_packageReleaseStarted = false;
    LevelsPanel::Hooks levelsHooks();
    // The catalog's level ids, read again when the file changes (for exit destinations).
    const std::vector<std::string>& catalogLevelIds();
    // A level scene's own problems for the Levels window's Validate (EditorScenes.cpp).
    std::vector<shockwave::Diagnostic> levelSceneProblems(const std::filesystem::path& scene);
    void drawNavigationNotes(const shockwave::ComponentInfo& info, shockwave::Entity e);
    void drawNavigationStats();
    // EffectsPanel.cpp: particle effects live in the viewport, Inspector notes, stats.
    void updateEffects(double dt);
    void restartEffects();   // when Play starts and stops
    void drawParticleEffectNotes(shockwave::Entity e);
    void drawEffectsStats();
    // The selected effect's culling sphere (PT6), three rings in the viewport.
    void drawEffectBounds(const ImVec2& pos, const ImVec2& size);
    shockwave::Entity createParticleEffect(const std::string& effect);
    // Colour grading, exposure and fog (PostProcessPanel.cpp, A05/A06).
    shockwave::Entity createPostProcessVolume();
    void drawPostProcessVolumeNotes(shockwave::Entity e);
    void drawDepthOfFieldFields(const std::string& profileName, const shockwave::PostProcessValues& resolved);
    // InputPanel.cpp: controllers and the project's bindings (Config/Input.swinput).
    void drawInputWindow();
    void loadProjectInput();   // on project open and Revert
    void applyInputEdit();   // m_inputEdit goes live, unsaved
    void saveInputBindings();
    // CircuitEditorPanel.cpp: the Circuits graph editor (docs/Circuits.md).
    void drawCircuitsWindow();
    void openCircuit(const std::string& path);   // inside Content
    std::string newCircuit(const std::string& folder);   // makes and opens one; its path, or "" on failure
    void saveCircuit();
    void attachCircuit(const std::string& path);   // a Circuit component on each selected entity, with undo
    bool attachCircuit(shockwave::Entity e, const std::string& path);
    // MaterialPanel.cpp: material files (.swmaterial, A02): the Material window, new
    // materials and putting them on things.
    void drawMaterialWindow();
    void openMaterial(const std::string& path);   // inside Content
    // Writes a material named after base (the first free name) in folder, starting from
    // parent (and parentMaterial, for a model's), and opens it. Its path, or "" on failure.
    std::string newMaterial(
        const std::string& folder, const std::string& base, const std::string& parent,
        const std::string& parentMaterial);
    // A MeshRenderer's material, or one of a ModelRenderer's parts (part: the model's
    // material name; empty: all of them). One undo step.
    bool applyMaterial(shockwave::Entity e, const std::string& material, const std::string& part);
    void drawModelMaterials(shockwave::Entity e);   // the Inspector's per-part overrides
    bool m_showMaterial = false;
    std::string m_materialPath;   // the one the window edits
    shockwave::MaterialFile m_materialEdit;
    std::string m_materialLoadError;
    // The polish pass: a sphere with the material in the viewport, in the scene's light,
    // while the window shows one. Not part of the scene: never saved, picked or undone.
    void renderMaterialPreview(shockwave::Renderer& renderer);
    void runMaterialPreviewTest();   // --material-preview-test
    bool m_materialPreview = true;
    bool m_materialPreviewPlaced = false;
    glm::vec3 m_materialPreviewAt{0.0f};
    bool m_showCircuits = false;
    // MaterialGraphPanel.cpp: the Material graph node editor (W4b, docs/MaterialGraph.md).
    void drawMaterialGraphWindow();
    void openMaterialGraph(const std::string& path);   // inside Content
    std::string newMaterialGraph(const std::string& folder);   // makes and opens one; its path, or ""
    bool saveMaterialGraph();
    void updateMaterialGraph();   // every frame: the background compile
    void renderMaterialGraphPreview(shockwave::Renderer& renderer);
    void releaseMaterialGraphPreview();
    void runMaterialGraphTest();   // --material-graph-test
    bool m_showMaterialGraph = false;
    bool m_showAI = false;   // Window > AI
    bool m_showEffectBundles = false;   // Window > Effect bundles (PT4)
    // Window > Sequencer (SequencerPanel.cpp, CN4, docs/Sequences.md#the-sequencer-panel): a
    // .swsequence on a timeline. Scrubbing previews it in m_world; the authored scene waits
    // in `previewBase` and is put back when the preview ends, before a save, Play, undo or
    // another scene. The panel keeps its own undo of the sequence (cap 100).
    struct SequencerState {
        bool open = false;
        std::string file;   // Content path; empty: none open
        shockwave::SequenceData data;
        bool loaded = false;
        bool dirty = false;
        std::string error;   // why the file couldn't be read
        std::vector<shockwave::SequenceData> undo, redo;
        float playhead = 0;
        float pixelsPerSecond = 80;
        float scroll = 0;   // seconds at the left edge
        bool snap = true;
        bool autoKey = false;
        bool lookThrough = true;   // the viewport shows the sequence's camera while previewing
        bool playing = false;   // the playhead runs (preview only: no events or sound)
        // Preview
        bool previewing = false;
        std::optional<shockwave::World> previewBase;   // the scene as authored
        float previewedAt = -1;   // the time m_world shows, -1: show again
        bool viewBefore = false;   // m_viewThroughCamera before Look through
        shockwave::SequencePreview preview;
        bool noSceneUndo = false;
        bool focused =
            false;   // last frame; Ctrl+S/Z/Y and Delete then act on the sequence   // drawing a key's value with the Inspector's widgets
        // Selection: a row (track index or one of the special rows) and an item in it.
        int row = -1;
        int item = -1;
        // A drag in time
        int dragRow = -1, dragItem = -1;
        bool dragging = false;
        bool scrubbing = false;
        std::optional<shockwave::SequenceData> dragStart;
        char newFile[128] = "Sequences/new.swsequence";
        char text[128] = {};
        float number = 1;
        std::string status;
        // The item popup: the data when it opened (one undo step), and a key's value in a
        // component of a world of its own for the Inspector's widget.
        std::optional<shockwave::SequenceData> popupBefore;
        shockwave::World keyScratch;
        shockwave::Entity keyEntity;
        int keyTrack = -1;
    } m_sequencer;
    void drawSequencerWindow();
    bool openSequence(const std::string& file);   // Content path
    bool saveSequence();
    void sequencerEdit(const shockwave::SequenceData& before);   // one undo step
    void sequencerUndo(bool redo);
    void sequencerShow();   // evaluates the sequence at the playhead into m_world
    void endSequencePreview();   // puts the authored scene back
    void sequencerAutoKey(shockwave::Entity e);   // after a gizmo drag, while previewing
    bool sequencerAddBinding(shockwave::Entity e);   // returns false when it's already bound
    bool sequencerAddTrack(const std::string& alias, const std::string& component, const std::string& field);
    bool sequencerKey(size_t track);   // K: a key at the playhead with the field's value now
    std::string sequencerAliasFor(shockwave::Entity e) const;
    shockwave::Entity sequencerBound(const std::string& alias) const;
    void drawSequencerTimeline();
    void drawSequencerKeyPopup();
    void runSequencerTest();   // --sequencer-test
    std::shared_ptr<struct MaterialGraphEditorState> m_materialGraphEditor;
    bool m_showNetwork = false;
    // TerrainPanel.cpp: Window > Terrain (W1a, docs/Terrain.md). Create a terrain, sculpt it
    // with brushes in the viewport, import heights and save. Strokes keep their own undo
    // steps beside the world snapshots (m_undoOrder says which came last).
    void drawTerrainWindow();
    // Each frame the viewport is drawn: the brush circle under the mouse, and the stroke
    // while the left button is down. True when the brush has the mouse (no click-select).
    bool updateTerrainBrush(const ImVec2& pos, const ImVec2& size, bool hovered);
    shockwave::Entity createTerrain();
    bool saveTerrains();   // every terrain with unsaved strokes; false if any failed
    void clearTerrainUndo();
    void stepTerrainUndo(bool redo);
    // The terrain asset the panel works on: the selected entity's, else the scene's first.
    shockwave::Entity terrainTarget() const;
    // changed: shockwave::TerrainChange bits (heights, weights).
    void publishTerrain(
        const std::string& asset, std::shared_ptr<const shockwave::TerrainData> data, glm::ivec4 rect,
        uint32_t changed = shockwave::kTerrainHeightsChanged);
    // A whole-terrain change (an import, a layer added or removed) as one undo step.
    void commitTerrainChange(
        const std::string& asset, const shockwave::TerrainData& before, std::shared_ptr<shockwave::TerrainData> after,
        glm::ivec4 rect, uint32_t changed);
    struct TerrainTool {
        bool open = false;
        int brush = -1;   // -1: none, else shockwave::TerrainBrush
        float radius = 10.0f, strength = 0.5f;
        int falloff = 0;   // shockwave::TerrainFalloff
        int newSamples = 2;   // 65 << n, + 1
        float newSpacing = 1.0f, newLow = 0.0f, newHigh = 100.0f;
        char newName[128] = "terrain/terrain";
        char importPath[512] = "";
        // Painted layers (W1b): the layer Paint raises, and the next layer's material.
        int paintLayer = 0;
        char newLayerMaterial[256] = "";
        float newLayerUvMetres = 4.0f;
        // The stroke under way: its asset, the heights before it, what it has touched so far.
        bool stroking = false;
        std::string strokeAsset;
        std::shared_ptr<const shockwave::TerrainData> strokeBefore;
        glm::ivec4 strokeRect{1, 1, 0, 0};
        float flattenTo = 0.0f;
        std::map<std::string, std::shared_ptr<shockwave::TerrainData>> working;   // edited copies
        std::vector<std::string> unsaved;
        std::vector<shockwave::MeshHandle> retired, retiring;   // chunk meshes to destroy next frame
        std::string status;
    } m_terrain;
    // FoliagePanel.cpp: Window > Foliage (W2b, docs/Foliage.md). Create a foliage asset, add
    // and tune its types, and paint or erase instances in the viewport. Strokes keep undo
    // steps in the same journal as terrain strokes.
    void drawFoliageWindow();
    // Each viewport frame: the brush circle, and the stroke while the left button is down.
    // True when the brush has the mouse.
    bool updateFoliageBrush(const ImVec2& pos, const ImVec2& size, bool hovered);
    shockwave::Entity foliageTarget() const;   // the selected Foliage, else the scene's first
    shockwave::Entity createFoliage();
    bool saveFoliage();   // every foliage with unsaved edits; false if any failed
    void clearFoliageUndo();
    void stepFoliageUndo(bool redo);
    // A stroke, without the mouse (the brush and --foliage-stroke use these): begin on the
    // target's asset, dab at a point in its space, end (one undo step if anything changed).
    bool beginFoliageStroke(shockwave::Entity target);
    void foliageDab(glm::vec2 centre);
    void endFoliageStroke();
    // Publishes edited foliage (sorted, renumbered) to the asset registry.
    void publishFoliage(const std::string& asset, std::shared_ptr<const shockwave::FoliageData> data);
    // A header change (a type added or edited) as one undo step.
    void
    commitFoliageChange(const std::string& asset, const shockwave::FoliageData& before, shockwave::FoliageData after);
    // Terrain heights changed in rect (points): instances standing on the old ground move
    // onto the new (called by publishTerrain).
    void redropFoliageOnTerrain(
        const std::string& terrainAsset, const shockwave::TerrainData& before, const shockwave::TerrainData& after,
        glm::ivec4 rect);
    // The scene's colliders, for dropping painted instances onto the ground: a copy of the
    // world with its own physics, rebuilt at each stroke's start.
    void rebuildFoliageGround();
    bool foliageGroundAt(glm::vec3 from, glm::vec3& point, glm::vec3& normal) const;
    void runFoliageStroke();   // --foliage-stroke
    struct FoliageTool {
        bool open = false;
        int brush = -1;   // -1 none, 0 Paint, 1 Erase
        float radius = 4.0f, density = 2.0f;   // metres, instances per square metre
        int type = 0;
        char newName[128] = "foliage/foliage";
        char newTypeModel[256] = "";
        bool stroking = false;
        std::string strokeAsset;
        shockwave::Entity strokeEntity;
        std::shared_ptr<const shockwave::FoliageData> strokeBefore;
        std::shared_ptr<shockwave::FoliageData> working;
        uint32_t seed = 1, dabs = 0;
        std::unique_ptr<shockwave::World> groundWorld;
        std::unique_ptr<shockwave::PhysicsWorld> ground;
        std::vector<std::string> unsaved;
        std::string status;
    } m_foliage;
    // FoliageWithScene: undone and redone with the step before it.
    enum class UndoKind { World, Terrain, Foliage, FoliageWithScene, Material };
    std::vector<UndoKind> m_undoOrder, m_redoOrder;
    // Material window edits (MaterialPanel.cpp): the file's text before and after, so
    // Ctrl+Z puts it back on disk and the asset folder reloads it.
    struct MaterialUndoStep {
        std::string path;   // inside Content
        std::string before, after;
    };
    std::vector<MaterialUndoStep> m_materialUndo, m_materialRedo;
    void saveMaterialEdit();   // writes m_materialEdit as one undo step
    void stepMaterialUndo(bool redo);
    std::vector<shockwave::TerrainEdit> m_terrainUndo, m_terrainRedo;
    std::vector<shockwave::FoliageEdit> m_foliageUndo, m_foliageRedo;
    // EditorLighting.cpp: Window > Lighting, the scene's bake (G05, G06; docs/Lighting.md).
    // Bakes a copy of the scene on a thread, so editing carries on; cancelled when the
    // project or scene changes, or the editor closes.
    void drawLightingWindow();
    void startLightingBake();
    void finishLightingBake();
    void cancelLightingBake();   // and a reflection capture
    // Capture reflections (G07): frame-driven on the main thread, drawing into the viewport's
    // scene target for six frames a probe; onRender hands it the frame while it runs.
    void startReflectionCapture();
    void finishReflectionCapture();
    void drawReflectionSection();
    // The scene's BakedLighting to point field at value (added, with an undo step, if the
    // scene has none); null when it already does.
    shockwave::BakedLighting* bakedLightingFor(const std::string& value, std::string shockwave::BakedLighting::*field);
    std::unique_ptr<shockwave::ReflectionCapture> m_reflectionCapture;
    std::string m_reflectionResult;   // the last capture's report, or why it failed
    bool m_showLighting = false;
    std::shared_ptr<struct LightingBakeJob> m_lightingBake;
    int m_lightingQuality = 0;   // 0 preview, 1 final
    int m_lightingSeed = 1;
    std::string m_lightingResult;   // the last bake's report, or why it failed
    std::shared_ptr<struct CircuitEditorState> m_circuitEditor;   // created when the window first opens
    // SaveGamesPanel.cpp: the project's save slots; save and load during Play.
    void drawSaveGamesWindow();
    // The Player Settings window (PlayerSettingsPanel.cpp): the project's shipped
    // preferences, and previews of interface size, language and contrast in the viewport.
    void drawPlayerSettingsWindow();
    void loadProjectText();   // the game's text catalogs, so documents show {{text.*}}
    void loadShippedPreferences();
    void applyPlayerSettings();   // the shipped values and any preview, to what runs
    void updatePlayerSettings(double dt);   // reloads the catalogs when they change
    std::filesystem::path saveGamesFolder() const { return m_project.statePath() / "SaveGames"; }

    // PrefabEditor.cpp: prefabs and their copies (Engine/Prefab.h).
    bool isPrefabPart(shockwave::Entity e) const;
    bool refusePrefabParts(const char* action);   // warns and returns true if the selection has parts
    std::string newPrefabPath(const std::string& name) const;   // "Prefabs/Lamp.swprefab", first free
    void createPrefab(shockwave::Entity e);   // saves e as a prefab and makes it a copy of it
    shockwave::Entity placePrefab(const std::string& path, const glm::vec3& position);
    void applyPrefab(shockwave::Entity root);
    void unpackPrefabCopy(shockwave::Entity root);
    void editPrefab(const std::string& path);   // opens the prefab file like a scene
    bool isEditingPrefab() const;
    void drawPrefabEditingNote();
    bool drawPrefabInspector(shockwave::Entity e);   // true for a part (read-only)
    void drawPrefabMenuItems(shockwave::Entity e);

    // ---- Selection (Editor.cpp) ----
    void select(shockwave::Entity e);   // replaces the selection; null clears it
    void toggleSelected(shockwave::Entity e);   // Ctrl+click
    void selectRange(shockwave::Entity to);   // Shift+click, in hierarchy order
    void selectAll();
    bool isSelected(shockwave::Entity e) const;
    shockwave::Entity selected() const;   // the primary (last clicked) entity, or null
    std::vector<shockwave::Entity> selection() const;   // live entities, primary last
    std::vector<shockwave::Entity> selectionRoots() const;   // without ones inside other selected ones

    // ---- Editing (Editor.cpp) ----
    std::string displayName(shockwave::Entity e) const;
    std::string kindLabel(shockwave::Entity e);   // "Mesh", "Camera", ... for the hierarchy
    shockwave::Entity createEntity(CreateKind kind, shockwave::Entity parent);
    shockwave::Entity spawnMesh(const std::string& mesh, const glm::vec3& position);
    shockwave::Entity spawnModel(const std::string& model, const glm::vec3& position);
    glm::vec3 placementPoint() const;   // where new things go: in front of the camera
    bool reparent(shockwave::Entity child, shockwave::Entity parent);
    bool reparentSelection(shockwave::Entity dragged, shockwave::Entity parent);
    bool applyTexture(shockwave::Entity e, const std::string& texture);
    void duplicateSelected();
    // ---- Scene layers (EditorLayers.cpp, TW2) ----
    int m_activeLayer = 0;   // new entities go here
    std::set<int> m_hiddenLayers, m_lockedLayers;   // editor only
    std::vector<std::string> m_savedLayerTexts;   // as last loaded or saved, per file
    std::vector<bool> m_layerDirty;
    double m_layerDirtyTimer = 0.0;
    std::string m_newLayerName;
    bool m_openNewLayerModal = false, m_openRemoveLayerModal = false;
    int m_removeLayer = 0;
    int layerOf(shockwave::Entity e) const;
    std::string layerName(int layer) const;
    bool layerBlocksSelection(shockwave::Entity e) const;   // hidden or locked
    void resetLayerState();
    std::vector<std::string> layerTexts();
    void markLayersSaved();
    void updateLayerDirty(double frameDt);
    void putNewEntitiesInLayer(const std::vector<shockwave::Entity>& added);
    void moveSelectionToLayer(int layer);
    void giveLinkedEntitiesIdentities();
    void beginNewLayer();
    void addLayer(const std::string& name);
    void removeLayer(int layer);
    void drawLayerModals();
    void drawLayeredHierarchy(const std::vector<shockwave::Entity>& roots, const ChildMap& children);
    void drawMoveToLayerMenu();
    std::vector<std::pair<shockwave::Entity, int>> hideLayersForDrawing();
    void restoreHiddenLayers(const std::vector<std::pair<shockwave::Entity, int>>& changed);

    // TW1: identities. pushUndo marks a check due; the next frame gives entities new since the
    // last undo snapshot a PersistentIdentity (preference identity_for_new_entities).
    bool m_identityCheckDue = false;
    void giveNewEntitiesIdentities();
    void giveEveryEntityIdentity();   // Edit menu; one undo step
    void deleteSelected();
    void groupSelected();
    void alignSelectedToView();
    void focusSelected();
    void beginRename(shockwave::Entity e);
    std::string uniqueName(const std::string& base) const;
    void trackEdit();   // call after a widget that edits the scene
    void pushUndo(shockwave::World before);
    void undo();
    void redo();
    void handleShortcuts();

    // ---- Game code and plugins (EditorCode.cpp) ----
    // Loads the project's game module (unloading another project's first). Without it the
    // project still opens for editing, with Play off until the module is built.
    void loadGameModule(const std::string& id);
    void unloadGameModule();
    // Reloads the game module from disk, keeping the scene, selection and undo history.
    void reloadGameCode();
    // Runs CMake on the editor's build folder for the module in the background, then
    // reloads it if the build succeeded.
    void buildGameCode();
    bool canBuildGameCode() const;
    void pollGameCode();   // once per frame: finished builds, rebuilt modules
    void createGameInstance();
    void drawBuildMenu();

    // ---- Play mode (Editor.cpp) ----
    void play();
    void pause();
    void stop();
    PlayState playState() const { return session() ? session()->state() : PlayState::Editing; }
    bool playing() const { return playState() != PlayState::Editing; }
    // Play as a host or client: no Pause, and reloads wait until Stop (docs/Networking.md).
    bool networkPlay() const { return session() && session()->online(); }
    void applyProjectTheme();

    // ---- Scene files (Editor.cpp) ----
    void newScene(SceneTemplate kind);
    bool openScene(const std::filesystem::path& path);
    bool saveScene();
    bool saveSceneAs(std::filesystem::path path);
    void showOpenSceneDialog();
    void showSaveSceneDialog();
    void showOpenProjectDialog();
    void showNewProjectFolderDialog();
    void showImportDialog(const std::filesystem::path& folder);
    void handleDialogResults();
    void requestAction(PendingAction action, const std::string& path = {});
    void runAction(PendingAction action, const std::string& path);
    void autosave(double frameDt);
    void updateTitle();
    std::string sceneDisplayName() const;

    // ---- Console (ConsolePanel.cpp) ----
    void log(const std::string& message);
    void warn(const std::string& message);
    void error(const std::string& message);
    void addLog(LogLevel level, const std::string& message);
    void connectConsole();
    void disconnectConsole();
    void drainConsole();   // main thread, once per frame
    void logAssetChanges(const std::vector<shockwave::AssetFolder::Change>& changes);

    void savePreferences();
    void applyViewPreferences();

    // ---- State ----
    EditorOptions m_options;
    Preferences& m_prefs;   // m_options.prefs
    bool m_prefsDirty = false;

    // The project's game code. Declared before everything that can hold its types (the
    // world, undo history, the GameInstance), so it's unloaded after them.
    std::unique_ptr<shockwave::GameModuleLibrary> m_gameModule;
    shockwave::RebuildWatcher m_gameModuleWatcher;
    struct GameCodeBuild {
        std::thread thread;
        std::atomic<bool> running{false};
        std::atomic<bool> finished{false};
        int exitCode = 0;
        std::string target;
        double started = 0.0;
    } m_build;
    bool m_reloadGameCodeRequested = false;   // done between frames, not mid-GUI
    bool m_reloadAfterNetworkPlay = false;   // game code changed during network play

    shockwave::Project m_project;
    bool m_hasProject = false;
    std::map<std::string, EditorCamera> m_sceneCameras;   // project-relative scene path -> view
    std::string m_lastScene;   // project-relative, reopened next time
    std::vector<std::filesystem::path> m_scenes;   // .swscene files in the project
    std::vector<std::string> m_assetFolders;   // folders inside Content/, forward slashes
    double m_sceneScanTimer = 0.0;

    shockwave::World m_world;
    std::filesystem::path m_scenePath;   // empty for a scene that was never saved
    std::filesystem::path m_prefabReturnScene;   // the scene to go back to after editing a prefab
    bool m_dirty = false;
    std::vector<shockwave::Entity> m_selection;   // primary last
    shockwave::Entity m_rangeAnchor;
    std::vector<shockwave::Entity> m_hierarchyOrder;   // rows as drawn last frame, for Shift+click
    std::vector<shockwave::Entity> m_hierarchyOrderNext;

    std::unique_ptr<shockwave::AssetFolder> m_assetFolder;
    bool m_retryAssetImports = false;
    std::unordered_map<uint32_t, shockwave::Bounds> m_meshBounds;   // by mesh id
    ContentRoot m_contentRoot = ContentRoot::Assets;
    std::string m_contentFolder;   // inside the root, forward slashes, "" for the top
    std::string m_contentFilter;
    std::string m_selectedContent;
    float m_tileSize = 84.0f;

    // Play: the project's gameplay and physics on the live world; Stop restores the
    // authored scene. Recreated per project.
    std::unique_ptr<shockwave::GameInstance> m_gameInstance;   // for the editor's whole run
    std::vector<std::string> m_catalogIds;   // catalogLevelIds()
    std::filesystem::file_time_type m_catalogTime{};
    double m_catalogChecked = -1.0;
    // Game UI: previewed in the viewport while editing, live during Play. Before the
    // session, whose UIWorld uses it.
    std::unique_ptr<shockwave::GameUI> m_gameUI;
    bool m_showGameUI = true;
    // Animators while editing; during Play the session has its own.
    std::unique_ptr<shockwave::AnimationWorld> m_animation;
    bool m_previewAnimation = false;   // play them in the viewport without starting the game
    bool m_showSkeletons = false;
    bool m_showIKTargets = false;
    bool m_viewportActive = false;   // the viewport has the mouse or keyboard focus
    // Particle effects, the same way: before the session, whose EffectsWorld uses it.
    std::unique_ptr<shockwave::Effects> m_effects;
    // Postprocess profiles and LUTs (A05, A06), and the last frame's time for adaptation.
    std::unique_ptr<shockwave::PostProcessLibrary> m_postProcess;
    double m_frameDt = 1.0 / 60.0;
    double m_windSeconds = 0.0;   // foliage wind's clock (W2a)
    bool m_showEffects = true;
    // Asset residency (ResidencyPanel.cpp, docs/AssetResidency.md): what Play's levels hold
    // and what the next one needs. Before m_runtimeLevels, which holds a lease on it.
    shockwave::AssetResidency m_residency;
    std::unique_ptr<shockwave::AssetGraph> m_assetGraph;
    std::filesystem::path m_assetGraphRoot;   // the project the graph is over
    std::vector<shockwave::LoadReport> m_loadReports;   // the last 32 level loads
    bool m_residencyEnabled = true;   // Resource residency > Track level leases; applies at Play
    bool m_showResidency = false;
    float m_budgetCpuMiB = 0, m_budgetGpuMiB = 0;   // 0: no limit
    std::vector<shockwave::Diagnostic> m_sceneDependencyProblems;
    std::string m_sceneDependencySummary;
    char m_residencyFilter[128] = {};
    shockwave::AssetGraph& assetGraph();
    void drawResidencyWindow();
    // Window > Runtime flow (RuntimeFlowPanel.cpp, S15): the level playing, its epoch, the
    // travel under way, the input layer and every travel's result.
    bool m_showRuntimeFlow = false;
    void drawRuntimeFlowWindow();
    // Window > Diagnostics (S12, docs/Diagnostics.md): this editor's log and last session,
    // and the project's player crash reports, named frame by frame.
    bool m_showDiagnostics = false;
    std::filesystem::path m_diagnosticsReport;   // the report shown
    std::filesystem::path m_diagnosticsDescribed;   // the report m_diagnosticsText describes
    std::string m_diagnosticsText;   // that report, symbolized
    void drawDiagnosticsWindow();
    // Play's runtime levels (docs/LevelLifetime.md). Play moves the authored scene to
    // m_authoredDuringPlay and plays a copy in m_world, so every panel shows the running
    // game; travel replaces that copy; Stop puts the authored scene and selection back.
    std::unique_ptr<shockwave::LevelHost> m_runtimeLevels;
    std::optional<shockwave::World> m_authoredDuringPlay;
    std::vector<shockwave::Entity> m_selectionBeforePlay;
    shockwave::LevelCatalog m_playCatalog;   // read at Play: where travel can go
    // How the next Play goes online (Network panel, a match), or offline.
    std::optional<shockwave::net::NetworkStart> m_playNetworkStart;
    shockwave::net::IOnlineServices* m_playServices = nullptr;
    // Network window > Replays (RP2): the listing, and the registry a playing replay uses.
    std::vector<shockwave::ReplayListing> m_replayList;
    double m_replayListAt = -1;
    std::unique_ptr<shockwave::net::ReplicationRegistry> m_replayRegistry;
    void drawReplays();
    void playEditorReplay(const std::filesystem::path& file);
    void
    setPlayNetworkStart(std::optional<shockwave::net::NetworkStart> start, shockwave::net::IOnlineServices* services) {
        m_playNetworkStart = std::move(start);
        m_playServices = services;
    }
    shockwave::LevelHost::Hooks levelHooks();
    void processTravel();   // after the frame: travel, or Stop when a level fails to start
    void runLevelCycles();   // --level-cycles: one step a frame
    struct LevelCycles {
        int step = -1;
        std::string scene;   // the authored scene as text, before the first cycle
        size_t undo = 0, redo = 0;
        std::vector<shockwave::Entity> selection;
        glm::vec3 cameraPosition{};
        float cameraYaw = 0, cameraPitch = 0;
        std::string to;   // this cycle's destination
        std::vector<std::string> problems;
    } m_cycles;
    int m_exitCode = 0;

public:
    int exitCode() const { return m_exitCode; }

private:
    shockwave::PlaySession* session() const { return m_runtimeLevels ? m_runtimeLevels->session() : nullptr; }
    // Navigation while editing: the mesh last baked or loaded for this scene.
    std::shared_ptr<const shockwave::NavMesh> m_navMesh;
    shockwave::NavMeshOverlay m_navOverlay;
    shockwave::BakedLightingRuntime m_bakedLighting;   // the scene's lightmaps and probes (G05, G06)
    double m_bakedLightingTime = 0;
    shockwave::ReflectionProbesRuntime m_reflections;   // the scene's captured reflection probes (G07)
    std::filesystem::path m_navScene;   // the scene m_navMesh belongs to
    bool m_showNavMesh = false, m_navStale = false, m_navUsed = false;
    bool m_showAIView = false;   // View > AI (AI6)
    double m_navCheckTimer = 0.0;
    bool m_gameModuleMatches = false;   // the project's game module is loaded, so Play can run it
    bool m_viewThroughCamera = false;   // render from the scene's Camera instead of the editor's
    bool m_viewBeforePlay = false;
    std::filesystem::path m_screenshotPath;   // waiting for the renderer to write it

    shockwave::FlyCamera m_camera;
    // The fly camera and a scene camera are separate views, so switching doesn't smear
    // one's history into the other.
    shockwave::RenderViewId m_editorView = shockwave::RenderViewId::create();
    shockwave::RenderViewId m_sceneView = shockwave::RenderViewId::create();
    bool m_looking = false;

    // Undo history: whole-world snapshots. Scenes are small, and snapshots can't get
    // out of sync the way hand-written inverse operations can. Entity handles survive
    // undo, so the selection does too.
    std::vector<shockwave::World> m_undo, m_redo;
    shockwave::World m_editStart;

    // The inspector edits rotations as Euler angles. Converting the quaternion back every
    // frame would make the numbers jump (several angle sets give one rotation), so the
    // angles being edited are kept while the rotation they produced is unchanged.
    struct EulerCache {
        shockwave::Entity entity;
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 degrees{0.0f};
    } m_euler;

    ImGuizmo::OPERATION m_gizmoOperation = ImGuizmo::TRANSLATE;
    ImGuizmo::MODE m_gizmoMode = ImGuizmo::WORLD;
    bool m_gizmoWasUsing = false;

    shockwave::Entity m_renaming;
    std::string m_renameBuffer;
    bool m_focusRename = false;
    bool m_revealSelection = false;   // open the selection's parents in the hierarchy next frame
    std::string m_hierarchyFilter;
    bool m_hideGenerated = false;   // Hierarchy: leave out what procedural volumes made
    struct {   // what the Inspector says about a PcgVolume, looked up twice a second
        shockwave::Entity volume;
        double next = 0.0;
        std::string hash, error;
        size_t generated = 0;   // entities and foliage instances
        bool flattens = false;   // the graph has something to apply to the terrain
        std::vector<std::string> atPlay;   // why it can't be made at play
    } m_pcgStatus;
    std::string m_componentFilter;

    bool m_showHierarchy = true, m_showInspector = true, m_showContent = true, m_showConsole = true;
    std::unique_ptr<shockwave::AudioMixer> m_audioPreview;
    shockwave::AudioVoice m_previewVoice = 0;
    std::string m_previewClip;
    bool m_showStats = false, m_showPreferences = false, m_showProjectSettings = false;
    bool m_showControls = false, m_showAbout = false, m_showDemo = false, m_showMetrics = false;
    bool m_showGraphicsGuide = false;
    bool m_resetLayout = false;
    bool m_focusConsole = false;

    // Optimisation window (OptimisationPanel.cpp): texture compression and levels of detail.
    void drawOptimisationWindow();
    void drawOptimisationStats();   // last frame's triangles, also in Stats
    void applyOptimisationSettings();   // the project's settings to the asset folder and renderer
    void saveOptimisationSettings();   // writes them to the .swproject, then applies them
    bool m_showOptimisation = false;
    bool m_showLodColors = false;
    float m_lodErrorEdit = 1.0f;
    int m_importLodsEdit = 4;
    bool m_lodErrorActive = false, m_importLodsActive = false;

    // Input window
    bool m_showInput = false;
    shockwave::InputBindings m_inputEdit;
    uint32_t m_inputSeenVersion = 0;
    bool m_inputDirty = false;
    std::string m_inputListenAction;   // the action waiting for an input, empty when not listening
    int m_inputListenFrames = 0;   // frames to ignore after starting, so the click isn't recorded
    std::string m_inputNewAction, m_inputTyped, m_inputTypedError;
    glm::vec3 m_padLight{0.0f, 0.9f, 1.0f};

    // Save Games window
    bool m_showSaveGames = false;
    std::string m_saveSlotEdit = "slot1", m_saveTitleEdit, m_saveSelected;
    std::vector<shockwave::SaveInfo> m_saveList;
    double m_saveListAge = 1e9;   // seconds since the list was read; re-read every second

    // Player Settings window
    bool m_showPlayerSettings = false;
    std::map<std::string, std::string> m_shippedPrefs;   // Config/Preferences.swprefs, as edited
    std::map<std::string, std::string> m_shippedPrefsEdit;   // the text being typed, per key
    std::string m_shippedPrefsError;   // the file doesn't read
    bool m_shippedPrefsDirty = false;
    // Previews, editor only and never saved: 0 / nullopt / -1 show the shipped value.
    float m_previewUiScale = 0;
    std::optional<std::string> m_previewLanguage;
    int m_previewContrast = -1;
    uint64_t m_textStamp = 0;   // the catalogs' sizes and times, to notice a change
    double m_textAge = 0;

    std::vector<LogEntry> m_log;
    std::mutex m_pendingLogMutex;
    std::vector<LogEntry> m_pendingLog;   // from any thread, moved into m_log each frame
    int m_logSink = 0;
    bool m_logScrollToBottom = false;
    bool m_logShowInfo = true, m_logShowWarnings = true, m_logShowErrors = true;
    std::string m_logFilter;
    size_t m_warningCount = 0, m_errorCount = 0;

    PendingAction m_pendingAction = PendingAction::None;
    std::string m_pendingPath;
    bool m_openUnsavedModal = false;

    // ---- Asset moves (EditorAssetMove.cpp, TW3) ----
    std::string m_assetMoveFrom, m_assetMoveTo;
    std::optional<shockwave::AssetMovePlan> m_assetMovePlan;   // for m_assetMoveTo as it was checked
    std::string m_assetMovePlanned;   // the target the plan is for
    bool m_openAssetMoveModal = false;
    void beginAssetMove(const std::string& from, const std::string& to);
    void drawAssetMoveModal();

    // ---- Outside changes (EditorOutsideChanges.cpp, TW5) ----
    FileWatch m_fileWatch;   // the open scene (or prefab) as loaded or saved
    double m_watchTimer = 0.0;
    bool m_hadFocus = true;
    bool m_watchAfterStop = false;   // a check is due once Play stops
    bool m_openOutsideChangeModal = false;
    bool m_outsideChangePending = false;   // the modal waits for a choice; no more checks meanwhile
    bool m_outsideChangeDeleted = false;
    bool m_saveAfterOutsideChange = false;   // Save asked; offer the choice instead
    std::string m_outsideChangeNote;   // where "Reload theirs" kept my edits
    void watchOpenScene();   // remember m_scenePath as it is now
    void checkOutsideChanges(double frameDt);
    bool reloadFromDisk(bool keepMine);   // keepMine: an autosave of my edits first
    void drawOutsideChangeModal();
    void keepMyVersion();   // the modal's "Keep mine": the next save overwrites
    bool outsideChangeStopsSave(const std::filesystem::path& path);
    void runOutsideChangeTest();   // --outside-change-test
    std::string m_loadedSceneText;   // the open scene as loaded or saved: a merge's base (TW1)
    std::vector<shockwave::SceneMergeConflict> m_mergeConflicts;
    bool m_openMergeConflicts = false;
    bool mergeOutsideChange();   // the modal's "Merge"
    void drawMergeConflicts();

    // ---- Source control (EditorSourceControl.cpp, TW4) ----
    std::unique_ptr<SourceControl> m_sourceControl;   // preference source_control git, a project open
    SourceControl::Snapshot m_sourceStatus;   // the last refresh, read each frame
    std::filesystem::path m_lockedSavePath;   // a save waiting on "Save anyway"
    std::string m_lockedSaveOwner;
    bool m_saveLockedAnyway = false, m_openLockedSaveModal = false;
    void restartSourceControl();   // after opening/closing a project or changing the preference
    void updateSourceControl();   // each frame: the latest marks and messages
    const FileStatus* sourceStatus(const std::filesystem::path& file) const;
    bool lockedSaveStops(const std::filesystem::path& path);   // someone else holds its lock
    void drawLockedSaveModal();
    void drawSourceControlMark(const FileStatus& status, ImVec2 tileMin, ImVec2 tileMax);
    void sourceControlMenu(const std::filesystem::path& file);   // Lock / Unlock items

    std::filesystem::path m_recoveryPath;   // an autosave newer than the scene, offered on open
    bool m_openRecoveryModal = false;
    double m_autosaveTimer = 0.0;

    // Project hub form
    std::string m_newProjectName = "My Game";
    bool m_newProjectEffects = true;   // the hub copies templates/Effects into a new project (PT5)
    bool m_newProjectProcedural = true;   // and templates/Procedural (PG6)
    std::string m_newProjectLocation;
    std::string m_hubError;

    // Project settings form: an edited copy, applied on Save.
    shockwave::Project m_projectEdit;
    // Its Multiplayer section: Config/Network.swnetwork, saved on its own.
    struct NetworkSettingsEdit {
        bool loaded = false;   // read when Project settings opens
        bool present = false, savedPresent = false;   // the file exists (or will on Save)
        shockwave::net::NetworkSettings saved, edit;
        std::string loadError;   // the file couldn't be read: shown, never overwritten
        bool checked = false;   // "Check network setup" ran
        std::vector<shockwave::net::NetProblem> checkProblems, checkResults;
    } m_networkEdit;
    // Steam, once someone presses "Start Steam" (Project settings > Multiplayer); its
    // callbacks run every frame until "Stop Steam" or the project closes.
    std::unique_ptr<shockwave::net::SteamServices> m_steam;
    std::string m_steamMessage;
    // Window > Network's match (Multiplayer/OnlineMatch.h), for the open scene; Steam is
    // started for it on the first Host, Find or Join.
    shockwave::net::OnlineMatch m_match;
    std::unique_ptr<shockwave::net::ReplicationRegistry> m_matchRegistry;
    std::string m_matchScene;   // the scene m_match was set up for
    std::unique_ptr<shockwave::net::CaptureWriter> m_capture;   // Capture packets, until Stop
    std::filesystem::path m_capturePath;
    bool m_captureNextMatch = false;
    std::string m_joinLobbyText, m_directJoinText, m_localTestResult, m_lastMatchEnd;
    std::vector<shockwave::net::NetworkPeerInfo> m_peers;
    struct PeerRate {
        uint16_t slot = 0;
        uint64_t in = 0, out = 0;
        double inKiB = 0, outKiB = 0;   // per second, over the last second
    };
    std::vector<PeerRate> m_peerRates;
    double m_peerRateAge = 0;

    // File dialogs answer from another thread.
    enum class DialogKind { OpenScene, SaveScene, OpenProject, NewProjectFolder, Import };
    struct DialogResult {
        DialogKind kind;
        std::vector<std::string> files;
    };
    std::mutex m_dialogMutex;
    std::vector<DialogResult> m_dialogResults;
    std::string m_dialogError;
    std::filesystem::path m_importFolder;

    std::string m_title;
    std::string m_iniPath;   // ImGui layout, next to the preferences

    PackageWindow m_package;   // Build > Package game
    ReleaseWindow m_release;   // Project > Release readiness
    LevelsPanel m_levels;   // Project > Levels
};

}   // namespace editor
