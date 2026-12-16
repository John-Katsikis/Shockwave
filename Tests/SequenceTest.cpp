// Sequences without a GPU (CN1): the .swsequence grammar and its line numbers, a round
// trip through sequenceText, evaluation at exact times (linear, smooth, step, rotation),
// fields untouched before their first key, events and skip, spawned entities, a save made
// mid-sequence, determinism, --check's problems and the off switch.
#include <Sequencer/Sequence.h>
#include <Sequencer/SequenceWorld.h>

#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

bool near(float a, float b, float tolerance = 1e-4f) { return std::abs(a - b) <= tolerance; }

// The line a parse error is reported on, or 0 if it parsed.
int errorLine(const std::string& text) {
    SequenceData data;
    Diagnostic error;
    if (parseSequence(text, "test.swsequence", data, error)) return 0;
    std::cout << "  expected error: " << error.text() << "\n";
    return error.line;
}

const char* kSequence = R"(swsequence 1
duration 4
bind hero entity "Hero"
bind box spawn "Prefabs/Box.swprefab" at 1 2 3   # made while it plays

track hero Transform.position
  key 0 0 0 0
  key 2 10 0 0
track hero Transform.scale
  key 0 1 1 1
  key 4 2 2 2 smooth
track hero Transform.rotation
  key 0 0 0 0
  key 2 0 90 0
track hero MeshRenderer.visible
  key 0 1
  key 2 0
track hero MeshRenderer.tint
  key 3 1 0 0 1

event 0.5 a
event 1 b
event 1 c
event 3.5 d
)";

const char* kBox = R"(shockwave_prefab 1

entity "Box"
  Transform
end
)";

struct Fixture {
    fs::path content;
    Assets assets;
    Fixture() {
        content = fs::temp_directory_path() / "shockwave_sequence_test";
        fs::remove_all(content);
        fs::create_directories(content / "Sequences");
        fs::create_directories(content / "Prefabs");
        std::ofstream(content / "Sequences/test.swsequence") << kSequence;
        std::ofstream(content / "Prefabs/Box.swprefab") << kBox;
        assets.setContentRoot(content);
        prefabs().setup(content, &assets);
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(content, ignored);
    }
};

struct Scene {
    World world;
    Entity hero, player;
};

Scene makeScene(bool playOnStart) {
    Scene s;
    s.hero = s.world.create();
    s.world.add<Name>(s.hero, {"Hero"});
    s.world.add<Transform>(s.hero);
    s.world.add<MeshRenderer>(s.hero);
    s.player = s.world.create();
    s.world.add<Name>(s.player, {"Intro"});
    SequencePlayer p;
    p.sequence = "Sequences/test.swsequence";
    p.playOnStart = playOnStart;
    s.world.add<SequencePlayer>(s.player, p);
    return s;
}

std::string sceneText(const World& world, const Assets& assets) {
    std::ostringstream out;
    writeScene(out, world, assets);
    return out.str();
}

size_t countSpawned(World& world) {
    size_t n = 0;
    world.each<const SequenceSpawned>([&](Entity, const SequenceSpawned&) { ++n; });
    return n;
}

