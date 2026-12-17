// Sequences without a GPU (CN1): the .swsequence grammar and its line numbers, a round
// trip through sequenceText, evaluation at exact times (linear, smooth, step, rotation),
// fields untouched before their first key, events and skip, spawned entities, a save made
// mid-sequence, determinism, --check's problems and the off switch. CN2: camera cuts,
// blends and "none", the letterbox, CameraShake and CameraTarget. CN3: sound, subtitles,
// the input lock and hold to skip. CN4: the Sequencer panel's pure functions (keys added,
// moved and deleted, snapping, the ruler) and scrub preview.
#include <Sequencer/Sequence.h>
#include <Sequencer/SequenceEdit.h>
#include <Sequencer/SequenceWorld.h>

#include <Assets/Assets.h>
#include <Engine/CameraRig.h>
#include <Engine/Components.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/Systems.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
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

const char* kCameras = R"(swsequence 1
duration 6
bind a entity "Cam A"
bind b entity "Cam B"
camera 1 a
camera 2 b blend 2
camera 5 none
letterbox 0 on fade 1
letterbox 5 off
)";

const char* kTalk = R"(swsequence 1
duration 4
bind hero entity "Hero"
audio 0 "Audio/a.wav" category voice on hero subtitle line.one for 1.5
audio 2 "Audio/b.wav" volume 0.5
subtitle 1 line.two for 2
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
        std::ofstream(content / "Sequences/cameras.swsequence") << kCameras;
        std::ofstream(content / "Sequences/talk.swsequence") << kTalk;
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

struct CameraScene {
    World world;
    Entity game, a, b, player;
};

CameraScene makeCameraScene() {
    CameraScene s;
    auto camera = [&](const char* name, glm::vec3 at, bool primary) {
        const Entity e = s.world.create();
        s.world.add<Name>(e, {name});
        Transform t;
        t.position = at;
        s.world.add<Transform>(e, t);
        Camera c;
        c.primary = primary;
        c.fov = primary ? 70.0f : 50.0f;
        s.world.add<Camera>(e, c);
        return e;
    };
    s.game = camera("Game", {0, 5, 0}, true);
    s.a = camera("Cam A", {0, 0, 0}, false);
    s.b = camera("Cam B", {10, 0, 0}, false);
    Transform stale;
    stale.position = {-3, -3, -3};
    s.world.add<PreviousTransform>(s.a, {stale});
    s.player = s.world.create();
    s.world.add<Name>(s.player, {"Cameras"});
    SequencePlayer p;
    p.sequence = "Sequences/cameras.swsequence";
    s.world.add<SequencePlayer>(s.player, p);
    return s;
}

std::vector<Entity> primaries(World& world) {
    std::vector<Entity> out;
    world.each<const Camera>([&](Entity e, const Camera& c) {
        if (c.primary) out.push_back(e);
    });
    return out;
}

size_t count(World& world, auto tag) {
    size_t n = 0;
    world.each<const decltype(tag)>([&](Entity, const decltype(tag)&) { ++n; });
    return n;
}

