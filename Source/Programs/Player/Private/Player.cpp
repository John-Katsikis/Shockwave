// Playing a project: load the startup scene, run its game module and physics, draw it,
// and take the screenshot asked for.
#include "Player.h"

#include <AI/AITactics.h>
#include <Platform/SystemInfo.h>

#include <AI/AIOverlay.h>
#include <Animation/AnimationWorld.h>
#include <Assets/AssetFolder.h>
#include <Assets/BuiltinAssets.h>
#include <Audio/Audio.h>
#include <Circuits/Circuit.h>
#include <Core/Log.h>
#include <Engine/Engine.h>
#include <Engine/EntityRef.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/Systems.h>
#include <GameFramework/GameModule.h>
#include <GameFramework/GameNetwork.h>
#include <GameFramework/NetworkPump.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/SaveGame.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/Surfaces.h>
#include <Input/InputBinding.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/Replication.h>
#include <AI/AIComponents.h>
#include <Navigation/Navigation.h>
#include <Physics/Physics.h>
#include <Procedural/PcgComponents.h>
#include <Projects/Project.h>
#include <Sequencer/SequenceWorld.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace player {

void Player::onStart() {
    shockwave::registerAudioComponents();
    shockwave::registerGameUIComponents();
    shockwave::registerNavigationComponents();
    shockwave::registerAIComponents();
    shockwave::setAudioSettings(
        {.hrtf = m_tool.audioHrtf >= 0 ? m_tool.audioHrtf == 1 : m_project.audioHrtf,
         .hrtfBilinear = m_project.audioHrtfHigh});
    shockwave::registerEffectsComponents();
    shockwave::registerAnimationComponents();
    shockwave::registerSequencerComponents();
    shockwave::registerCircuitComponents();
    shockwave::registerProceduralComponents();
    shockwave::net::registerNetworkComponents();
    shockwave::registerSurfaceAssets();
    shockwave::registerEffectBundleAssets();
    const shockwave::GameModule& module = m_module;   // its types are registered already
    shockwave::createBuiltinAssets(engine().renderer(), engine().assets());
    if (module.createAssets) module.createAssets(engine());
    m_instance = shockwave::makeGameInstance(&module);
    m_instance->init(&engine());
    {
        // Circuits can use the game's network commands and events (Network.Command.* and
        // Network.Event.*), made from its registry; --check reports its problems.
        shockwave::net::ReplicationRegistry networkTypes;
        std::vector<std::string> ignored;
        (void)shockwave::buildReplicationRegistry(&module, networkTypes, ignored);
    }
    m_assets = std::make_unique<shockwave::AssetFolder>(engine().renderer(), engine().assets(), engine().jobs());
    applyOptimisationSettings();   // before importing (docs/Optimisation.md)
    // Material graphs (W4): a packaged game reads their compiled shaders and never compiles.
    m_assets->setCompileShaders(packagedProjectFile().empty());
    // asset_loading levels (docs/AssetResidency.md): nothing is imported now; each level's
    // lease loads what it needs, and what no lease holds is unloaded.
    if (loadAssetsOnDemand()) {
        m_assets->setOnDemand(true);
        m_assetLoader = std::make_unique<shockwave::AssetFolderLoader>(m_project, *m_assets, &engine().renderer());
        m_residency.setLoader(m_assetLoader.get());
    }
    std::vector<std::string> importProblems;
    for (const auto& change : m_assets->open(m_project.assetFolder)) {
        if (change.what == shockwave::AssetFolder::Change::What::Failed)
            importProblems.push_back(
                m_project.relative(m_project.assetFolder / change.name) + ": import failed: " + change.error);
    }
    if (m_tool.optimise) {   // --optimise
        m_exitCode = optimise();
        engine().quit();
        return;
    }
    m_ui = std::make_unique<shockwave::GameUI>(&engine());
    m_ui->setContentFolder(m_project.assetFolder);
    m_effects = std::make_unique<shockwave::Effects>(&engine(), m_project.maxParticles);
    m_effects->setContentFolder(m_project.assetFolder);
    m_postProcess = std::make_unique<shockwave::PostProcessLibrary>(&engine().renderer());
    m_postProcess->setContentFolder(m_project.assetFolder);
    shockwave::prefabs().setup(m_project.assetFolder, &engine().assets());
    if (m_tool.mode != Tool::Mode::Play) {
        m_exitCode = m_tool.mode == Tool::Mode::Check               ? check(importProblems)
                     : m_tool.mode == Tool::Mode::BakeNavMesh       ? bakeNavMeshes()
                     : m_tool.mode == Tool::Mode::AudioMix          ? audioMix()
                     : m_tool.mode == Tool::Mode::Animations        ? listAnimations()
                     : m_tool.mode == Tool::Mode::NodeSchema        ? nodeSchema()
                     : m_tool.mode == Tool::Mode::CircuitRun        ? runCircuit()
                     : m_tool.mode == Tool::Mode::CircuitDump       ? dumpCircuit()
                     : m_tool.mode == Tool::Mode::NetworkManifest   ? networkManifest()
                     : m_tool.mode == Tool::Mode::AssignNetworkKeys ? assignNetworkKeysTool()
                     : m_tool.mode == Tool::Mode::LightingInfo      ? lightingInfo()
                     : m_tool.mode == Tool::Mode::LightingAssignIds ? lightingAssignIds()
                     : m_tool.mode == Tool::Mode::BakeLighting      ? bakeLightingTool()
                     : m_tool.mode == Tool::Mode::Levels            ? levels()
                     : m_tool.mode == Tool::Mode::ReleaseInfo       ? releaseInfoTool()
                     : m_tool.mode == Tool::Mode::AssetDependencies ? assetDependencies()
                     : m_tool.mode == Tool::Mode::Cook              ? cook()
                     : m_tool.mode == Tool::Mode::Sequences         ? listSequences()
                     : m_tool.mode == Tool::Mode::AIReport          ? aiReport()
                     : m_tool.mode == Tool::Mode::AITree            ? aiTree()
                     : m_tool.mode == Tool::Mode::BakeCover         ? bakeCover()
                     : m_tool.mode == Tool::Mode::AISchema          ? aiSchema()
                     : m_tool.mode == Tool::Mode::Surfaces          ? listSurfaces()
                     : m_tool.mode == Tool::Mode::SurfaceSchema     ? surfaceSchema()
                     : m_tool.mode == Tool::Mode::Destructibles     ? listDestructibles()
                     : m_tool.mode == Tool::Mode::MoveAsset         ? moveAsset()
                     : m_tool.mode == Tool::Mode::PcgSchema         ? pcgSchema()
                     : m_tool.mode == Tool::Mode::PcgDump           ? dumpPcgGraph()
                     : m_tool.mode == Tool::Mode::PcgBake           ? pcgBake()
                     : m_tool.mode == Tool::Mode::PcgClean          ? pcgClean()
                                                                    : schema();
        engine().quit();
        return;
    }
    if (!importProblems.empty()) throw std::runtime_error("Asset " + importProblems.front());
    if (!m_tool.scene.empty()) m_project.startupScene = m_tool.scene;
    if (!m_tool.playReplay.empty()) {   // RP2: the recorded level; leaving goes to the game's own
        m_startupBeforeReplay = m_project.startupScene;
        m_project.startupScene = replayScene();
    }
    // --load: a slot, or a file. Play starts in the scene the save came from, so its
    // GameMode runs, unless --scene says otherwise.
    fs::path loadFile;
    if (!m_tool.load.empty()) {
        loadFile = fs::path(m_tool.load).extension() == ".swsave" ? fs::absolute(m_tool.load)
                                                                  : saveFolder() / (m_tool.load + ".swsave");
        shockwave::SaveInfo info;
        std::string error;
        if (!shockwave::readSaveInfo(loadFile, info, error)) throw std::runtime_error(error);
        if (m_tool.scene.empty() && !info.scene.empty() && fs::exists(m_project.root / info.scene))
            m_project.startupScene = m_project.root / info.scene;
    }
    engine().renderer().setDebugView(m_tool.view);
    engine().renderer().setScenePlaying(!m_tool.editing);
    std::string error;
    // Tool modes may force presentation off; preserve their effective pacing.
    auto graphics = m_tool.graphics;
    graphics.vsync = engine().renderer().vsync();
    graphics.frameLimit = engine().frameLimit();
    graphics.lowLatency = engine().lowLatency();
    if (!engine().graphics().configure(m_tool.graphicsDefaults, m_tool.graphicsFile, error) ||
        !engine().graphics().apply(graphics, error))
        throw std::runtime_error(error);
    // The game's text (docs/Localization.md), before the preferences pick its language.
    engine().localization().load(m_project.assetFolder / "Localization", m_project.defaultLanguage);
    engine().localization().addBuiltin("en", shockwave::AppShell::builtinText());
    for (const std::string& problem : engine().localization().problems())
        SW_LOG(shockwave::LogEngine, Warning, "{}", problem);
    if (m_tool.mode == Tool::Mode::Play && !m_tool.preferencesFile.empty())
        m_profileAtStart = profileDigest(m_tool.preferencesFile);
    // The player's preferences (docs/Preferences.md): the project's shipped ones, the
    // profile's and --pref. Tools that don't play keep the engine's own.
    if (m_tool.mode == Tool::Mode::Play &&
        !engine().preferences().configure(
            shockwave::projectPreferencesPath(m_project), m_tool.preferencesFile, m_tool.preferenceSets, error))
        throw std::runtime_error(error);
    // The player's own controls (the Settings page's Controls), beside their preferences.
    if (m_tool.mode == Tool::Mode::Play && !m_tool.preferencesFile.empty()) {
        const std::filesystem::path controls = m_tool.preferencesFile.parent_path() / "Controls.swinput";
        std::error_code ec;
        shockwave::InputBindings mine;
        std::string why;
        if (std::filesystem::exists(controls, ec)) {
            if (shockwave::loadInputBindings(controls, mine, why))
                engine().input().setPlayerBindings(mine);
            else
                SW_LOG(shockwave::LogEngine, Warning, "Ignoring the player's controls: {}", why);
        }
    }
    std::vector<std::string> warnings;
    shockwave::SceneFileHooks hooks;
    // Scenes without a Camera entity fall back to the view an older editor saved.
    hooks.readHeader = [&](const std::string& key, std::istream& in) {
        if (key == "editor_camera" || key == "camera")
            in >> m_camera.position.x >> m_camera.position.y >> m_camera.position.z >> m_camera.yaw >> m_camera.pitch;
    };
    // On demand, the game circuit's assets for the whole run, and the first scene's until its
    // level holds them.
    if (m_assetLoader && !m_project.gameCircuit.empty())
        m_applicationAssets = sceneAssets("application (game circuit)", m_project.root / m_project.gameCircuit);
    // The surface table's decals, effects and sounds (DS1): code plays them, no level names
    // them. One that can't load turns impacts off rather than stopping the game.
    if (m_assetLoader && shockwave::projectSurfaces().loaded) {
        try {
            m_surfaceAssets = sceneAssets("surfaces", shockwave::surfaceTablePath(m_project.root));
        } catch (const std::exception& e) {
            SW_LOG(shockwave::LogGame, Warning, "Impacts are off: {}", e.what());
            shockwave::projectSurfaces() = {};
        }
    }
    m_sceneAssets = sceneAssets("startup", m_project.startupScene);
    if (!shockwave::loadScene(m_world, engine().assets(), m_project.startupScene.string(), error, hooks, &warnings))
        throw std::runtime_error(error);
    if (!warnings.empty()) throw std::runtime_error("Scene has unresolved content: " + warnings.front());
    if (!m_tool.camera.empty()) {
        const shockwave::EntityRef camera = shockwave::findEntity(m_world, m_tool.camera);
        if (!camera || !m_world.has<shockwave::Camera>(camera.entity()))
            throw player::UsageError("--camera: the scene has no Camera entity named \"" + m_tool.camera + "\"");
        m_toolCamera = camera.entity();
    }
    // A navigation mesh saved next to the scene saves baking it when Play starts.
    if (shockwave::loadSceneNavMesh(m_project.startupScene, error); !error.empty())
        SW_LOG(shockwave::LogNavigation, Warning, "{}; baking instead", error);
    // AI cover baked next to it (AI3), found by Play through the mesh it was baked for.
    if (shockwave::loadSceneCover(m_project.startupScene, error); !error.empty())
        SW_LOG(shockwave::LogNavigation, Warning, "{}; no baked cover", error);
    m_world.each<const shockwave::AudioSource>([&](shockwave::Entity entity, const shockwave::AudioSource& source) {
        const auto problems = shockwave::validateAudioSource(source, engine().assets());
        if (!problems.empty()) throw std::runtime_error(problems.front());
        if (source.spatial && !m_world.has<shockwave::Transform>(entity))
            throw std::runtime_error("Spatial AudioSource requires Transform");
    });
    if (m_tool.captureReflections) {
        // The scene as loaded, no game session: nothing has moved and nothing plays.
        startReflectionCapture();
        return;
    }
    shockwave::FlyCamera::bindDefaultControls(engine().input());
    if (const auto bindings = shockwave::inputBindingsPath(m_project.root); std::filesystem::exists(bindings)) {
        if (!engine().input().loadBindingsFile(bindings, error)) throw std::runtime_error(error);
    }
    m_ui->setInputEnabled(true);
    m_ui->setPreview(m_tool.uiPreview);
    setUpOnline();
    if (m_tool.online != Tool::Online::None) {
        // --host and the joins play the match's scene once the lobby is ready.
        SW_LOG(shockwave::LogNetwork, Info, "Online: {}", m_match.status());
        return;
    }
    if (!m_tool.netPreview.empty()) startNetPreview();
    if (!m_tool.playReplay.empty()) startReplay();
    // --level by its own id: another level may share its scene.
    startLevels(
        m_tool.level.empty() ? levelForScene(m_project.startupScene) : m_tool.level,
        m_tool.playReplay.empty() ? shockwave::StartReason::Fresh : shockwave::StartReason::OnlineBaseline);
    if (!m_tool.playReplay.empty()) afterReplayStart();
    startShell();
    if (!m_tool.flowTest.empty()) startFlowTest();
    if (!m_tool.recordInputs.empty() || !m_tool.replayInputs.empty()) startInputs();
    if (!m_tool.renderSequence.empty()) startRenderSequence();
    if (!m_tool.playBundle.empty()) {
        // --play-bundle (PT4): once, now, as game code would.
        shockwave::BundlePlay play;
        play.position = {m_tool.playBundleAt[0], m_tool.playBundleAt[1], m_tool.playBundleAt[2]};
        if (!shockwave::playBundle(session()->context(), m_tool.playBundle, play))
            throw std::runtime_error("can't play the effect bundle " + m_tool.playBundle);
        SW_LOG(shockwave::LogGame, Info, "played {}", m_tool.playBundle);
    }
    if (!loadFile.empty()) {
        // Read now; the world is swapped in before the first tick.
        shockwave::SaveGames& saves = *session()->saves();
        saves.loadFile(loadFile);
        saves.wait();
        if (!saves.lastError().empty()) throw std::runtime_error(saves.lastError());
        session()->frame(0);
        SW_LOG(shockwave::LogGame, Info, "started from save {}", m_project.relative(loadFile));
    }
    if (!session()->physics()->diagnostics().empty()) {
        const auto& problem = session()->physics()->diagnostics().front();
        throw std::runtime_error(
            "Physics setup failed for entity " + std::to_string(problem.entity.index) + ": " + problem.message);
    }
    SW_LOG(
        shockwave::LogPhysics, Info, "{} bodies, {} characters", session()->physics()->bodyCount(),
        session()->physics()->characterCount());
    SW_LOG(
        shockwave::LogEngine, Info, "project {}; module {}; startup scene {}", m_project.name, m_project.gameModule,
        m_project.relative(m_project.startupScene));
}

