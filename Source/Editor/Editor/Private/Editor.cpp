// The editor application: startup and shutdown, and what runs every frame. The rest of
// the editor core is in Editor*.cpp and PlayInEditor.cpp; panels in *Panel.cpp.
#include "Editor.h"

#include "GraphicsGuide.h"

#include <Assets/BuiltinAssets.h>
#include <Audio/Audio.h>
#include <Circuits/Circuit.h>
#include <Engine/Levels.h>
#include <Engine/Localization.h>
#include <Engine/Preferences.h>
#include <Engine/SceneFile.h>
#include <Sequencer/SequenceWorld.h>
#include <Engine/Prefab.h>
#include <GameFramework/NetworkPump.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/Surfaces.h>
#include <GameUI/GameUI.h>
#include <Multiplayer/NetworkComponents.h>
#include <AI/AIComponents.h>
#include <Navigation/Navigation.h>
#include <Physics/Physics.h>
#include <Procedural/PcgComponents.h>
#include <UI/Gui.h>

#include <glm/gtc/matrix_transform.hpp>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <fstream>
#include <sstream>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;
using shockwave::Entity;
using shockwave::kNullEntity;
using shockwave::MeshRenderer;
using shockwave::Name;
using shockwave::Parent;
using shockwave::Transform;

Editor::Editor(EditorOptions options) : m_options(std::move(options)), m_prefs(m_options.prefs) {}

// ---- Startup and shutdown -----------------------------------------------------------------

void Editor::onStart() {
    shockwave::registerAudioComponents();
    shockwave::registerGameUIComponents();
    shockwave::registerNavigationComponents();
    shockwave::registerAIComponents();
    shockwave::registerAnimationComponents();
    shockwave::registerSequencerComponents();
    shockwave::registerCircuitComponents();
    shockwave::registerProceduralComponents();
    shockwave::net::registerNetworkComponents();
    shockwave::registerSurfaceAssets();
    shockwave::registerEffectBundleAssets();
    m_gameUI = std::make_unique<shockwave::GameUI>(&engine());
    shockwave::registerEffectsComponents();
    m_effects = std::make_unique<shockwave::Effects>(&engine());
    m_postProcess = std::make_unique<shockwave::PostProcessLibrary>(&engine().renderer());
    m_audioPreview = std::make_unique<shockwave::AudioMixer>();
    m_animation = std::make_unique<shockwave::AnimationWorld>(m_world, &engine().assets(), engine().jobs());
    connectConsole();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigWindowsMoveFromTitleBarOnly = true;   // dragging in the viewport is for the scene
    // The dock layout is per user, next to the preferences, not in whatever folder the
    // editor was started from.
    std::error_code ec;
    fs::create_directories(m_options.prefsPath.parent_path(), ec);
    m_iniPath = (m_options.prefsPath.parent_path() / "editor-layout.ini").string();
    io.IniFilename = m_iniPath.c_str();
    // ImGuizmo's colors are sRGB like ImGui's; convert them for the sRGB swapchain too.
    for (ImVec4& c : ImGuizmo::GetStyle().Colors) c = gui::color(c.x, c.y, c.z, c.w);

    // The starter assets the editor and the player share. Game code comes with a project
    // (loadGameModule); until then Play runs the engine's systems only.
    shockwave::createBuiltinAssets(engine().renderer(), engine().assets());
    m_assetFolder = std::make_unique<shockwave::AssetFolder>(engine().renderer(), engine().assets(), engine().jobs());
    createGameInstance();
    engine().setAutoReloadRenderer(m_prefs.autoReloadRenderer);
    shockwave::FlyCamera::bindDefaultControls(engine().input());
    applyViewPreferences();

    if (const char* home = std::getenv("HOME")) m_newProjectLocation = (fs::path(home) / "Shockwave Projects").string();

    if (!m_options.path.empty()) {
        const fs::path path = m_options.path;
        if (const auto projectFile = shockwave::findProjectFile(path)) {
            const bool document = path.extension() == ".swscene" || path.extension() == ".swprefab";
            openProject(*projectFile, document ? path : fs::path());
        } else {
            error("No Shockwave project at " + path.string() + ". Create one in the project hub.");
        }
    } else if (
        m_prefs.reopenLastProject && !m_prefs.recentProjects.empty() &&
        fs::exists(m_prefs.recentProjects.front(), ec)) {
        openProject(m_prefs.recentProjects.front());
    }

    m_showPreferences = m_options.showPreferences;
    m_showGraphicsGuide = m_options.showGraphicsGuide;
    m_showNetwork = m_options.showNetwork;
    m_showLighting = m_options.showLighting;
    m_release.open = m_options.showRelease && m_hasProject;
    m_levels.open = m_options.showLevels && m_hasProject;
    m_showResidency = m_options.showResidency;
    m_showRuntimeFlow = m_options.showRuntimeFlow;
    m_showDiagnostics = m_options.showDiagnostics;
    m_showPlayerSettings = m_options.showPlayerSettings;
    if (m_options.previewLanguage || m_options.previewUiScale > 0) {
        m_previewLanguage = m_options.previewLanguage;
        m_previewUiScale = m_options.previewUiScale;
        applyPlayerSettings();
        const shockwave::Localization& text = engine().localization();
        log(std::format(
            "Previewing the game's UI in \"{}\" at {:.2f}x: hud.find_exit reads \"{}\"",
            text.locale().empty() ? text.defaultLanguage() : text.locale(),
            double(engine().preferences().current().uiScale), text.text("hud.find_exit")));
    }
    if (m_hasProject && m_options.focusContent) {
        const std::filesystem::path folder = m_options.contentFolder;
        if (folder.is_absolute() ||
            std::any_of(folder.begin(), folder.end(), [](const auto& part) { return part == ".."; }))
            throw std::runtime_error("--content-folder must be a path inside Content");
        m_contentFolder = folder.lexically_normal().generic_string();
        if (m_contentFolder == ".") m_contentFolder.clear();
        if (!m_contentFolder.empty() &&
            std::find(m_assetFolders.begin(), m_assetFolders.end(), m_contentFolder) == m_assetFolders.end())
            throw std::runtime_error("Unknown Content folder: " + m_contentFolder);
    }
    if (m_hasProject && m_options.selectOnStart >= 0) {
        select(m_world.entityAt(static_cast<size_t>(m_options.selectOnStart)));
    }
    if (m_hasProject && m_options.playOnStart) play();
    if (m_hasProject && !m_options.circuitOnStart.empty()) openCircuit(m_options.circuitOnStart);
    if (m_hasProject && !m_options.materialGraphOnStart.empty()) openMaterialGraph(m_options.materialGraphOnStart);
    if (m_hasProject && !m_options.materialOnStart.empty()) openMaterial(m_options.materialOnStart);
    if (m_hasProject && !m_options.pcgGraphOnStart.empty()) openPcgGraph(m_options.pcgGraphOnStart);
    if (m_hasProject && !m_options.sequencerOnStart.empty()) openSequence(m_options.sequencerOnStart);
}

