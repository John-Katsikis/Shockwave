#include "Editor.h"

#include "GraphicsGuide.h"

#include <Core/Diagnostics.h>

#include <charconv>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <stdexcept>

// Shockwave Editor.
//   editor [project folder | project.swproject | scene.swscene | prefab.swprefab] [options]
//
// With nothing given it opens the project in the working folder (or a folder above it),
// else the last project, else the project hub. A scene or prefab opens inside its project.
//
// Options:
//   --project path         the project to open (same as giving it first)
//   --assets folder        import this folder instead of the project's assets
//   --theme file.swtheme   UI theme for this run (Preferences sets the usual one)
//   --uncapped             vsync off for this run
//   --renderer name        renderer plugin to start with (Build > Renderer sets the usual one)
//   --gpu name|number      GPU to render on for this run (Preferences sets the usual one)
//   --content-folder path  show a folder inside Content on startup
//   --preferences          show the Preferences window on startup
//   --graphics-guide       show the graphics implementation guide on startup
//   --network              show the Network window on startup
//   --lighting             show the Lighting (bake) window on startup
//   --release              show Project > Release readiness on startup
//   --levels               show Project > Levels on startup
//   --residency            show Window > Resource residency on startup
//   --runtime-flow         show Window > Runtime flow on startup
//   --player-settings      show Window > Player Settings on startup
//   --package-release      package the game for release from Build > Package game, then exit (tests)
//   --preview-language fr  preview the game's text in a language (Player Settings)
//   --preview-ui-scale 1.5 preview an interface size (Player Settings)
//   --graphics-guide-path  print the guide path and exit without starting the engine
//   --prefs file           preferences file to use instead of the user's (tests)
//   --play                 press Play once the scene is open (tests)
//   --select N             select the Nth entity of the scene (screenshots)
//   --circuit path         open a .swcircuit (inside Content) in the Circuits window
//   --level-authoring      add, furnish, duplicate and validate levels, print the findings (tests)
//   --frames N             quit after N frames (smoke tests)
int main(int argc, char** argv) {
    try {
        shockwave::EngineConfig config;
        config.window.title = "Shockwave Editor";
        config.window.width = 1600;
        config.window.height = 900;
        config.gui = true;
        config.quitOnEscape = false;
        config.showFpsInTitle = false;

        editor::EditorOptions options;
        options.prefsPath = editor::defaultPreferencesPath();
        bool uncapped = false;
        bool noCrashHandler = false;   // --no-crash-handler
        std::string renderer;   // --renderer
        std::string gpu;   // --gpu
        auto integer = [](const std::string& text, const char* flag, int minimum) {
            int value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value < minimum)
                throw std::runtime_error(std::string("Invalid value for ") + flag);
            return value;
        };
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            auto value = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            if (arg == "--project")
                options.path = value();
            else if (arg == "--assets")
                options.assetFolder = value();
            else if (arg == "--theme")
                options.theme = value();
            else if (arg == "--content-folder") {
                options.contentFolder = value();
                options.focusContent = true;
            } else if (arg == "--preferences")
                options.showPreferences = true;
            else if (arg == "--graphics-guide")
                options.showGraphicsGuide = true;
            else if (arg == "--network")
                options.showNetwork = true;
            else if (arg == "--release")
                options.showRelease = true;
            else if (arg == "--levels")
                options.showLevels = true;
            else if (arg == "--residency")
                options.showResidency = true;
            else if (arg == "--runtime-flow")
                options.showRuntimeFlow = true;
            else if (arg == "--diagnostics")
                options.showDiagnostics = true;
            else if (arg == "--no-crash-handler")
                noCrashHandler = true;
            else if (arg == "--player-settings")
                options.showPlayerSettings = true;
            else if (arg == "--package-release")
                options.packageRelease = true;
            else if (arg == "--preview-language")
                options.previewLanguage = value();
            else if (arg == "--preview-ui-scale") {
                options.previewUiScale = std::stof(value());
                if (!(options.previewUiScale >= 0.75f && options.previewUiScale <= 2.0f))
                    throw std::runtime_error("--preview-ui-scale is 0.75..2");
            } else if (arg == "--lighting")
                options.showLighting = true;
            else if (arg == "--graphics-guide-path") {
                const auto path = editor::graphicsGuidePath();
                if (path.empty()) throw std::runtime_error("Graphics guide not found; rebuild the editor target");
                std::puts(path.string().c_str());
                return 0;
            } else if (arg == "--prefs")
                options.prefsPath = value();
            else if (arg == "--frames")
                config.maxFrames = integer(value(), "--frames", 1);
            else if (arg == "--select")
                options.selectOnStart = integer(value(), "--select", 0);
            else if (arg == "--uncapped")
                uncapped = true;
            else if (arg == "--renderer")
                renderer = value();
            else if (arg == "--gpu")
                gpu = value();
            else if (arg == "--play")
                options.playOnStart = true;
            else if (arg == "--level-cycles")
                options.levelCycles = integer(value(), "--level-cycles", 1);
            else if (arg == "--level-authoring")
                options.levelAuthoring = true;
            else if (arg == "--foliage-stroke")
                options.foliageStroke = true;
            else if (arg == "--circuit")
                options.circuitOnStart = value();
            else if (arg == "--material-graph")
                options.materialGraphOnStart = value();
            else if (arg == "--material-graph-test")
                options.materialGraphTest = true;
            else if (arg == "--material")
                options.materialOnStart = value();
            else if (arg == "--material-preview-test")
                options.materialPreviewTest = true;
            else if (arg == "--pcg-graph")
                options.pcgGraphOnStart = value();
            else if (arg == "--pcg-graph-test")
                options.pcgGraphTest = true;
            else if (arg == "--sequencer")
                options.sequencerOnStart = value();
            else if (arg == "--sequencer-test")
                options.sequencerTest = true;
            else if (arg == "--outside-change-test")
                options.outsideChangeTest = true;
            else if (arg == "--help") {
                std::puts("editor [project folder | project.swproject | scene.swscene | prefab.swprefab]\n"
                          "       [--project path] [--assets folder] [--content-folder path] [--preferences]\n"
                          "       [--theme file] [--uncapped] [--renderer name] [--gpu name|number] [--prefs file]\n"
                          "       [--play] [--select N] [--circuit path] [--level-cycles N] [--level-authoring]\n"
                          "       [--foliage-stroke] [--material-graph path] [--material-graph-test]\n"
                          "       [--material path] [--material-preview-test]\n"
                          "       [--sequencer path] [--sequencer-test] [--outside-change-test]\n"
                          "       [--graphics-guide] [--graphics-guide-path] [--network] [--lighting] [--release]\n"
                          "       [--levels] [--residency] [--runtime-flow] [--diagnostics] [--no-crash-handler] "
                          "[--frames N]");
                return 0;
            } else if (!arg.empty() && arg[0] != '-')
                options.path = arg;
            else
                throw std::runtime_error("Unknown option: " + arg);
        }
        std::error_code ec;
        if (options.path.empty()) {
            if (const auto found = shockwave::findProjectFile(std::filesystem::current_path(ec)))
                options.path = found->string();
        }

        std::string error;
        // Diagnostics (docs/Diagnostics.md): a log file, crash reports and the session
        // marker, beside the editor's preferences.
        shockwave::diagnostics::startRecording();
        shockwave::diagnostics::setContext("program", "editor");
        if (!options.prefsPath.empty()) {
            const std::filesystem::path folder = std::filesystem::path(options.prefsPath).parent_path();
            if (!noCrashHandler && !shockwave::diagnostics::installCrashHandler({folder / "Crashes", "editor"}, error))
                std::fprintf(stderr, "Editor: no crash reports this run: %s\n", error.c_str());
            shockwave::diagnostics::LogFileOptions logFile;
            logFile.folder = folder / "Logs";
            logFile.name = "editor";
            if (!shockwave::diagnostics::openLogFile(logFile, error))
                std::fprintf(stderr, "Editor: no log file this run: %s\n", error.c_str());
            shockwave::diagnostics::PreviousSession previous;
            if (shockwave::diagnostics::beginSession(folder / "Logs", folder / "Crashes", "editor", previous, error) &&
                previous.found && !previous.stillRunning)
                std::fprintf(stderr, "Editor: the last session didn't end cleanly (Window > Diagnostics)\n");
        }
        if (!editor::loadPreferences(options.prefsPath, options.prefs, error)) {
            std::fprintf(stderr, "Editor: preferences not loaded (using defaults): %s\n", error.c_str());
        }
        if (!options.theme.empty())
            config.guiTheme = options.theme;
        else if (!options.prefs.theme.empty())
            config.guiTheme = options.prefs.theme;
        config.window.vsync = options.prefs.vsync && !uncapped;
        config.guiViewports = options.prefs.detachablePanels;
        if (uncapped) options.prefs.vsync = false, options.prefs.frameLimit = 0;
        // The renderer can be swapped and reloaded while the editor runs (Build menu).
        config.swappableRenderer = true;
        if (!renderer.empty()) options.prefs.renderer = renderer;
        config.renderer = options.prefs.renderer;
        // The GPU: --gpu, else SHOCKWAVE_GPU from the shell, else Preferences.
        if (!gpu.empty())
            shockwave::setRequestedGpu(gpu);
        else if (shockwave::requestedGpu().empty() && !options.prefs.gpu.empty())
            shockwave::setRequestedGpu(options.prefs.gpu);

        std::unique_ptr<shockwave::Engine> started;
        try {
            started = std::make_unique<shockwave::Engine>(config);
        } catch (const std::exception& e) {
            if (config.renderer == "vulkan") throw;
            std::fprintf(
                stderr, "Editor: the %s renderer didn't start (%s); using vulkan\n", config.renderer.c_str(), e.what());
            config.renderer = options.prefs.renderer = "vulkan";
            started = std::make_unique<shockwave::Engine>(config);
        }
        shockwave::Engine& engine = *started;
        editor::Editor editor(std::move(options));
        engine.run(editor);
        shockwave::diagnostics::endSession();
        if (editor.exitCode()) return editor.exitCode();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Editor: %s\n", e.what());
        shockwave::diagnostics::endSession();
        return 1;
    }
    return 0;
}