void cameraTests(Fixture& f) {
    std::cout << "cameras: cuts, blends, none, letterbox\n";
    CameraScene s = makeCameraScene();
    SequenceWorld sequences(s.world, &f.assets);
    int cuts = 0;
    sequences.setCutCamera([&] { ++cuts; });
    const double dt = 0.25;
    auto ticks = [&](int n) {
        for (int i = 0; i < n; ++i) sequences.fixedTick(dt);
    };
    check(sequences.play(s.player), "play");
    check(near(sequences.letterbox(), 0), "letterbox starts at 0");
    check(primaries(s.world) == std::vector<Entity>{s.game}, "before the first cut, the game's camera");
    check(!sequences.viewCamera().valid(), "no sequence camera before the first cut");
    ticks(2);   // t = 0.5
    check(near(sequences.letterbox(), 0.5f), "letterbox half-way through its fade");
    ticks(2);   // t = 1: cut to A
    check(primaries(s.world) == std::vector<Entity>{s.a}, "after a cut exactly one camera is primary: the bound one");
    check(sequences.viewCamera() == s.a, "viewCamera is A");
    check(cuts == 1, "a cut resets rendering once");
    check(
        s.world.get<PreviousTransform>(s.a)->value.position == glm::vec3(0.0f),
        "the cut camera's previous transform is reset");
    check(near(sequences.letterbox(), 1), "letterbox in");
    ticks(4);   // t = 2: the blend to B starts
    std::vector<Entity> now = primaries(s.world);
    check(
        now.size() == 1 && now[0] != s.a && now[0] != s.b && now[0] != s.game,
        "a blend shows the sequence's own camera");
    const Entity blend = now[0];
    check(s.world.get<Name>(blend)->value == "(sequence camera)", "named (sequence camera)");
    check(s.world.get<Transform>(blend)->position == glm::vec3(0.0f), "the blend starts at the view it takes over");
    ticks(4);   // t = 3: half-way
    check(near(s.world.get<Transform>(blend)->position.x, 5.0f), "half-way through a blend: the smooth midpoint");
    check(near(s.world.get<Camera>(blend)->fov, 50.0f), "fov blends (both 50)");
    // Save mid-blend: covered by cameraSaveTests.
    ticks(4);   // t = 4: the blend ends on B
    check(primaries(s.world) == std::vector<Entity>{s.b}, "the blend hands over to B");
    check(!s.world.alive(blend), "and its camera goes");
    ticks(4);   // t = 5: none
    check(primaries(s.world) == std::vector<Entity>{s.game}, "none gives the view back to the game");
    check(count(s.world, SequenceCameraRestore{}) == 0, "nothing left to restore");
    check(near(sequences.letterbox(), 0), "letterbox off");
    check(cuts == 2, "the hand-back resets rendering");
    ticks(8);
    check(!sequences.playing(s.player), "ends");
    check(
        s.world.get<Camera>(s.game)->primary && !s.world.get<Camera>(s.a)->primary &&
            !s.world.get<Camera>(s.b)->primary,
        "every primary flag as it was");

    std::cout << "cameras: stop and skip restore\n";
    for (int stopOrSkip = 0; stopOrSkip < 2; ++stopOrSkip) {
        CameraScene t = makeCameraScene();
        SequenceWorld other(t.world, &f.assets);
        other.play(t.player);
        for (int i = 0; i < 11; ++i) other.fixedTick(dt);   // mid-blend
        check(primaries(t.world).size() == 1 && primaries(t.world)[0] != t.game, "mid-blend");
        if (stopOrSkip)
            other.skip(t.player);
        else
            other.stop(t.player);
        check(primaries(t.world) == std::vector<Entity>{t.game}, "stop/skip restores the game's camera");
        check(count(t.world, SequenceBlend{}) == 0 && count(t.world, SequenceCameraRestore{}) == 0, "and tidies up");
    }
}

// A run of the camera sequence, saved and loaded as scene text at saveAt.
std::string cameraRun(Fixture& f, int ticks, int saveAt) {
    CameraScene s = makeCameraScene();
    SequenceWorld sequences(s.world, &f.assets);
    sequences.play(s.player);
    for (int i = 0; i < ticks; ++i) {
        if (i == saveAt) {
            std::istringstream in(sceneText(s.world, f.assets));
            std::string error;
            World loaded;
            check(readScene(loaded, f.assets, in, "save", error), "loads: " + error);
            s.world = std::move(loaded);
            sequences.afterLoad();
        }
        sequences.fixedTick(0.25);
    }
    return sceneText(s.world, f.assets);
}

void cameraSaveTests(Fixture& f) {
    std::cout << "cameras: a save mid-blend\n";
    check(cameraRun(f, 12, 10) == cameraRun(f, 12, -1), "mid-blend after a load");
    check(cameraRun(f, 30, 10) == cameraRun(f, 30, -1), "the end after a load mid-blend");
    check(cameraRun(f, 30, 5) == cameraRun(f, 30, -1), "the end after a load after a cut");
}

