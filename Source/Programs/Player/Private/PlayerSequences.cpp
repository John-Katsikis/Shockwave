// The player's sequence tools: --sequences lists every .swsequence in Content with its
// duration, bindings, tracks, keys and problems, and --check checks every SequencePlayer
// in a scene against that scene and every .swsequence by itself. See docs/Sequences.md.
#include "Player.h"

#include <Engine/Components.h>
#include <Engine/EntityRef.h>
#include <GameFramework/PlaySession.h>
#include <Renderer/Renderer.h>
#include <Sequencer/Sequence.h>
#include <Sequencer/SequenceWorld.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

namespace {

std::vector<std::string> sequenceFiles(const fs::path& content) {
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(content, ec))
        if (entry.is_regular_file(ec) && entry.path().extension() == ".swsequence")
            files.push_back(entry.path().lexically_relative(content).generic_string());
    std::sort(files.begin(), files.end());
    return files;
}

// A file's problems on its own: it parses, and its tracks name fields that can be keyed
// with values that fit. Entity bindings need a scene, so they're checked with one.
std::vector<shockwave::Diagnostic>
fileProblems(const shockwave::SequenceData& data, const std::string& shown, const shockwave::Assets& assets) {
    std::vector<shockwave::Diagnostic> all, kept;
    shockwave::World none;
    shockwave::validateSequence(data, none, &assets, shown, all);
    for (shockwave::Diagnostic& d : all)
        if (d.code != "SequenceBindingMissing" && d.code != "SequenceMissingComponent") kept.push_back(std::move(d));
    return kept;
}

}   // namespace

int Player::listSequences() {
    const fs::path content = m_project.assetFolder;
    const std::string folder = m_project.relative(content) + "/";
    std::vector<std::string> files = m_tool.sequenceFiles.empty() ? sequenceFiles(content) : m_tool.sequenceFiles;
    const shockwave::Assets& assets = engine().assets();
    bool failed = false;
    std::ostringstream out;
    out << "{\n  \"sequences\": [";
    size_t written = 0;
    for (const std::string& path : files) {
        const std::string shown = folder + path;
        shockwave::SequenceData data;
        shockwave::Diagnostic error;
        std::vector<shockwave::Diagnostic> problems;
        const bool read = shockwave::readSequence(content / path, shown, data, error);
        if (read)
            problems = fileProblems(data, shown, assets);
        else
            problems.push_back(error);
        size_t spawns = 0;
        for (const auto& b : data.bindings) spawns += b.kind == shockwave::SequenceBinding::Kind::Spawn;
        if (read)
            std::printf(
                "%s: %.3f s, %zu binding%s (%zu spawned), %zu track%s, %zu key%s, %zu event%s, %zu camera line%s, %zu "
                "sound%s\n",
                shown.c_str(), double(data.duration), data.bindings.size(), data.bindings.size() == 1 ? "" : "s",
                spawns, data.tracks.size(), data.tracks.size() == 1 ? "" : "s", data.keyCount(),
                data.keyCount() == 1 ? "" : "s", data.events.size(), data.events.size() == 1 ? "" : "s",
                data.cameras.size(), data.cameras.size() == 1 ? "" : "s", data.audio.size(),
                data.audio.size() == 1 ? "" : "s");
        for (const auto& p : problems) {
            std::printf("  %s %s\n", shockwave::diagnosticSeverityName(p.severity), p.text().c_str());
            failed = failed || p.error();
        }
        out << (written++ ? ",\n    " : "\n    ") << "{\"file\": " << shockwave::diagnosticJsonString(shown)
            << ", \"ok\": " << (read ? "true" : "false") << ", \"duration\": " << data.duration
            << ", \"bindings\": " << data.bindings.size() << ", \"spawned\": " << spawns
            << ", \"tracks\": " << data.tracks.size() << ", \"keys\": " << data.keyCount()
            << ", \"events\": " << data.events.size() << ", \"cameras\": " << data.cameras.size()
            << ", \"audio\": " << data.audio.size() << ", \"subtitles\": " << data.subtitles.size()
            << ", \"problems\": [";
        for (size_t i = 0; i < problems.size(); ++i) out << (i ? ", " : "") << shockwave::diagnosticJson(problems[i]);
        out << "]}";
    }
    out << (written ? "\n  ]" : "]") << ",\n  \"ok\": " << (failed ? "false" : "true") << "\n}\n";
    if (files.empty()) std::printf("no sequences in %s\n", m_project.relative(content).c_str());
    if (!m_tool.benchmarkJson.empty()) {
        if (m_tool.benchmarkJson == "-")
            std::fputs(out.str().c_str(), stdout);
        else
            std::ofstream(m_tool.benchmarkJson) << out.str();
    }
    return failed ? 1 : 0;
}