void parserTests() {
    std::cout << "parser\n";
    SequenceData data;
    Diagnostic error;
    check(parseSequence(kSequence, "test.swsequence", data, error), "the test sequence parses: " + error.text());
    check(data.bindings.size() == 2 && data.tracks.size() == 5 && data.events.size() == 4, "counts");
    check(
        data.bindings[1].kind == SequenceBinding::Kind::Spawn && data.bindings[1].hasAt &&
            data.bindings[1].at == glm::vec3(1, 2, 3),
        "spawn binding");
    check(
        data.tracks[1].keys[1].interp == SequenceInterp::Smooth && data.tracks[1].keys[1].value == "2 2 2",
        "key value and interpolation");
    check(data.keyCount() == 9, "key count");
    // Round trip: the written text reads back to the same text.
    const std::string text = sequenceText(data);
    SequenceData again;
    check(parseSequence(text, "again", again, error), "sequenceText parses: " + error.text() + "\n" + text);
    check(sequenceText(again) == text, "sequenceText round trip");

    const std::string head = "swsequence 1\nduration 4\nbind hero entity \"Hero\"\n";
    struct Case {
        std::string text;
        int line;
    };
    const Case cases[] = {
        {"swsequence 2\nduration 1\n", 1},
        {"duration 1\n", 1},
        {"swsequence 1\nduration 0\n", 2},
        {"swsequence 1\nduration 1\nduration 2\n", 3},
        {"swsequence 1\n", 1},   // no duration
        {head + "bind hero entity \"Other\"\n", 4},
        {head + "bind 9lives entity \"Cat\"\n", 4},
        {head + "bind cat adopt \"Cat\"\n", 4},
        {head + "track hero Transform.position\n", 4},   // no keys
        {head + "track ghost Transform.position\n  key 0 0 0 0\n", 4},
        {head + "track hero Transform\n  key 0 0 0 0\n", 4},
        {head + "track hero Transform.position\n  key 1 0 0 0\n  key 1 1 1 1\n", 6},
        {head + "track hero Transform.position\n  key 0 0 0 0\n  key 5 1 1 1\n", 6},   // past duration
        {head + "track hero Transform.position\n  key 0\n", 5},
        {head + "track hero Transform.position\n  key 0 0 0 0\ntrack hero Transform.position\n  key 0 1 1 1\n", 6},
        {head + "  key 0 0 0 0\n", 4},
        {head + "key 0 0 0 0\n", 4},
        {head + "event 1\n", 4},
        {head + "event 1 has-dash\n", 4},
        {head + "event 9 late\n", 4},
        {head + "camera 1 ghost\n", 4},
        {head + "camera 1 hero\ncamera 1 none\n", 5},
        {head + "letterbox 1 maybe\n", 4},
        {head + "audio 1 \"a.ogg\" category loud\n", 4},
        {head + "audio 1 \"a.ogg\" subtitle line.one\n", 4},
        {head + "subtitle 1 line.one for 0\n", 4},
        {head + "bind box spawn \"Box.swprefab\" at 1 2\n", 4},
        {head + "mystery 1\n", 4},
        {head + "bind a entity \"unclosed\n", 4},
    };
    for (const Case& c : cases) {
        const int line = errorLine(c.text);
        check(
            line == c.line,
            "error on line " + std::to_string(c.line) + ", got " + std::to_string(line) + " for:\n" + c.text);
    }
    // Comments, blank lines, quotes with spaces and a string value with a # in it.
    check(errorLine(head + "# a comment\n\nbind b entity \"Two words\"   # trailing\n") == 0, "comments");
    check(
        parseSequence(head + "track hero Name.value\n  key 0 \"Hash # inside\" step\n", "q", data, error),
        "quoted value with #: " + error.text());
    check(
        data.tracks[0].keys[0].value == "\"Hash # inside\"" && data.tracks[0].keys[0].interp == SequenceInterp::Step,
        "quoted value kept with its quotes: " + data.tracks[0].keys[0].value);
}