void Editor::onShutdown() {
    cancelLightingBake();
    stopAudioPreview();
    m_audioPreview.reset();
    if (m_build.thread.joinable()) {
        if (m_build.running) log("Waiting for the game code build to finish");
        m_build.thread.join();
    }
    stop();
    m_runtimeLevels.reset();
    if (m_gameInstance) m_gameInstance->shutdown();
    m_gameUI.reset();
    m_navOverlay.release(engine().renderer());
    releaseMaterialGraphPreview();
    m_pcgEditor.reset();   // waits for its preview to stop
    m_bakedLighting.release();
    m_reflections.release();
    m_effects.reset();
    m_postProcess.reset();
    m_animation.reset();
    if (m_hasProject) {
        rememberCamera();
        saveEditorState();
    }
    savePreferences();
    // The engine destroys the ImGui context after the editor is gone, and ImGui saves
    // the layout then; save it now and stop ImGui from using m_iniPath once it's freed
    // (it used to write the layout to a file with a garbage name in the working folder).
    ImGui::SaveIniSettingsToDisk(m_iniPath.c_str());
    ImGui::GetIO().IniFilename = nullptr;
    disconnectConsole();
}

bool Editor::onQuitRequested() {
    if (!m_dirty) return true;
    requestAction(PendingAction::Quit);
    return false;
}