// Online services and the session's network, then GameMode::collectInput, before the ticks.
void Player::onPump(double rawFrameDt) {
    if (m_previewHost) {
        // The hub's clock moves with real time; the host pumps first, like a remote machine.
        m_previewHub->advance(uint64_t(std::max(rawFrameDt, 0.0) * 1e6));
        shockwave::NetworkFrame frame;
        frame.nowSeconds = engine().frameStartSeconds();
        frame.rawFrameDt = rawFrameDt;
        shockwave::pumpNetworkFrame(m_previewHostServices.get(), m_previewHost.get(), frame);
        shockwave::pumpNetworkFrame(engine(), m_previewClientServices.get(), session(), rawFrameDt);
        return;
    }
    shockwave::pumpNetworkFrame(
        engine(), services(), session(), rawFrameDt, nullptr, m_match.configured() ? &m_match : nullptr);
    updateOnline();
    updateReplays();
}

void Player::onUpdate(double dt) {
    if (m_previewHost) m_previewHost->update(dt);
    if (session()) session()->update(dt);
}

void Player::onFrame(double dt) {
    m_frameDt = dt;
    recordInputsFrame();   // --record-inputs: what this frame's update read
    // Developer fault injection (--inject-device-lost N): the recovery path, on cue.
    if (m_tool.injectDeviceLostFrame > 0 && ++m_framesSeen == m_tool.injectDeviceLostFrame) {
        SW_LOG(shockwave::LogEngine, Warning, "Injecting a lost GPU device at frame {}", m_framesSeen);
        engine().renderer().injectDeviceLost();
    }
    // The shell first: its pause key and buttons come before the level's frame and UI,
    // which wait while one of its screens shows.
    if (m_shell) {
        m_shell->update(dt);
        m_ui->setInputEnabled(!m_shell->capturesInput());
    }
    if (!session()) {
        // Nothing plays (a level didn't start): the error screen's Retry and Main menu
        // still travel.
        processTravel();
        driveFlowTest();
        return;
    }
    for (const auto& change : m_assets->poll(dt)) {
        if (change.what == shockwave::AssetFolder::Change::What::Failed)
            SW_LOG(shockwave::LogEngine, Warning, "asset {}: {}", change.name, change.error);
    }
    // Prefab files saved while the game runs update every copy (hot reload).
    if (!shockwave::prefabs().poll(dt).empty()) shockwave::updatePrefabInstances(m_world);
    session()->frame(dt);
    m_ui->update(m_world, dt);
    // --ui-nav: one menu step a frame, once documents have loaded and shown.
    if (const size_t step = m_uiNavFrame++; step >= 5 && step - 5 < m_tool.uiNav.size())
        m_ui->navigate(m_tool.uiNav[step - 5]);
    if (!m_renderWaiting) m_effects->update(m_world, dt);   // frozen while a picture is taken
    if (!shockwave::primaryCamera(m_world).valid()) m_camera.update(engine().input(), dt);
    if (!m_tool.screenshot.empty()) takeScreenshot();
    if (!m_tool.renderSequence.empty()) renderSequenceFrame();
    if (m_tool.benchmarkSeconds > 0) benchmark(dt);
    if (!m_tool.save.empty() && ++m_saveFrames == m_tool.saveFrame) saveAndQuit();
    if (m_pipelinesBeforeFrames < 0) {
        m_pipelinesBeforeFrames = int64_t(engine().renderer().pipelinesCreated());
        m_warmedBeforeFrames = engine().renderer().warmedPipelines();
    }
    if (m_tool.graphicsReportFrame > 0 && ++m_reportFrames == m_tool.graphicsReportFrame) {
        graphicsReport();
        engine().quit();
    }
    finishInputsFrame();   // --record/--replay-inputs: checksums, then the next frame's input
    processTravel();   // after the frame's callbacks: travel never ends a GameMode mid-call
    driveFlowTest();   // after travel, so a step sees what it did
}