void evaluationTests(Fixture& f) {
    std::cout << "evaluation at exact times\n";
    Scene s = makeScene(false);
    SequenceWorld sequences(s.world, &f.assets);
    const double dt = 0.25;
    const glm::vec4 tintBefore = s.world.get<MeshRenderer>(s.hero)->tint;
    check(sequences.duration(s.player) == 4.0f, "duration");
    check(sequences.play(s.player), "play");
    check(sequences.playing(s.player), "playing after play");
    check(countSpawned(s.world) == 1, "the spawn binding exists while playing");
    std::vector<std::pair<float, std::string>> fired;
    for (const SequenceWorld::Fired& e : sequences.events()) fired.emplace_back(0.0f, e.name);
    check(fired.empty(), "nothing fires at 0");
    auto at = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            sequences.fixedTick(dt);
            for (const SequenceWorld::Fired& e : sequences.events()) {
                check(e.player == s.player, "events name their player");
                fired.emplace_back(sequences.time(s.player), e.name);
            }
        }
    };
    at(4);   // t = 1
    check(near(sequences.time(s.player), 1.0f), "time 1");
    const Transform& t = *s.world.get<Transform>(s.hero);
    check(near(t.position.x, 5.0f), "linear midpoint: " + std::to_string(t.position.x));
    check(near(t.scale.x, 1.15625f), "smooth at u = 0.25: " + std::to_string(t.scale.x));
    check(
        near(glm::degrees(glm::angle(t.rotation)), 45.0f, 0.01f),
        "rotation slerp midpoint: " + std::to_string(glm::degrees(glm::angle(t.rotation))));
    check(s.world.get<MeshRenderer>(s.hero)->visible, "step: before its key, the old value");
    check(s.world.get<MeshRenderer>(s.hero)->tint == tintBefore, "untouched before its first key");
    at(3);   // t = 1.75
    check(s.world.get<MeshRenderer>(s.hero)->visible, "step: still the old value just before the key");
    at(1);   // t = 2
    check(!s.world.get<MeshRenderer>(s.hero)->visible, "step: the new value at the key");
    check(near(t.position.x, 10.0f), "the last key holds");
    at(3);   // t = 2.75
    check(s.world.get<MeshRenderer>(s.hero)->tint == tintBefore, "still untouched before its first key");
    // Game code can change a field that has no key ahead; the held value is rewritten.
    at(1);   // t = 3
    check(s.world.get<MeshRenderer>(s.hero)->tint == glm::vec4(1, 0, 0, 1), "tint from its key on");
    // Events: once each, in order, on the tick their time is reached.
    const std::vector<std::pair<float, std::string>> expected = {{0.5f, "a"}, {1.0f, "b"}, {1.0f, "c"}};
    check(fired == expected, "events a, b, c at 0.5, 1, 1 (got " + std::to_string(fired.size()) + ")");
    at(4);   // t = 4: the end
    check(!sequences.playing(s.player), "stopped at the end");
    check(fired.size() == 4 && fired[3] == std::make_pair(3.5f, std::string("d")), "event d at 3.5");
    check(countSpawned(s.world) == 0, "the spawned entity is gone after the end");
    check(near(t.scale.x, 2.0f), "final scale");
    at(4);
    check(fired.size() == 4, "nothing fires after the end");
}

void skipTests(Fixture& f) {
    std::cout << "skip\n";
    Scene s = makeScene(true);
    SequenceWorld sequences(s.world, &f.assets);
    sequences.fixedTick(1.0 / 60.0);   // starts it
    check(sequences.playing(s.player), "play_on_start");
    for (int i = 0; i < 40; ++i) sequences.fixedTick(1.0 / 60.0);
    std::vector<std::string> fired;
    check(sequences.skip(s.player), "skip");
    for (const SequenceWorld::Fired& e : sequences.events()) fired.push_back(e.name);
    check((fired == std::vector<std::string>{"b", "c", "d"}), "skip fires the rest, in order");
    check(!sequences.playing(s.player), "skip ends it");
    check(countSpawned(s.world) == 0, "skip removes spawned entities");
    const Transform& t = *s.world.get<Transform>(s.hero);
    check(near(t.position.x, 10) && near(t.scale.x, 2), "skip applies the final values");
    check(s.world.get<MeshRenderer>(s.hero)->tint == glm::vec4(1, 0, 0, 1), "skip applies keys it passes");
    sequences.fixedTick(1.0 / 60.0);
    check(!sequences.playing(s.player), "play_on_start doesn't start it again");
    // stop: where it is, values kept.
    check(sequences.play(s.player), "play again");
    for (int i = 0; i < 60; ++i) sequences.fixedTick(1.0 / 60.0);
    const float x = t.position.x;
    check(sequences.stop(s.player) && !sequences.playing(s.player), "stop");
    sequences.fixedTick(1.0 / 60.0);
    check(t.position.x == x, "stop keeps the values");
}

// Runs the sequence on the Sample's fixed step for `ticks`, optionally saving and loading
// the world as scene text at `saveAt`. Returns the world's text at the end.
std::string run(Fixture& f, int ticks, int saveAt) {
    Scene s = makeScene(true);
    SequenceWorld sequences(s.world, &f.assets);
    for (int i = 0; i < ticks; ++i) {
        if (i == saveAt) {
            const std::string text = sceneText(s.world, f.assets);
            check(text.find("SequenceSpawned") != std::string::npos, "the save holds the spawned entity");
            std::istringstream in(text);
            std::string error;
            World loaded;
            check(readScene(loaded, f.assets, in, "save", error), "the save loads: " + error);
            s.world = std::move(loaded);
            sequences.afterLoad();
            check(countSpawned(s.world) == 1, "one spawned entity after loading");
        }
        sequences.fixedTick(1.0 / 60.0);
        if (i == saveAt) check(countSpawned(s.world) == 1, "resuming doesn't spawn it again");
    }
    return sceneText(s.world, f.assets);
}