void Player::checkSequences(shockwave::World& world, const std::string& scene, std::vector<std::string>& problems) {
    const fs::path content = m_project.assetFolder;
    const std::string folder = m_project.relative(content) + "/";
    bool any = false;
    world.each<const shockwave::SequencePlayer>([&](shockwave::Entity e, const shockwave::SequencePlayer& player) {
        any = true;
        const auto* name = world.get<shockwave::Name>(e);
        const std::string where = scene + ": entity '" + (name ? name->value : "?") + "': ";
        if (player.sequence.empty()) {
            problems.push_back(where + "SequencePlayer names no sequence");
            return;
        }
        shockwave::SequenceData data;
        shockwave::Diagnostic error;
        if (!shockwave::readSequence(content / player.sequence, folder + player.sequence, data, error)) {
            problems.push_back(where + error.text());
            return;
        }
        std::vector<shockwave::Diagnostic> found;
        shockwave::validateSequence(data, world, &engine().assets(), folder + player.sequence, found);
        for (const auto& d : found) {
            if (d.error())
                problems.push_back(where + d.text());
            else
                std::printf("warning %s%s\n", where.c_str(), d.text().c_str());
        }
    });
    // Rule 3: sequences aren't synchronised online.
    if (const shockwave::ComponentInfo* network = shockwave::findComponent("NetworkObject"); any && network) {
        bool networked = false;
        world.forEachEntity([&](shockwave::Entity e) { networked = networked || network->has(world, e); });
        if (networked)
            std::printf(
                "warning %s: has a SequencePlayer and NetworkObjects: sequences play on each machine on its own and "
                "aren't synchronised (docs/Sequences.md)\n",
                scene.c_str());
    }
}

// Every .swsequence in Content by itself, as prefabs are.
void Player::checkSequenceFiles(std::vector<std::string>& problems) {
    const fs::path content = m_project.assetFolder;
    const std::string folder = m_project.relative(content) + "/";
    for (const std::string& path : sequenceFiles(content)) {
        const std::string shown = folder + path;
        shockwave::SequenceData data;
        shockwave::Diagnostic error;
        if (!shockwave::readSequence(content / path, shown, data, error)) {
            problems.push_back(error.text());
            continue;
        }
        const size_t before = problems.size();
        for (const auto& d : fileProblems(data, shown, engine().assets())) {
            if (d.error())
                problems.push_back(d.text());
            else
                std::printf("warning %s\n", d.text().c_str());
        }
        if (problems.size() == before) std::printf("ok %s\n", shown.c_str());
    }
}

}   // namespace player

namespace player {

// --render-sequence: plays the named sequence from the start, one tick a frame.
void Player::startRenderSequence() {
    shockwave::SequenceWorld* sequences = session() ? session()->sequences() : nullptr;
    const shockwave::EntityRef player = shockwave::findEntity(m_world, m_tool.renderSequence);
    if (!sequences || !player || !m_world.has<shockwave::SequencePlayer>(player.entity()))
        throw UsageError(
            "--render-sequence: the scene has no SequencePlayer entity named \"" + m_tool.renderSequence + "\"");
    std::error_code ec;
    fs::create_directories(m_tool.renderOut, ec);
    if (ec) throw std::runtime_error("--out " + m_tool.renderOut.string() + ": " + ec.message());
    m_renderPlayer = player.entity();
    m_renderTicks = std::max(1, int(m_project.tickRate / m_tool.renderFps + 0.5));
    if (!sequences->play(m_renderPlayer))
        throw std::runtime_error("--render-sequence: " + m_tool.renderSequence + "'s sequence can't play");
}

// After each frame's tick: every m_renderTicks ticks, a picture. While it's being saved
// the game is paused (no ticks, no effects, no wind), so every picture shows exactly its
// tick whatever the GPU's timing.
void Player::renderSequenceFrame() {
    shockwave::Renderer& renderer = engine().renderer();
    shockwave::SequenceWorld* sequences = session() ? session()->sequences() : nullptr;
    if (!sequences) return;
    ++m_renderFrame;
    m_renderPicture = false;
    if (m_renderWaiting) {
        if (renderer.screenshotPending()) return;
        if (!renderer.screenshotResult().empty()) {
            std::fprintf(stderr, "Player: %s\n", renderer.screenshotResult().c_str());
            m_exitCode = 1;
            engine().quit();
            return;
        }
        ++m_renderIndex;
        m_renderWaiting = false;
        if (m_renderLast) {
            std::printf(
                "Wrote %d frames to %s (%ux%u, %d fps)\n", m_renderIndex, m_tool.renderOut.string().c_str(),
                renderer.renderWidth(), renderer.renderHeight(), m_tool.renderFps);
            engine().quit();
            return;
        }
        session()->start();   // resumes
        m_renderNext = m_renderFrame + m_renderTicks;
        return;
    }
    if (m_renderFrame < m_renderNext) return;
    char name[32];
    std::snprintf(name, sizeof name, "frame_%06d.png", m_renderIndex);
    renderer.requestScreenshot((m_tool.renderOut / name).string());
    m_renderLast = !sequences->playing(m_renderPlayer);
    session()->pause();
    m_renderWaiting = true;
    m_renderPicture = true;
}

}   // namespace player
