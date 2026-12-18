// Input replays (docs/InputReplays.md): a developer tool for reproducing bugs in games that
// don't use the network layer, not a player feature. --record-inputs writes what the
// devices gave each frame (keys, mouse buttons and motion, a gamepad), in the binding
// vocabulary flow tests use, with a checksum of the world every 300 frames.
// --replay-inputs feeds it back through Input::inject on the same frames, from the same
// level, and stops at the first checksum that differs. Both run one fixed tick a frame.
// Agreement is promised only for the same build on the same machine.

#include "Player.h"

#include <Engine/SceneFile.h>
#include <Input/Input.h>
#include <Input/InputBinding.h>
#include <Network/Sha256.h>

#include <charconv>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

namespace {

constexpr const char* kHeader = "shockwave_inputs 1";

std::string hex(const shockwave::net::Sha256Digest& d) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (uint8_t b : d) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

// The device state a frame read, as bindings and their values (0 let go, 1 held; axes as
// Range::Full, 0..1 with 0.5 at rest).
std::map<std::string, float> deviceState(const shockwave::Input& input) {
    using shockwave::InputBinding;
    std::map<std::string, float> out;
    auto add = [&](InputBinding b, float value) {
        std::string text = shockwave::formatBinding(b), error;
        InputBinding back;
        if (shockwave::parseBinding(text, back, error) && back == b) out[text] = value;
    };
    for (uint16_t k = 1; k < 512; ++k)
        if (input.isKeyDown(shockwave::Key(k))) add({.source = InputBinding::Source::Key, .code = k}, 1);
    for (uint16_t m = 1; m <= 5; ++m)
        if (input.isMouseDown(shockwave::MouseButton(m))) add({.source = InputBinding::Source::Mouse, .code = m}, 1);
    const shockwave::InputDevice* pad = nullptr;
    for (const shockwave::InputDevice& d : input.devices())
        if (d.kind == shockwave::InputDevice::Kind::Gamepad && (!pad || d.id == shockwave::Input::kVirtualGamepadId))
            pad = &d;
    if (pad) {
        for (uint16_t b = 0; b < pad->buttons.size(); ++b)
            if (pad->buttons[b]) add({.source = InputBinding::Source::GamepadButton, .code = b}, 1);
        for (uint16_t a = 0; a < pad->axes.size() && a < uint16_t(shockwave::GamepadAxis::Count); ++a)
            if (pad->axes[a] != 0)
                add({.source = InputBinding::Source::GamepadAxis, .code = a, .range = InputBinding::Range::Full},
                    (pad->axes[a] + 1.0f) * 0.5f);
    }
    return out;
}

}   // namespace

std::string Player::worldChecksum() {
    std::ostringstream text;
    shockwave::writeScene(text, m_world, engine().assets());
    const std::string bytes = text.str();
    return hex(shockwave::net::sha256(std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())));
}