void saveTests(Fixture& f) {
    std::cout << "save mid-sequence, determinism\n";
    const std::string straight = run(f, 300, -1);
    const std::string again = run(f, 300, -1);
    check(straight == again, "two runs give identical worlds");
    const std::string middle = run(f, 300, 100);
    check(
        middle == straight,
        "a save made mid-sequence ends where an uninterrupted run does:\n" + middle + "\n---\n" + straight);
    // Mid-way too, not only at the end.
    check(run(f, 150, 100) == run(f, 150, -1), "same world mid-way after a load");
}

void checkTests(Fixture& f) {
    std::cout << "validateSequence\n";
    Scene s = makeScene(false);
    auto problems = [&](const std::string& text) {
        SequenceData data;
        Diagnostic error;
        check(parseSequence(text, "v", data, error), "parses: " + error.text());
        std::vector<Diagnostic> out;
        validateSequence(data, s.world, &f.assets, "v.swsequence", out);
        std::string codes;
        for (const Diagnostic& d : out) codes += d.code + " ";
        std::cout << "  " << codes << "\n";
        return codes;
    };
    check(problems(kSequence).empty(), "the test sequence is clean");
    const std::string head = "swsequence 1\nduration 4\nbind hero entity \"Hero\"\n";
    check(
        problems("swsequence 1\nduration 1\nbind x entity \"Nobody\"\n") == "SequenceBindingMissing ", "missing name");
    check(problems(head + "track hero Wobble.amount\n  key 0 1\n") == "SequenceUnknownComponent ", "unknown component");
    check(problems(head + "track hero Transform.wobble\n  key 0 1\n") == "SequenceUnknownField ", "unknown field");
    check(problems(head + "track hero Parent.entity\n  key 0 \"Hero\"\n") == "SequenceFieldNotKeyable ", "not keyable");
    check(problems(head + "track hero Transform.position\n  key 0 1 2\n") == "SequenceBadValue ", "bad value");
    check(
        problems(head + "track hero MeshRenderer.visible\n  key 0 1\n  key 1 0 smooth\n") == "SequenceStepOnly ",
        "smooth on a bool");
    check(
        problems(head + "track hero Camera.primary\n  key 0 1\n") == "SequenceMissingComponent ", "missing component");
}

void offSwitchTests(Fixture& f) {
    std::cout << "off switch\n";
    Scene s = makeScene(false);
    s.world.remove<SequencePlayer>(s.player);
    const std::string before = sceneText(s.world, f.assets);
    SequenceWorld sequences(s.world, &f.assets);
    for (int i = 0; i < 120; ++i) sequences.fixedTick(1.0 / 60.0);
    check(sceneText(s.world, f.assets) == before, "no SequencePlayer: nothing changes");
    check(sequences.events().empty() && sequences.warnings().empty(), "no events or warnings");
}

void brokenTests(Fixture& f) {
    std::cout << "missing pieces don't crash\n";
    World world;
    const Entity player = world.create();
    SequencePlayer p;
    p.sequence = "Sequences/missing.swsequence";
    p.playOnStart = true;
    world.add<SequencePlayer>(player, p);
    // The test sequence without its Hero: tracks are skipped with a warning.
    const Entity other = world.create();
    SequencePlayer q;
    q.sequence = "Sequences/test.swsequence";
    world.add<SequencePlayer>(other, q);
    SequenceWorld sequences(world, &f.assets);
    sequences.fixedTick(1.0 / 60.0);
    check(!sequences.playing(player), "a missing file doesn't play");
    check(!sequences.play(player), "play reports a missing file");
    check(sequences.play(other), "plays without its entity");
    for (int i = 0; i < 300; ++i) sequences.fixedTick(1.0 / 60.0);
    check(!sequences.playing(other), "and ends");
    check(sequences.warnings().size() >= 2, "with warnings");
    for (const std::string& w : sequences.warnings()) std::cout << "  warning: " << w << "\n";
}

}   // namespace

int main() {
    try {
        registerSequencerComponents();
        Fixture f;
        parserTests();
        evaluationTests(f);
        skipTests(f);
        saveTests(f);
        checkTests(f);
        offSwitchTests(f);
        brokenTests(f);
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
    std::cout << "sequence: all passed\n";
    return 0;
}