void Editor::applyViewPreferences() {
    engine().setMasterVolume(m_prefs.masterVolume);
    if (m_audioPreview) m_audioPreview->setMasterVolume(m_prefs.masterVolume);
    m_camera.moveSpeed = m_prefs.cameraSpeed;
    m_camera.fovY = glm::radians(std::clamp(m_prefs.fieldOfView, 20.0f, 140.0f));
    engine().renderer().setVsync(m_prefs.vsync);
    engine().setFrameLimit(m_prefs.frameLimit);
    engine().setLowLatency(m_prefs.lowLatency);
    engine().renderer().setRenderScale(m_prefs.renderScale);
    engine().renderer().setShadowQuality(static_cast<shockwave::ShadowQuality>(m_prefs.shadowQuality));
    shockwave::GraphicsSettings settings;
    std::string error;
    if (shockwave::setGraphicsSetting(settings, "anti_aliasing", m_prefs.antiAliasing, error))
        engine().renderer().setAntiAliasing(settings.antiAliasing);
    if (shockwave::setGraphicsSetting(settings, "bloom_quality", m_prefs.bloomQuality, error))
        engine().renderer().setBloom(settings.bloomQuality, m_prefs.bloomScale);
    if (shockwave::setGraphicsSetting(settings, "ambient_occlusion", m_prefs.ambientOcclusion, error))
        engine().renderer().setAmbientOcclusion(settings.ambientOcclusion);
    // Screen effects (V1-V4): the same validation as .swgraphics files.
    shockwave::setGraphicsSetting(settings, "contact_shadows", m_prefs.contactShadows, error);
    shockwave::setGraphicsSetting(settings, "reflections_quality", m_prefs.reflectionsQuality, error);
    settings.motionBlur = std::clamp(m_prefs.motionBlur, 0.0f, 1.0f);
    engine().renderer().setScreenEffectsSettings(
        {settings.contactShadows, settings.reflectionsQuality, settings.motionBlur});
    auto post = engine().renderer().postProcessSettings();
    post.depthOfField = m_prefs.depthOfField;
    engine().renderer().setPostProcessSettings(post);
}

void Editor::savePreferences() {
    m_prefsDirty = false;
    std::string err;
    if (!editor::savePreferences(m_options.prefsPath, m_prefs, err)) warn("Couldn't save preferences: " + err);
}

// ---- Per frame ----------------------------------------------------------------------------

void Editor::onGui() {
    drainConsole();
    ImGuizmo::BeginFrame();
    const float dt = ImGui::GetIO().DeltaTime;

    handleDialogResults();
    // Motion blur draws only in Play: the editor camera stays sharp while editing.
    engine().renderer().setScenePlaying(m_hasProject && playing());
    if (!m_hasProject) {
        engine().renderer().setViewport(0, 0);
        drawMenuBar();
        drawProjectHub();
        drawUnsavedChangesModal();
        if (m_showPreferences) drawPreferencesWindow();
        if (m_showAbout) drawAboutWindow();
        if (m_showGraphicsGuide) drawGraphicsGuide(m_showGraphicsGuide);
        updateTitle();
        return;
    }

    if (m_retryAssetImports) {
        m_retryAssetImports = false;
        logAssetChanges(m_assetFolder->refresh(true));
    } else if (!networkPlay()) {   // network play keeps content fixed until Stop
        logAssetChanges(m_assetFolder->poll(dt));
        if (!shockwave::pcgLibrary().poll(dt).empty()) m_pcgGraphsChanged = true;   // logs a saved graph's problems
    }
    // Prefab files saved here or in any program update their copies (not mid-Play: Stop
    // brings back the authored scene, which catches up then).
    if (!networkPlay()) shockwave::prefabs().poll(dt);
    if (!playing()) shockwave::updatePrefabInstances(m_world);
    m_sceneScanTimer += dt;
    if (m_sceneScanTimer > 2.0) scanScenes();
    autosave(dt);
    handleShortcuts();

    drawMenuBar();
    drawCommandBar();
    drawStatusBar();
    drawDockspace();
    drawViewport();
    m_hierarchyOrderNext.clear();
    if (m_showHierarchy) drawHierarchy();
    m_hierarchyOrder.swap(m_hierarchyOrderNext);
    if (m_showInspector) drawInspector();
    if (m_showContent) drawContentBrowser();
    if (m_showConsole) drawConsole();
    if (m_showOptimisation) drawOptimisationWindow();
    if (m_showResidency) drawResidencyWindow();
    if (m_showRuntimeFlow) drawRuntimeFlowWindow();
    if (m_showDiagnostics) drawDiagnosticsWindow();
    if (m_showStats) drawStatsWindow();
    if (m_showInput) drawInputWindow();
    if (m_showSaveGames) drawSaveGamesWindow();
    if (m_showPlayerSettings) drawPlayerSettingsWindow();
    if (m_showCircuits) drawCircuitsWindow();
    if (m_showMaterialGraph) drawMaterialGraphWindow();
    if (m_showPcgGraphs) drawPcgWindow();
    if (m_showAI) drawAIWindow();
    if (m_showEffectBundles) drawEffectBundlesWindow();
    if (m_sequencer.open)
        drawSequencerWindow();
    else if (m_sequencer.previewing)
        endSequencePreview();
    if (m_showNetwork) drawNetworkWindow();
    if (m_showMaterial) drawMaterialWindow();
    if (m_showLighting || m_lightingBake || m_reflectionCapture) drawLightingWindow();
    if (m_terrain.open) drawTerrainWindow();
    if (m_foliage.open) drawFoliageWindow();
    if (m_showPreferences) drawPreferencesWindow();
    if (m_showProjectSettings) drawProjectSettingsWindow();
    m_package.draw(m_project);
    m_release.draw(m_project, playing());
    if (m_levels.open) m_levels.draw(m_project, playing(), levelsHooks());
    if (m_showControls) drawControlsWindow();
    if (m_showAbout) drawAboutWindow();
    if (m_showGraphicsGuide) drawGraphicsGuide(m_showGraphicsGuide);
    if (m_showDemo) ImGui::ShowDemoWindow(&m_showDemo);
    if (m_showMetrics) ImGui::ShowMetricsWindow(&m_showMetrics);
    gui::focusOutline();
    drawUnsavedChangesModal();
    drawRecoveryModal();
    drawOutsideChangeModal();
    drawMergeConflicts();
    drawLayerModals();
    drawAssetMoveModal();
    drawLockedSaveModal();
    updateTitle();

    // Preference changes are written once the user lets go of the widget.
    if (m_prefsDirty && !ImGui::IsAnyItemActive()) savePreferences();
}