void Player::saveAndQuit() {
    shockwave::SaveGames& saves = *session()->saves();
    if (saves.save(m_tool.save)) saves.wait();
    if (const std::string error = saves.lastError(); !error.empty()) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        m_exitCode = 1;
    } else {
        std::printf(
            "Wrote %s (%zu entities, frame %d)\n", m_project.relative(saves.fileFor(m_tool.save)).c_str(),
            m_world.entityCount(), m_saveFrames);
    }
    engine().quit();
}

void Player::benchmark(double dt) {
    constexpr double kWarmUp = 1.0;   // shader caches, first uploads, clocks ramping up
    m_benchmarkTime += dt;
    if (!m_benchmarkMeasuring && m_benchmarkTime >= kWarmUp) {
        // The warm-up is reported on its own, not thrown away (docs/Performance.md).
        m_benchmarkWarmup = engine().frameStats().summary();
        engine().frameStats().clear();
        m_benchmarkMeasuring = true;
        m_benchmarkTime = 0;
    }
    if (m_benchmarkMeasuring) {
        if (++m_benchmarkFrames % 10 == 0) {
            const shockwave::ProcessMemory memory = shockwave::processMemory();
            m_benchmarkCpuPeak = std::max({m_benchmarkCpuPeak, memory.residentBytes, memory.peakResidentBytes});
            m_benchmarkGpuPeak = std::max(m_benchmarkGpuPeak, engine().renderer().memoryReport().gpuBytes());
        }
        const shockwave::UIStats ui = m_ui->stats();   // the previous frame's
        m_uiUpdateMs += ui.updateMs;
        m_uiLayoutMs += ui.layoutMs;
        const shockwave::EffectsStats effects = m_effects->stats();
        m_effectsUpdateMs += effects.updateMs;
        m_effectsBuildMs += effects.buildMs;
        m_particles.waitMs += effects.waitMs;
        m_particles.sortMs += effects.sortMs;
        m_particles.sorted += effects.sortedParticles;
        m_particles.particles += effects.particles;
        m_particles.peakParticles = std::max(m_particles.peakParticles, effects.particles);
        for (int i = 0; i < 3; ++i) m_particles.byPriority[i] += effects.particlesByPriority[i];
        const shockwave::ParticleStats upload = engine().renderer().particleStats();
        m_particles.uploadMs += upload.uploadMs;
        m_particles.uploadBytes += static_cast<double>(upload.uploadBytes);
        for (const auto& pass : engine().renderer().passTimings())   // the latest frame the GPU finished
            if (pass.name == "particles" || pass.name.starts_with("particles (half)"))   // and PT7b's two
                m_particles.gpuMs += pass.gpuMs;
        ++m_uiFrames;
    }
    if (m_benchmarkMeasuring && m_benchmarkTime >= m_tool.benchmarkSeconds) {
        reportBenchmark();
        engine().quit();
    }
}