void Player::startInputs() {
    const std::string level = m_levels ? m_levels->currentLevel().level : std::string();
    if (!m_tool.recordInputs.empty()) {
        m_inputsOut = std::make_unique<std::ofstream>(m_tool.recordInputs, std::ios::binary | std::ios::trunc);
        if (!*m_inputsOut) throw std::runtime_error("--record-inputs: can't write " + m_tool.recordInputs.string());
        *m_inputsOut << kHeader
                     << "\n# A developer tool's recording (docs/InputReplays.md): the same build, on "
                        "the same machine, only.\nproject "
                     << m_project.name << "\nlevel " << level << "\n";
        SW_LOG(shockwave::LogGame, Info, "Recording inputs to {}", m_tool.recordInputs.string());
        return;
    }
    std::ifstream in(m_tool.replayInputs, std::ios::binary);
    if (!in) throw std::runtime_error("--replay-inputs: can't read " + m_tool.replayInputs.string());
    std::string line;
    // A file edited on Windows keeps its CRLF line ends: read them as LF.
    auto next = [&]() -> bool {
        if (!std::getline(in, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    };
    if (!next() || line != kHeader)
        throw std::runtime_error("--replay-inputs: " + m_tool.replayInputs.string() + " isn't an input recording");
    int number = 1;
    auto bad = [&](const std::string& why) {
        return std::runtime_error(
            "--replay-inputs: " + m_tool.replayInputs.string() + ":" + std::to_string(number) + ": " + why);
    };
    while (next()) {
        ++number;
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        std::string first;
        row >> first;
        if (first == "project" || first == "level") {
            std::string value;
            std::getline(row >> std::ws, value);
            if (first == "level" && value != level)
                throw bad(
                    "recorded in level \"" + value + "\", but this run starts in \"" + level +
                    "\" (start it with --level " + value + ")");
            continue;
        }
        if (first == "end") {
            if (!(row >> m_inputsEnd)) throw bad("end needs a frame count");
            continue;
        }
        uint64_t frame = 0;
        if (auto [p, ec] = std::from_chars(first.data(), first.data() + first.size(), frame);
            ec != std::errc{} || p != first.data() + first.size())
            throw bad("expected a frame number, project, level or end");
        std::string kind;
        row >> kind;
        InputStep step;
        step.frame = frame;
        if (kind == "hold") {
            step.kind = InputStep::Kind::Hold;
            std::string text, error;
            if (!(row >> step.value)) throw bad("hold needs a value");
            std::getline(row >> std::ws, text);
            if (!shockwave::parseBinding(text, step.binding, error)) throw bad(error);
        } else if (kind == "look") {
            step.kind = InputStep::Kind::Look;
            if (!(row >> step.look.x >> step.look.y)) throw bad("look needs x and y");
        } else if (kind == "check") {
            step.kind = InputStep::Kind::Check;
            if (!(row >> step.checksum)) throw bad("check needs a checksum");
        } else {
            throw bad("unknown step \"" + kind + "\"");
        }
        m_inputSteps.push_back(std::move(step));
    }
    SW_LOG(
        shockwave::LogGame, Info, "Replaying {} input steps from {}", m_inputSteps.size(),
        m_tool.replayInputs.string());
    injectInputs(0);   // frame 0's, before its update
}

void Player::injectInputs(uint64_t frame) {
    shockwave::Input& input = engine().input();
    for (; m_inputCursor < m_inputSteps.size() && m_inputSteps[m_inputCursor].frame <= frame; ++m_inputCursor) {
        const InputStep& s = m_inputSteps[m_inputCursor];
        if (s.kind == InputStep::Kind::Check) break;   // checked after its frame
        if (s.kind == InputStep::Kind::Hold) input.inject(s.binding, s.value);
        if (s.kind == InputStep::Kind::Look) input.injectMouseMotion(s.look);
    }
}

// Start of a frame: what the devices gave it, as changes from the frame before.
void Player::recordInputsFrame() {
    if (!m_inputsOut) return;
    const shockwave::Input& input = engine().input();
    std::map<std::string, float> now = deviceState(input);
    for (const auto& [binding, value] : m_inputsHeld)
        if (!now.count(binding))   // let go: a stick back at rest reads 0.5 as Range::Full
            *m_inputsOut << m_inputFrame << " hold " << (binding.rfind("pad_axis", 0) == 0 ? "0.5" : "0") << " "
                         << binding << "\n";
    for (const auto& [binding, value] : now) {
        const auto was = m_inputsHeld.find(binding);
        if (was == m_inputsHeld.end() || was->second != value)
            *m_inputsOut << m_inputFrame << " hold " << value << " " << binding << "\n";
    }
    m_inputsHeld = std::move(now);
    if (const glm::vec2 d = input.mouseDelta(); d.x != 0 || d.y != 0)
        *m_inputsOut << m_inputFrame << " look " << d.x << " " << d.y << "\n";
}

// End of a frame: every 300th, the world's checksum (recorded, or compared); then the next
// frame's inputs go in, applied by its update.
void Player::finishInputsFrame() {
    if (!m_inputsOut && m_inputSteps.empty() && m_tool.replayInputs.empty()) return;
    const uint64_t frame = m_inputFrame++;
    if (frame % kInputCheckFrames == 0) {
        const std::string sum = worldChecksum();
        if (m_inputsOut) *m_inputsOut << frame << " check " << sum << "\n";
        if (!m_tool.replayInputs.empty()) {
            while (m_inputCursor < m_inputSteps.size() && m_inputSteps[m_inputCursor].frame == frame &&
                   m_inputSteps[m_inputCursor].kind == InputStep::Kind::Check) {
                const InputStep& s = m_inputSteps[m_inputCursor++];
                if (s.checksum != sum) {
                    std::fprintf(
                        stderr, "Player: --replay-inputs: the world differs at tick %llu: recorded %s, now %s\n",
                        static_cast<unsigned long long>(frame), s.checksum.substr(0, 16).c_str(),
                        sum.substr(0, 16).c_str());
                    m_exitCode = 1;
                    engine().quit();
                    return;
                }
                ++m_inputChecksAgreed;
            }
        }
    }
    if (!m_tool.replayInputs.empty()) {
        if (m_inputsEnd > 0 && m_inputFrame >= m_inputsEnd) {
            std::printf(
                "inputs replayed: %llu frames, %llu checksums agreed\n", static_cast<unsigned long long>(m_inputFrame),
                static_cast<unsigned long long>(m_inputChecksAgreed));
            engine().quit();
            return;
        }
        injectInputs(m_inputFrame);
    }
}

void Player::endInputs() {
    if (!m_inputsOut) return;
    *m_inputsOut << "end " << m_inputFrame << "\n";
    m_inputsOut->close();
    std::printf(
        "inputs recorded: %llu frames to %s\n", static_cast<unsigned long long>(m_inputFrame),
        m_tool.recordInputs.string().c_str());
    m_inputsOut.reset();
}

}   // namespace player