// Every frame, editing too: Steam's callbacks, then Play's network and input (GameFramework/NetworkPump.h).
void Editor::onPump(double rawFrameDt) {
    shockwave::pumpNetworkFrame(
        engine(), m_steam.get(), session(), rawFrameDt, nullptr, m_match.configured() ? &m_match : nullptr);
    updateOnlineMatch();
}

LevelsPanel::Hooks Editor::levelsHooks() {
    LevelsPanel::Hooks hooks;
    hooks.openScene = [this](const std::filesystem::path& path) {
        requestAction(PendingAction::OpenScene, path.string());
    };
    hooks.playScene = [this](const std::filesystem::path& path) {
        // Unsaved changes ask first, and Play waits for the person to press it.
        if (m_dirty) {
            requestAction(PendingAction::OpenScene, path.string());
            return;
        }
        if (openScene(path)) play();
    };
    hooks.sceneFacts = [this](const std::filesystem::path& path) {
        shockwave::World world;
        std::string err;
        shockwave::SceneFileHooks fileHooks;
        fileHooks.readHeader = [](const std::string&, std::istream&) {};
        shockwave::LevelSceneFacts facts;
        if (!shockwave::loadScene(world, engine().assets(), path.string(), err, fileHooks))
            facts.loadError = err;
        else
            facts = shockwave::levelSceneFacts(world);
        return facts;
    };
    hooks.sceneProblems = [this](const std::filesystem::path& path) { return levelSceneProblems(path); };
    hooks.newScene = [this](const std::filesystem::path& path, std::string& err) {
        shockwave::World world;
        makeScene(SceneTemplate::Basic, world, engine().assets());
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        const bool ok = shockwave::saveScene(world, engine().assets(), path.string(), err);
        if (ok) scanScenes();
        return ok;
    };
    hooks.saveProject = [](shockwave::Project& project, std::string& err) {
        return shockwave::saveProject(project, err);
    };
    return hooks;
}

// Play mode runs the project's gameplay and physics at the fixed tick rate, like the player.
void Editor::onUpdate(double dt) {
    if (playState() != PlayState::Playing) return;
    session()->update(dt);
}