void Player::reportBenchmark() {
    const shockwave::FrameSummary s = engine().frameStats().summary();
    shockwave::Renderer& renderer = engine().renderer();
    std::printf(
        "benchmark: %s, %zu frames over %.1f s\n"
        "gpu:          %s\n"
        "presentation: %s; %s\n"
        "frame limit:  %s; low latency %s\n"
        "average:      %.1f fps (%.3f ms)\n"
        "1%% low:       %.1f fps\n"
        "0.1%% low:     %.1f fps\n"
        "worst frame:  %.3f ms\n"
        "percentiles:  p50 %.3f ms, p95 %.3f ms, p99 %.3f ms%s\n"
        "jitter:       %.3f ms\n"
        "cpu:          %.3f ms (simulation %.3f, game %.3f, submission %.3f)\n"
        "gpu time:     %.3f ms\n"
        "draws:        %u submitted, %u outside the view (culled)\n"
        "warm-up:      %zu frames, p95 %.3f ms, worst %.3f ms (the first second, apart)\n"
        "memory:       peak %llu MiB process, %llu MiB GPU; %s cache\n",
        m_project.relative(m_project.startupScene).c_str(), s.frames, m_tool.benchmarkSeconds, renderer.gpuName(),
        renderer.presentModeName(), renderer.presentTiming(),
        engine().frameLimit() > 0 ? (std::to_string(static_cast<int>(engine().frameLimit())) + " fps").c_str() : "none",
        engine().lowLatency() ? "on" : "off", s.averageFps, s.averageMs, s.low1Fps, s.low01Fps, s.maxMs, s.p50Ms,
        s.p95Ms, s.p99Ms,
        s.presentFrames == s.frames && s.frames ? " (frame starts; presents agree)" : " (frame starts)", s.jitterMs,
        s.cpuMs, s.simulationMs, s.gameMs, s.submitMs, s.gpuMs, renderer.drawCount(), renderer.culledDraws(),
        m_benchmarkWarmup.frames, m_benchmarkWarmup.p95Ms, m_benchmarkWarmup.maxMs,
        static_cast<unsigned long long>(m_benchmarkCpuPeak >> 20),
        static_cast<unsigned long long>(m_benchmarkGpuPeak >> 20), m_tool.coldCache ? "cold" : "warm");
    for (const auto& pass : renderer.passTimings())
        std::printf("  pass %-24s %.3f ms\n", pass.name.c_str(), static_cast<double>(pass.gpuMs));
    const double frames = static_cast<double>(std::max<size_t>(m_uiFrames, 1));
    const shockwave::UIStats ui = m_ui->stats();
    std::printf(
        "game ui cpu:  %.3f ms update + %.3f ms layout (%u documents, %u draws, %u vertices)\n", m_uiUpdateMs / frames,
        m_uiLayoutMs / frames, ui.visible, ui.drawCommands, ui.vertices);
    const shockwave::EffectsStats effects = m_effects->stats();
    std::printf(
        "effects cpu:  %.3f ms simulation (worker) + %.3f ms build (%u effects, %u particles, %u draws, %u vertices)\n",
        m_effectsUpdateMs / frames, m_effectsBuildMs / frames, effects.playing, effects.particles, effects.batches,
        effects.vertices);
    if (m_particles.peakParticles > 0) {
        // One line per stage, so a particle rewrite can be judged by where the time goes.
        std::printf(
            "particles:    %.0f average, %u peak (cap %d)\n"
            "  simulate    %.3f ms (worker; main thread waited %.3f ms)\n"
            "  build quads %.3f ms (main thread; sorting %.0f particles in it %.3f ms)\n"
            "  upload      %.3f ms (main thread, %.2f MB a frame)\n"
            "  gpu draw    %.3f ms (particles pass)\n"
            "  budget      %llu plays refused, %llu effects stopped for room; last frame %u off screen, %u "
            "beyond max distance\n"
            "  priority    %.0f background, %.0f normal, %.0f important (average particles)\n",
            m_particles.particles / frames, m_particles.peakParticles, m_effects->maxParticles(),
            m_effectsUpdateMs / frames, m_particles.waitMs / frames, m_effectsBuildMs / frames,
            m_particles.sorted / frames, m_particles.sortMs / frames, m_particles.uploadMs / frames,
            m_particles.uploadBytes / frames / 1e6, m_particles.gpuMs / frames,
            static_cast<unsigned long long>(effects.refused), static_cast<unsigned long long>(effects.stoppedForBudget),
            effects.culled, effects.culledFar, m_particles.byPriority[0] / frames, m_particles.byPriority[1] / frames,
            m_particles.byPriority[2] / frames);
    }
    if (const shockwave::AnimationWorld* animation = session() ? session()->animation() : nullptr) {
        const shockwave::AnimationStats a = animation->stats();
        std::printf(
            "animation cpu: %.3f ms last frame (%u animators, %u joints; GPU: the skinning pass)\n",
            static_cast<double>(a.updateMs), a.animators, a.joints);
    }
    if (const shockwave::PhysicsWorld* physics = session() ? session()->physics() : nullptr) {
        if (const shockwave::CosmeticPhysics* cosmetic = physics->cosmetic()) {
            const shockwave::CosmeticStats c = cosmetic->stats();
            std::printf(
                "cosmetic:     %u of %u bodies at the end (%u awake, %u joints)\n", c.bodies, c.budget, c.awake,
                c.joints);
        } else {
            std::printf("cosmetic:     off (cosmetic_bodies 0)\n");
        }
    }
    if (m_tool.benchmarkJson.empty()) return;
    std::ofstream json(m_tool.benchmarkJson, std::ios::trunc);
    auto escape = [](const std::string& text) {
        std::string out;
        for (char c : text) {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out;
    };
    json << "{\n  \"scene\": \"" << escape(m_project.relative(m_project.startupScene)) << "\",\n"
         << "  \"gpu\": \"" << escape(renderer.gpuName()) << "\",\n"
         << "  \"present_mode\": \"" << escape(renderer.presentModeName()) << "\",\n"
         << "  \"present_timing\": \"" << escape(renderer.presentTiming()) << "\",\n"
         << "  \"frame_limit\": " << engine().frameLimit() << ",\n"
         << "  \"low_latency\": " << (engine().lowLatency() ? "true" : "false") << ",\n"
         << "  \"seconds\": " << m_tool.benchmarkSeconds << ",\n"
         << "  \"frames\": " << s.frames << ",\n"
         << "  \"average_fps\": " << s.averageFps << ",\n"
         << "  \"average_ms\": " << s.averageMs << ",\n"
         << "  \"low_1_percent_fps\": " << s.low1Fps << ",\n"
         << "  \"low_0_1_percent_fps\": " << s.low01Fps << ",\n"
         << "  \"worst_ms\": " << s.maxMs << ",\n"
         << "  \"p50_ms\": " << s.p50Ms << ",\n"
         << "  \"p95_ms\": " << s.p95Ms << ",\n"
         << "  \"p99_ms\": " << s.p99Ms << ",\n"
         << "  \"simulation_ms\": " << s.simulationMs << ",\n"
         << "  \"game_ms\": " << s.gameMs << ",\n"
         << "  \"submit_ms\": " << s.submitMs << ",\n"
         << "  \"warmup\": {\"frames\": " << m_benchmarkWarmup.frames << ", \"p95_ms\": " << m_benchmarkWarmup.p95Ms
         << ", \"worst_ms\": " << m_benchmarkWarmup.maxMs << "},\n"
         << "  \"cpu_peak_mib\": " << (m_benchmarkCpuPeak >> 20) << ",\n"
         << "  \"gpu_peak_mib\": " << (m_benchmarkGpuPeak >> 20) << ",\n"
         << "  \"cache\": \"" << (m_tool.coldCache ? "cold" : "warm") << "\",\n"
         << "  \"jitter_ms\": " << s.jitterMs << ",\n"
         << "  \"cpu_ms\": " << s.cpuMs << ",\n"
         << "  \"gpu_ms\": " << s.gpuMs << ",\n"
         << "  \"draws\": " << renderer.drawCount() << ",\n"
         << "  \"culled_draws\": " << renderer.culledDraws() << ",\n"
         << "  \"gpu_memory_bytes\": " << renderer.memoryReport().gpuBytes() << ",\n"
         << "  \"ui_update_ms\": " << m_uiUpdateMs / frames << ",\n"
         << "  \"ui_layout_ms\": " << m_uiLayoutMs / frames << ",\n"
         << "  \"effects_update_ms\": " << m_effectsUpdateMs / frames << ",\n"
         << "  \"effects_build_ms\": " << m_effectsBuildMs / frames << ",\n"
         << "  \"particles\": {\"average\": " << m_particles.particles / frames
         << ", \"peak\": " << m_particles.peakParticles << ", \"cap\": " << m_effects->maxParticles()
         << ", \"refused\": " << effects.refused << ", \"stopped_for_budget\": " << effects.stoppedForBudget
         << ", \"culled\": " << effects.culled << ", \"culled_far\": " << effects.culledFar << ", \"by_priority\": ["
         << m_particles.byPriority[0] / frames << ", " << m_particles.byPriority[1] / frames << ", "
         << m_particles.byPriority[2] / frames << "]" << ", \"simulate_ms\": " << m_effectsUpdateMs / frames
         << ", \"wait_ms\": " << m_particles.waitMs / frames << ", \"build_ms\": " << m_effectsBuildMs / frames
         << ", \"sort_ms\": " << m_particles.sortMs / frames
         << ", \"sorted_particles\": " << m_particles.sorted / frames
         << ", \"upload_ms\": " << m_particles.uploadMs / frames
         << ", \"upload_bytes\": " << m_particles.uploadBytes / frames << ", \"gpu_ms\": " << m_particles.gpuMs / frames
         << "},\n"
         << "  \"passes\": [";
    const auto& passes = renderer.passTimings();
    for (size_t i = 0; i < passes.size(); ++i) {
        json << (i ? ", " : "") << "{\"name\": \"" << escape(passes[i].name) << "\", \"gpu_ms\": " << passes[i].gpuMs
             << "}";
    }
    json << "]\n}\n";
    std::printf("Wrote %s\n", m_tool.benchmarkJson.string().c_str());
}

void Player::onRender(shockwave::Renderer& renderer, double alpha) {
    // The game looks through its primary Camera, wherever gameplay has moved it (or the
    // one --camera names).
    glm::mat4 view, projection;
    const shockwave::Entity camera = m_world.alive(m_toolCamera) ? m_toolCamera : shockwave::primaryCamera(m_world);
    // A different camera is a different view: nothing carries over from the last one.
    if (!m_view.valid() || camera != m_viewCamera) {
        m_view = shockwave::RenderViewId::create();
        m_viewCamera = camera;
    }
    // --render-draft draws only the frames it saves. In the others the camera looks at nothing,
    // from far away and in a view of its own, so no picture has history to blend.
    const bool skipped = m_tool.renderDraft && !m_renderPicture;
    if (skipped && !m_skippedView.valid()) m_skippedView = shockwave::RenderViewId::create();
    if (skipped) {
        const glm::vec3 away(0, -1.0e5f, 0);
        renderer.setCamera(
            glm::lookAt(away, away - glm::vec3(0, 1, 0), glm::vec3(0, 0, -1)),
            m_camera.projection(renderer.aspectRatio()), m_skippedView);
    } else if (shockwave::cameraMatrices(m_world, camera, renderer.aspectRatio(), view, projection)) {
        renderer.setCamera(view, projection, m_view);
    } else {
        renderer.setCamera(m_camera.view(), m_camera.projection(renderer.aspectRatio()), m_view);
    }
    const double now = engine().frameStartSeconds();
    m_reflections.update(m_world, engine().assets(), renderer, now - m_bakedLightingTime);
    m_bakedLighting.update(m_world, engine().assets(), renderer, now - m_bakedLightingTime);
    m_bakedLightingTime = now;
    if (m_reflectionCapture && driveReflectionCapture(renderer)) return;
    // Wind (W2a) sways on the frames' clock, so a fixed-step run sways the same each time.
    if (!m_renderWaiting) m_windSeconds += m_frameDt;
    renderer.setWindTime(float(m_windSeconds));
    shockwave::renderWorld(m_world, renderer, engine().jobs(), alpha, &engine().assets(), &m_bakedLighting);
    if (m_postProcess) shockwave::updatePostProcess(m_world, renderer, *m_postProcess, float(m_frameDt));
    m_effects->render(renderer);
    if (session()) m_ui->render(renderer);   // over the tonemapped scene, at native resolution
    if (m_shell) m_shell->render(renderer);   // the application's screens, over everything
    if (m_tool.showNavMesh && session() && session()->navigation()) {
        const shockwave::NavMeshOverlay::Style style;
        m_navOverlay.drawMesh(renderer, session()->navigation()->sharedNavMesh(), style);
        m_navOverlay.drawLinks(renderer, engine().assets(), session()->navigation()->sharedNavMesh(), style);
        m_navOverlay.drawPaths(renderer, engine().assets(), *session()->navigation(), m_world, style);
    }
    if (m_tool.showAIView && session()) shockwave::drawAIOverlay(renderer, engine().assets(), m_world);
}

void Player::onShutdown() {
    endInputs();
    m_navOverlay.release(engine().renderer());
    m_bakedLighting.release();
    m_reflections.release();
    if (m_tool.printFrame) std::printf("Render graph (last frame):\n%s", engine().renderer().frameGraph().c_str());
    if (session()) SW_LOG(shockwave::LogGame, Info, "simulation ticks: {}", session()->ticks());
    endFlowTest();   // a scenario still running when the player stops has failed
    m_shell.reset();
    if (m_levels) m_levels->stop();
    m_levels.reset();
    m_applicationAssets.release();
    m_surfaceAssets.release();
    m_sceneAssets.release();
    // Let the GPU finish with what was unloaded, so the report shows nothing pending.
    if (m_assetLoader) engine().renderer().flushFrees();
    writeLoadReport();   // after Stop, so it shows what stayed resident (nothing should)
    if (m_previewHost) m_previewHost->stop();
    m_previewHost.reset();
    // The session's transport and auth sessions were Steam's: Steam goes after them.
    m_match.leave();
    if (m_steam) m_steam->shutdown();
    m_steam.reset();
    if (m_capture) {
        std::printf(
            "net capture: %llu records in %s\n", static_cast<unsigned long long>(m_capture->recordsWritten()),
            m_tool.netCapture.string().c_str());
        m_capture->close();
    }
    if (m_instance) m_instance->shutdown();
    m_ui.reset();
    m_effects.reset();
    m_postProcess.reset();
}

void Player::takeScreenshot() {
    auto& renderer = engine().renderer();
    ++m_frame;
    if (!m_screenshotRequested) {
        if (m_frame >= m_tool.screenshotFrame) {
            renderer.requestScreenshot(m_tool.screenshot.string());
            m_screenshotRequested = true;
        }
    } else if (!renderer.screenshotPending()) {
        if (renderer.screenshotResult().empty()) {
            std::printf(
                "Wrote %s (%ux%u, %u lights)\n", m_tool.screenshot.string().c_str(), renderer.renderWidth(),
                renderer.renderHeight(), renderer.lightCount());
        } else {
            std::fprintf(stderr, "Player: %s\n", renderer.screenshotResult().c_str());
            m_exitCode = 1;
        }
        engine().quit();
    }
}

}   // namespace player