bool sameMatrices(World& world, Entity camera, const glm::mat4& view, const glm::mat4& projection) {
    glm::mat4 v, p;
    check(cameraMatrices(world, camera, 16.0f / 9.0f, v, p), "camera matrices");
    return std::memcmp(&v, &view, sizeof v) == 0 && std::memcmp(&p, &projection, sizeof p) == 0;
}

void shakeTests() {
    std::cout << "camera shake and target\n";
    auto make = [](World& world, float trauma) {
        const Entity e = world.create();
        Transform t;
        t.position = {1, 2, 3};
        t.rotation = glm::quat(glm::radians(glm::vec3(10, 20, 0)));
        world.add<Transform>(e, t);
        world.add<Camera>(e);
        CameraShake shake;
        shake.trauma = trauma;
        world.add<CameraShake>(e, shake);
        return e;
    };
    World still;
    const Entity c = make(still, 0);
    glm::mat4 view, projection;
    cameraMatrices(still, c, 16.0f / 9.0f, view, projection);
    for (int i = 0; i < 30; ++i) updateCameraShake(still, 1.0f / 60);
    check(sameMatrices(still, c, view, projection), "trauma 0: the view matrix is bit-identical");
    World one, two;
    const Entity c1 = make(one, 0.8f), c2 = make(two, 0.8f);
    bool moved = false;
    for (int i = 0; i < 30; ++i) {
        updateCameraShake(one, 1.0f / 60);
        updateCameraShake(two, 1.0f / 60);
        glm::mat4 v1, p1;
        cameraMatrices(one, c1, 16.0f / 9.0f, v1, p1);
        check(sameMatrices(two, c2, v1, p1), "shake is identical across two runs");
        moved = moved || std::memcmp(&v1, &view, sizeof v1) != 0;
    }
    check(moved, "trauma shakes the view");
    check(one.get<Transform>(c1)->position == glm::vec3(1, 2, 3), "shake never moves the Transform");
    check(one.get<CameraShake>(c1)->trauma < 0.8f, "trauma decays");
    setCameraShakeScale(0);
    World off;
    const Entity c3 = make(off, 1.0f);
    for (int i = 0; i < 30; ++i) updateCameraShake(off, 1.0f / 60);
    check(sameMatrices(off, c3, view, projection), "camera shake preference 0: bit-identical to no shake");
    setCameraShakeScale(1);

    World rig;
    const Entity target = rig.create();
    Transform tt;
    tt.position = {5, 0, -5};
    rig.add<Transform>(target, tt);
    const Entity cam = rig.create();
    rig.add<Transform>(cam);
    CameraTarget ct;
    ct.follow = target;
    ct.lookAt = target;
    ct.damping = 0;
    rig.add<CameraTarget>(cam, ct);
    updateCameraTargets(rig, 1.0f / 60);
    const Transform& t = *rig.get<Transform>(cam);
    check(t.position == glm::vec3(5, 1.5f, -1), "follow keeps the offset (damping 0 snaps)");
    const glm::vec3 forward = t.rotation * glm::vec3(0, 0, -1);
    const glm::vec3 want = glm::normalize(glm::vec3(0, -1.5f, -4));
    check(glm::length(forward - want) < 1e-4f, "lookAt faces the target");
    rig.get<CameraTarget>(cam)->damping = 8;
    rig.get<Transform>(target)->position = {5, 0, -15};
    updateCameraTargets(rig, 1.0f / 60);
    check(t.position.z < -1 && t.position.z > -11, "damping eases towards the target");
}