void Editor::onFrame(double dt) {
    m_frameDt = dt;
    pollGameCode();   // between frames, before anything looks at the world
    if (m_options.levelCycles > 0) runLevelCycles();
    if (m_options.levelAuthoring) runLevelAuthoring();
    if (m_options.foliageStroke) runFoliageStroke();
    if (m_options.packageRelease) runPackageRelease();
    updateMaterialGraph();
    if (m_options.materialGraphTest) runMaterialGraphTest();
    if (m_options.materialPreviewTest) runMaterialPreviewTest();
    updateProceduralTerrain();
    updatePcgPreview();
    if (m_options.pcgGraphTest) runPcgGraphTest();
    if (m_options.sequencerTest) runSequencerTest();
    if (m_options.outsideChangeTest) runOutsideChangeTest();
    checkOutsideChanges(dt);
    updateSourceControl();
    if (m_identityCheckDue) giveNewEntitiesIdentities();
    updateLayerDirty(dt);
    if (session()) session()->frame(dt);
    updatePlayerSettings(dt);
    updateGameUI(dt);
    updateNavigation(dt);
    updateEffects(dt);
    updateAnimation(dt);
    processTravel();   // after the frame's callbacks: travel never ends a GameMode mid-call
}

void Editor::onRender(shockwave::Renderer& renderer, double alpha) {
    if (!m_hasProject) {
        renderer.setClearColor({0.0f, 0.0f, 0.0f, 1.0f});
        renderer.setGrid({});
        return;
    }
    renderer.setClearColor({0.0f, 0.0f, 0.0f, 1.0f});   // a scene without an Environment
    const bool sceneCamera = lookingThroughSceneCamera();
    glm::mat4 view = m_camera.view(), proj = projection(renderer.aspectRatio());
    if (sceneCamera)
        shockwave::cameraMatrices(m_world, shockwave::primaryCamera(m_world), renderer.aspectRatio(), view, proj);
    renderer.setCamera(view, proj, sceneCamera ? m_sceneView : m_editorView);

    shockwave::GridSettings grid;
    grid.enabled = m_prefs.showGrid && !sceneCamera;
    grid.cellSize = 1.0f;
    grid.fadeDistance = std::clamp(m_camera.position.y * 12.0f + 60.0f, 60.0f, 600.0f);
    renderer.setGrid(grid);
    // While editing (or paused) nothing moves on its own, so draw exactly what's there.
    const double now = engine().frameStartSeconds();
    m_reflections.update(m_world, engine().assets(), renderer, now - m_bakedLightingTime);
    m_bakedLighting.update(m_world, engine().assets(), renderer, now - m_bakedLightingTime);
    m_bakedLightingTime = now;
    if (m_reflectionCapture) {
        if (m_reflectionCapture->render(m_world, renderer, engine().jobs(), engine().assets(), &m_bakedLighting))
            return;   // this frame is one of a probe's faces
        finishReflectionCapture();
    }
    // Foliage sways (W2a) only while playing, like everything else that moves on its own.
    if (playState() == PlayState::Playing) m_windSeconds += m_frameDt;
    renderer.setWindTime(float(m_windSeconds));
    const auto hiddenForDrawing = hideLayersForDrawing();   // TW2: the eye on a layer
    shockwave::renderWorld(
        m_world, renderer, engine().jobs(), playState() == PlayState::Playing ? alpha : 1.0, &engine().assets(),
        &m_bakedLighting);
    restoreHiddenLayers(hiddenForDrawing);
    shockwave::updatePostProcess(m_world, renderer, *m_postProcess, float(m_frameDt));
    renderNavigation(renderer);
    renderMaterialGraphPreview(renderer);
    renderMaterialPreview(renderer);
    m_effects->render(renderer);
    if (m_showGameUI) m_gameUI->render(renderer);   // the viewport shows the game's UI too
}

bool Editor::lookingThroughSceneCamera() const {
    return m_viewThroughCamera && shockwave::primaryCamera(m_world).valid();
}

// --package-release: the window's own Release package, start to finish.
void Editor::runPackageRelease() {
    if (!m_hasProject) {
        std::fprintf(stderr, "package window: no project\n");
        m_exitCode = 1;
        m_options.packageRelease = false;
        engine().quit();
        return;
    }
    if (!m_packageReleaseStarted) {
        m_packageReleaseStarted = true;
        m_package.startRelease(m_project);
        return;
    }
    const std::optional<shockwave::PackageResult> result = m_package.result();
    if (!result) return;
    m_options.packageRelease = false;
    if (result->ok)
        std::printf(
            "package window: release ok, %zu files from the cook, %zu left out, %.1f MB, %s\n", result->cookedAssets,
            result->leftOut, double(result->bytes) / (1024.0 * 1024.0), result->folder.string().c_str());
    else
        std::printf("package window: failed: %s\n", result->error.c_str());
    std::fflush(stdout);
    m_exitCode = result->ok ? 0 : 1;
    engine().quit();
}

}   // namespace editor