struct Sounds {
    struct Played {
        std::string clip, category;
        float volume;
        Entity on;
        uint64_t voice;
    };
    std::vector<Played> played;
    std::vector<uint64_t> stopped;
    bool subtitles = true;
    SequenceWorld::Presentation presentation() {
        SequenceWorld::Presentation p;
        p.playSound = [this](const SequenceAudio& line, Entity on) {
            played.push_back({line.clip, line.category, line.volume, on, uint64_t(played.size() + 1)});
            return uint64_t(played.size());
        };
        p.stopSound = [this](uint64_t voice) { stopped.push_back(voice); };
        p.text = [](std::string_view key) { return "<" + std::string(key) + ">"; };
        p.subtitles = [this] { return subtitles; };
        return p;
    }
};

void soundTests(Fixture& f) {
    std::cout << "sound, subtitles, input lock, hold to skip\n";
    Scene s = makeScene(false);
    s.world.get<SequencePlayer>(s.player)->sequence = "Sequences/talk.swsequence";
    SequenceWorld sequences(s.world, &f.assets);
    Sounds sounds;
    sequences.setPresentation(sounds.presentation());
    check(!sequences.inputLocked(), "nothing locks input before it plays");
    sequences.play(s.player);
    check(sequences.inputLocked(), "lock_input: locked while it plays");
    check(
        sounds.played.size() == 1 && sounds.played[0].clip == "Audio/a.wav" && sounds.played[0].on == s.hero &&
            sounds.played[0].category == "voice",
        "the sound at 0 plays on its entity as it starts");
    const double dt = 0.25;
    auto ticks = [&](int n) {
        for (int i = 0; i < n; ++i) sequences.fixedTick(dt);
    };
    ticks(2);   // 0.5
    check(sequences.subtitle() == "<line.one>", "the voice line's subtitle, through text()");
    sounds.subtitles = false;
    check(sequences.subtitle().empty(), "subtitles off: none");
    sounds.subtitles = true;
    ticks(3);   // 1.25
    check(sequences.subtitle() == "<line.two>", "the line that started last shows");
    ticks(3);   // 2
    check(
        sounds.played.size() == 2 && sounds.played[1].volume == 0.5f && !sounds.played[1].on.valid(),
        "the second sound at 2, not positioned");
    ticks(5);   // 3.25
    check(sequences.subtitle().empty(), "no subtitle after its time");
    ticks(4);
    check(!sequences.playing(s.player) && !sequences.inputLocked(), "unlocked at the end");
    check(sounds.stopped.empty(), "sound plays out at the natural end");

    // Skip: no sound past the skip point, the started ones stop.
    Sounds again;
    sequences.setPresentation(again.presentation());
    sequences.play(s.player);
    ticks(4);   // 1
    check(sequences.skip(s.player), "skip");
    check(again.played.size() == 1, "skipping plays nothing it passes");
    check(again.stopped == std::vector<uint64_t>{1}, "skip stops the sound it started");
    // stop stops them too.
    Sounds stop;
    sequences.setPresentation(stop.presentation());
    sequences.play(s.player);
    sequences.stop(s.player);
    check(stop.stopped == std::vector<uint64_t>{1}, "stop stops its sounds");

    // Hold to skip: only after kSequenceSkipHold of holding, only skippable ones.
    sequences.play(s.player);
    check(!sequences.holdSkip(true, 0.5), "held 0.5 s: not yet");
    check(near(sequences.skipProgress(), float(0.5 / kSequenceSkipHold)), "progress");
    check(!sequences.holdSkip(false, 0.25) && sequences.skipProgress() == 0, "letting go starts over");
    check(!sequences.holdSkip(true, 0.5), "held again");
    check(sequences.holdSkip(true, 0.1) && !sequences.playing(s.player), "held 0.6 s: skipped");
    s.world.get<SequencePlayer>(s.player)->skippable = false;
    sequences.play(s.player);
    check(!sequences.holdSkip(true, 1.0) && sequences.playing(s.player), "not skippable: holding does nothing");
    sequences.stop(s.player);
    s.world.get<SequencePlayer>(s.player)->skippable = true;
    s.world.get<SequencePlayer>(s.player)->lockInput = false;
    sequences.play(s.player);
    check(!sequences.inputLocked(), "lock_input off: input stays");
    sequences.stop(s.player);

    // After a load mid-way, sound that already started isn't started again.
    s.world.get<SequencePlayer>(s.player)->lockInput = true;
    Sounds loaded;
    sequences.setPresentation(loaded.presentation());
    sequences.play(s.player);
    ticks(2);
    sequences.afterLoad();
    ticks(1);
    check(loaded.played.size() == 1, "resuming doesn't replay sound");
    ticks(6);
    check(loaded.played.size() == 2, "sound after the load point plays");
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
    check(problems(head + "camera 1 hero\n") == "SequenceNotCamera ", "a camera line names an entity without a Camera");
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

SequenceTrack keysAt(std::initializer_list<float> times) {
    SequenceTrack t;
    t.alias = "hero";
    t.component = "Transform";
    t.field = "position";
    for (const float time : times) t.keys.push_back({time, std::to_string(time) + " 0 0"});
    return t;
}

std::vector<float> timesOf(const SequenceTrack& t) {
    std::vector<float> out;
    for (const auto& k : t.keys) out.push_back(k.time);
    return out;
}

void editTests(Fixture& f) {
    // Snapping to 1/30 s.
    check(near(snapTime(0.04f), 1.0f / 30.0f), "0.04 snaps to one frame");
    check(near(snapTime(0.06f), 2.0f / 30.0f), "0.06 snaps to two frames");
    check(near(snapTime(1.0f), 1.0f), "whole seconds stay");
    check(near(snapTime(0.123f, 0), 0.123f), "step 0: no snapping");
    check(near(snapTime(0.26f, 0.25f), 0.25f), "another step");

    // The ruler: pixels and back.
    SequenceView view{200, 1.5f, 80};
    check(near(timeToPixel(view, 1.5f), 200), "start is at left");
    check(near(timeToPixel(view, 2.5f), 280), "one second is pixelsPerSecond");
    check(near(pixelToTime(view, 280), 2.5f), "and back");
    for (const float t : {0.0f, 0.37f, 3.3f, 12.0f})
        check(near(pixelToTime(view, timeToPixel(view, t)), t), "round trip");
    check(near(rulerStep(100), 1), "100 px/s: a mark a second");
    check(near(rulerStep(20), 5), "20 px/s: every 5 s");
    check(near(rulerStep(1000), 0.1f), "1000 px/s: every 0.1 s");
    check(near(rulerStep(400), 0.2f), "400 px/s: every 0.2 s");

    // insertKey keeps times increasing and replaces a key at the same time.
    SequenceTrack t = keysAt({0, 2});
    check(insertKey(t, {1, "1 0 0"}) == 1, "inserted between");
    check(insertKey(t, {3, "3 0 0"}) == 3, "appended");
    check(timesOf(t) == std::vector<float>{0, 1, 2, 3}, "sorted");
    check(insertKey(t, {2.00001f, "9 9 9"}) == 2 && t.keys.size() == 4, "same time replaces");
    check(t.keys[2].value == "9 9 9" && t.keys[2].time == 2.0f, "with the new value at the old time");
    check(insertKey(t, {-0.5f, "0 0 0"}) == 0 && t.keys.size() == 5, "before the first");

    // moveKey reorders, refuses a taken time, clamps to the duration.
    t = keysAt({0, 1, 2});
    size_t at = 99;
    check(moveKey(t, 0, 1.5f, 4, &at) && at == 1, "moving past a neighbour reorders");
    check(timesOf(t) == std::vector<float>{1, 1.5f, 2}, "times after the move");
    check(t.keys[1].value == std::to_string(0.0f) + " 0 0", "the moved key keeps its value");
    check(!moveKey(t, 0, 2, 4) && timesOf(t) == std::vector<float>{1, 1.5f, 2}, "a taken time refuses");
    check(moveKey(t, 2, 9, 4, &at) && at == 2 && near(t.keys[2].time, 4), "clamped to the duration");
    check(moveKey(t, 2, -3, 4, &at) && at == 0 && near(t.keys[0].time, 0), "clamped to 0");
    check(!moveKey(t, 7, 1, 4), "out of range");

    // deleteKey.
    t = keysAt({0, 1, 2});
    check(deleteKey(t, 1) && timesOf(t) == std::vector<float>{0, 2}, "deleted");
    check(!deleteKey(t, 5), "out of range refuses");

    // A panel edit is still a valid file.
    SequenceData data;
    Diagnostic error;
    check(parseSequence(kSequence, "test", data, error), "parses");
    insertKey(data.tracks[0], {1, "5 0 0"});
    moveKey(data.tracks[0], 2, 3.5f, data.duration);
    SequenceData again;
    check(parseSequence(sequenceText(data), "edited", again, error), "the edited file parses: " + error.text());
    check(timesOf(again.tracks[0]) == std::vector<float>{0, 1, 3.5f}, "with the edited keys");

    // Scrub preview: values at the time, no events, spawn bindings made, cameras.
    Scene s = makeScene(false);
    const std::string before = sceneText(s.world, f.assets);
    SequencePreview p = previewSequence(s.world, data, 0.5f, &f.assets);
    check(p.tracks == 5, "tracks written: " + std::to_string(p.tracks));
    check(near(s.world.get<Transform>(s.hero)->position.x, 2.5f), "linear at 0.5 between 0 and 5 at 1");
    check(s.world.get<MeshRenderer>(s.hero)->visible, "step keeps the first value");
    size_t boxes = 0;
    s.world.forEachEntity([&](Entity e) {
        const Name* n = s.world.get<Name>(e);
        if (n && n->value == "Box") ++boxes;
    });
    check(boxes == 1 && countSpawned(s.world) == 0, "a spawn binding is spawned, not owned by a sequence");
    previewSequence(s.world, data, 3.0f, &f.assets);
    check(!s.world.get<MeshRenderer>(s.hero)->visible, "step after its key");
    check(
        near(s.world.get<MeshRenderer>(s.hero)->tint.x, 1) && near(s.world.get<MeshRenderer>(s.hero)->tint.y, 0),
        "a key at the exact time is shown");
    Scene fresh = makeScene(false);
    previewSequence(fresh.world, data, 0.0f, &f.assets);
    check(near(fresh.world.get<MeshRenderer>(fresh.hero)->tint.y, 1), "before the first key: untouched");
    check(sceneText(fresh.world, f.assets) != before, "preview changes the world (the editor previews on a copy)");

    CameraScene c = makeCameraScene();
    SequenceData cams;
    check(parseSequence(kCameras, "cameras", cams, error), "cameras parse");
    p = previewSequence(c.world, cams, 0.5f, nullptr);
    check(!p.camera.valid() && primaries(c.world) == std::vector<Entity>{c.game}, "before the first cut: the scene's");
    check(near(p.letterbox, 0.5f), "letterbox half in");
    p = previewSequence(c.world, cams, 1.5f, nullptr);
    check(p.camera == c.a && primaries(c.world) == std::vector<Entity>{c.a}, "after the cut: A");
    CameraScene c2 = makeCameraScene();
    p = previewSequence(c2.world, cams, 3.0f, nullptr);
    check(p.camera == c2.b && primaries(c2.world) == std::vector<Entity>{c2.b}, "blending: B is shown");
    check(near(c2.world.get<Transform>(c2.b)->position.x, 5.0f), "moved half-way from A");
    CameraScene c3 = makeCameraScene();
    p = previewSequence(c3.world, cams, 5.5f, nullptr);
    check(!p.camera.valid() && primaries(c3.world) == std::vector<Entity>{c3.game}, "none: the scene's camera");
    std::cout << "  edit and preview: ok\n";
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
        cameraTests(f);
        cameraSaveTests(f);
        shakeTests();
        soundTests(f);
        editTests(f);
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
    std::cout << "sequence: all passed\n";
    return 0;
}
