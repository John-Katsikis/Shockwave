// Effect bundles (PT4, docs/EffectBundles.md) without a GPU: the .swfx parser and its
// problems by line; playBundle during Play makes one flash light at its peak on the first
// frame, fading after `time`, gone after time + fade; the same seed picks the same sound;
// effect_lights caps the flashes alive (2 with five plays leaves two; 0 makes none and
// still plays the rest); a save taken mid-flash has no flash; the camera shakes by
// distance; a surface row's bundle plays instead of its decal; bundles reload when their
// file changes; the schema names every line.
#include <Core/Jobs.h>
#include <Engine/CameraRig.h>
#include <Engine/Components.h>
#include <Engine/LightFlash.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/SaveGame.h>
#include <GameFramework/Surfaces.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

const char* kBundle = R"(swfx 1
# an explosion
particles Effects/boom.efkefc scale 1.5
particles Effects/smoke.efkefc
light color 1 0.7 0.35 intensity 40 range 9 time 0.1 fade 0.1   # peak, then fade
light_offset 0 0.4 0
sound Audio/boom_1.wav volume 0.8 pitch_random 0.08
sound Audio/boom_2.wav
sound Audio/boom_3.wav
decal Decals/scorch.swmaterial size 1.6 life 45
shake trauma 0.5 radius 12
noise radius 40
)";

EffectBundle parsed(const std::string& text, std::vector<Diagnostic>& problems) {
    EffectBundle bundle;
    parseEffectBundle(text, "Effects/boom.swfx", bundle, problems);
    return bundle;
}

bool hasProblem(const std::vector<Diagnostic>& problems, const std::string& code, int line) {
    for (const auto& p : problems)
        if (p.code == code && p.line == line) return true;
    return false;
}

void parser() {
    std::vector<Diagnostic> problems;
    const EffectBundle b = parsed(kBundle, problems);
    check(problems.empty(), "the bundle parses: " + (problems.empty() ? "" : problems[0].text()));
    check(b.particles.size() == 2 && b.particles[0].scale == 1.5f && b.particles[1].scale == 1.0f, "particles");
    check(b.light && b.light->intensity == 40.0f && b.light->range == 9.0f && b.light->line == 5, "light");
    check(std::abs(b.light->color.g - 0.7f) < 1e-6f && std::abs(b.lightOffset.y - 0.4f) < 1e-6f, "colour, offset");
    check(b.sounds.size() == 3 && b.sounds[0].volume == 0.8f && b.sounds[0].pitchRandom == 0.08f, "sounds");
    check(b.decal && b.decal->size == 1.6f && b.decal->life == 45.0f, "decal");
    check(b.shake && b.shake->trauma == 0.5f && b.noise && b.noise->radius == 40.0f, "shake and noise");

    // Every problem, each on its line; nothing kept from a broken file.
    const std::string broken = "swfx 1\n"
                               "flash intensity 3\n"   // 2: unknown line
                               "light intensity -1\n"   // 3: range
                               "particles ../outside.efkefc\n"   // 4: not a Content path
                               "decal Decals/scorch.png\n"   // 5: not a material
                               "sound Audio/a.wav loudness 2\n"   // 6: unknown key
                               "shake trauma 0.2\nshake trauma 0.3\n"   // 8: twice
                               "particles A.efkefc\nparticles B.efkefc\nparticles C.efkefc\nparticles D.efkefc\n"
                               "particles E.efkefc\n"   // 13: a fifth
                               "noise radius\n"   // 14: no number
                               "light_offset 0 20 0\n";   // 15: too far
    problems.clear();
    EffectBundle out;
    check(!parseEffectBundle(broken, "x.swfx", out, problems), "a broken bundle fails");
    check(hasProblem(problems, "BundleSyntax", 2), "unknown line, line 2");
    check(hasProblem(problems, "BundleRange", 3), "negative intensity, line 3");
    check(hasProblem(problems, "BundleSyntax", 4), "path outside Content, line 4");
    check(hasProblem(problems, "BundleSyntax", 5), "decal not a .swmaterial, line 5");
    check(hasProblem(problems, "BundleSyntax", 6), "unknown key, line 6");
    check(hasProblem(problems, "BundleTooMany", 8), "shake twice, line 8");
    check(hasProblem(problems, "BundleTooMany", 13), "a fifth particles line, line 13");
    check(hasProblem(problems, "BundleSyntax", 14), "radius with no number, line 14");
    check(hasProblem(problems, "BundleRange", 15), "offset too far, line 15");
    check(out.particles.empty() && !out.light, "nothing kept from a broken bundle");
    // PT6: priority, max_distance and bounds.
    problems.clear();
    EffectBundle budget;
    check(
        parseEffectBundle("swfx 1\npriority 2\nmax_distance 80\nbounds 3.5\n", "x.swfx", budget, problems) &&
            budget.priority == 2 && budget.maxDistance == 80.0f && budget.bounds == 3.5f,
        "priority, max_distance and bounds parse");
    check(EffectBundle{}.priority == 1 && EffectBundle{}.maxDistance == 0.0f, "defaults: priority 1, no distance");
    problems.clear();
    check(
        !parseEffectBundle("swfx 1\npriority 3\nmax_distance -2\nbounds\n", "x.swfx", budget, problems) &&
            hasProblem(problems, "BundleRange", 2) && hasProblem(problems, "BundleRange", 3) &&
            hasProblem(problems, "BundleSyntax", 4),
        "priority out of range, negative distance, bounds with no number");
    problems.clear();
    check(
        !parseEffectBundle("swfx 1\npriority 1.5\n", "x.swfx", budget, problems) &&
            hasProblem(problems, "BundleRange", 2),
        "a fractional priority");
    // PT7b: low_res 0 or 1.
    problems.clear();
    EffectBundle smoke;
    check(
        parseEffectBundle("swfx 1\nlow_res 1\n", "x.swfx", smoke, problems) && smoke.lowRes && !EffectBundle{}.lowRes,
        "low_res parses, default off");
    problems.clear();
    check(
        !parseEffectBundle("swfx 1\nlow_res 0.5\n", "x.swfx", smoke, problems) &&
            hasProblem(problems, "BundleRange", 2),
        "low_res must be 0 or 1");
    problems.clear();
    check(
        !parseEffectBundle("swfx 1\nlight time 0 fade 0\n", "x.swfx", out, problems) &&
            hasProblem(problems, "BundleRange", 2),
        "a light with time and fade both 0 never shows");
    problems.clear();
    check(!parseEffectBundle("swfx 2\n", "x.swfx", out, problems) && hasProblem(problems, "BundleHeader", 1), "header");
    problems.clear();
    check(!parseEffectBundle("", "x.swfx", out, problems) && hasProblem(problems, "BundleHeader", 0), "empty");
}

void choices() {
    std::vector<Diagnostic> problems;
    const EffectBundle b = parsed(kBundle, problems);
    std::set<int> picked;
    for (uint32_t seed = 0; seed < 64; ++seed) {
        const BundleSoundChoice a = chooseBundleSound(b, seed), again = chooseBundleSound(b, seed);
        check(a.index == again.index && a.pitch == again.pitch, "the same seed picks the same sound and pitch");
        check(a.index >= 0 && a.index < 3, "a sound is picked");
        if (a.index == 0) check(a.pitch >= 0.92f && a.pitch <= 1.08f, "pitch within pitch_random");
        if (a.index != 0) check(a.pitch == 1.0f, "no pitch_random: pitch 1");
        picked.insert(a.index);
    }
    check(picked.size() == 3, "seeds spread over every sound");
    check(chooseBundleSound(EffectBundle{}, 7).index == -1, "no sounds: none picked");
    const BundleShake shake{0.6f, 12.0f, 0};
    check(bundleShakeTrauma(shake, 0) == 0.6f && bundleShakeTrauma(shake, 4) == 0.6f, "full within a third");
    check(std::abs(bundleShakeTrauma(shake, 8) - 0.3f) < 1e-5f, "half way down the rest: half");
    check(bundleShakeTrauma(shake, 12) == 0.0f && bundleShakeTrauma(shake, 30) == 0.0f, "none at the radius");
}

// Runs fn once inside Play, with the session's GameContext.
struct Once final : GameMode {
    std::function<void(GameContext&)> fn;
    void fixedUpdate(GameContext& game, double) override {
        if (fn) fn(game);
        fn = nullptr;
    }
};
struct TestInstance final : GameInstance {
    std::function<void(GameContext&)> fn;
    std::unique_ptr<GameMode> createGameMode(const World&) override {
        auto mode = std::make_unique<Once>();
        mode->fn = fn;
        return mode;
    }
};

float flashIntensity(World& world) {
    float out = -1;
    world.each<const LightFlash, const Light>([&](Entity, const LightFlash&, const Light& l) { out = l.intensity; });
    return out;
}

void play(JobSystem& jobs) {
    std::vector<Diagnostic> problems;
    const EffectBundle b = parsed(kBundle, problems);
    effectBundleSettings().maxLights = 8;
    World world;
    const Entity camera = world.create();
    world.add<Transform>(camera, Transform{glm::vec3(0, 0, 2)});
    Camera lens;
    lens.primary = true;
    world.add<Camera>(camera, lens);
    TestInstance instance;
    instance.fn = [&](GameContext& game) {
        BundlePlay at;
        at.position = {0, 0, 0};
        at.seed = 3;
        check(playBundle(game, b, at), "playBundle plays");
    };
    PlaySession session(world, jobs, instance);
    session.start();
    session.update(1.0 / 60);
    check(lightFlashCount(world) == 1, "one flash light");
    check(flashIntensity(world) == 40.0f, "at its peak on the first frame");
    Transform* lit = nullptr;
    world.each<const LightFlash, Transform>([&](Entity, const LightFlash&, Transform& t) { lit = &t; });
    check(lit && std::abs(lit->position.y - 0.4f) < 1e-5f, "the light sits at its offset");
    const CameraShake* shake = world.get<CameraShake>(camera);
    check(shake && shake->trauma > 0.4f, "the camera 2 m away shakes");

    // A save mid-flash leaves the flash out; the world still has it.
    const std::shared_ptr<const World> saved = saveSnapshot(world);
    check(saved->count<LightFlash>() == 0 && lightFlashCount(world) == 1, "a save leaves the flash out");
    check(saved->entityCount() + 1 == world.entityCount(), "and only the flash");

    for (int i = 0; i < 9; ++i) session.update(1.0 / 60);   // 10 frames: 0.167 s, fading
    const float fading = flashIntensity(world);
    check(fading > 0.0f && fading < 40.0f, "between 0 and the peak during the fade");
    for (int i = 0; i < 6; ++i) session.update(1.0 / 60);   // 0.267 s: past time + fade
    check(lightFlashCount(world) == 0, "gone after time + fade");
    session.stop();
}

void budget(JobSystem& jobs) {
    std::vector<Diagnostic> problems;
    const EffectBundle b = parsed(kBundle, problems);
    for (uint32_t cap : {2u, 0u}) {
        effectBundleSettings().maxLights = cap;
        World world;
        TestInstance instance;
        int played = 0;
        instance.fn = [&](GameContext& game) {
            for (int i = 0; i < 5; ++i) {
                BundlePlay at;
                at.position = {float(i), 0, 0};
                at.seed = uint32_t(i);
                played += playBundle(game, b, at) ? 1 : 0;
            }
        };
        PlaySession session(world, jobs, instance);
        session.start();
        session.update(1.0 / 60);
        check(lightFlashCount(world) == cap, "effect_lights " + std::to_string(cap) + " caps the flashes");
        // (No clips load without assets, so the mixer has nothing to count: every play goes on
        // past the light to its sound, decal and the rest.)
        check(played == 5, "every play still plays the rest (effect_lights " + std::to_string(cap) + ")");
        size_t decals = 0;
        world.each<const DecalLifetime>([&](Entity, const DecalLifetime&) { ++decals; });
        check(decals == 5, "every play still leaves its mark (effect_lights " + std::to_string(cap) + ")");
        session.stop();
    }
    effectBundleSettings().maxLights = 8;
}

void files(JobSystem& jobs) {
    const fs::path root = fs::temp_directory_path() / "shockwave-effect-bundles";
    fs::remove_all(root);
    fs::create_directories(root / "Effects");
    const fs::path file = root / "Effects/pop.swfx";
    std::ofstream(file) << "swfx 1\nlight intensity 5 time 0.5 fade 0.5\n";
    auto first = findEffectBundle(root, "Effects/pop.swfx");
    check(first && first->light && first->light->intensity == 5.0f, "a bundle is read");
    check(findEffectBundle(root, "Effects/pop.swfx") == first, "and kept");
    std::ofstream(file) << "swfx 1\nlight intensity 7 time 0.5 fade 0.5\n";
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
    auto second = findEffectBundle(root, "Effects/pop.swfx");
    check(second && second->light && second->light->intensity == 7.0f, "read again when it changes");
    check(!findEffectBundle(root, "Effects/none.swfx"), "a missing bundle is null");
    check(!findEffectBundle(root, "../pop.swfx"), "a path outside Content is null");

    // Missing files are reported by line.
    std::vector<Diagnostic> problems;
    const EffectBundle b = parsed(kBundle, problems);
    checkEffectBundleFiles(b, root, "Effects/boom.swfx", problems);
    check(
        problems.size() == 6 && problems[0].code == "BundleMissingFile" && problems[0].line == 3,
        "every missing file, by line");

    // A surface row's bundle plays in place of its decal.
    problems.clear();
    SurfaceTable table;
    check(
        parseSurfaces(
            "swsurfaces 1\nsurface default bundle Effects/pop.swfx decal Decals/x.swmaterial\n",
            "Config/Surfaces.swsurfaces", table, problems),
        "a surface row takes a bundle");
    check(table.exact("default")->bundle == "Effects/pop.swfx", "the row's bundle");
    problems.clear();
    SurfaceTable wrong;
    check(
        !parseSurfaces("swsurfaces 1\nsurface default bundle Effects/pop.efkefc\n", "s", wrong, problems),
        "a bundle must be a .swfx");
    projectSurfaces() = table;
    effectBundleSettings().contentRoot = root;
    World world;
    TestInstance instance;
    Entity mark;
    instance.fn = [&](GameContext& game) { mark = spawnImpact(game, {0, 0, 0}, {0, 1, 0}, "default"); };
    PlaySession session(world, jobs, instance);
    session.start();
    session.update(1.0 / 60);
    check(!mark.valid() && lightFlashCount(world) == 1, "the surface's bundle played instead of its decal");
    session.stop();
    projectSurfaces() = {};
    effectBundleSettings().contentRoot.clear();
    clearEffectBundles();
    fs::remove_all(root);
}

void schema() {
    const std::string text = effectBundleSchemaText();
    for (const char* kind : {"particles", "light", "light_offset", "sound", "decal", "shake", "noise"})
        check(text.find(std::string("### ") + kind + "\n") != std::string::npos, std::string("the schema has ") + kind);
    check(text.find("BundleTooMany") != std::string::npos, "the schema lists the codes");
}

}   // namespace

int main() {
    try {
        JobSystem jobs(2);
        parser();
        choices();
        play(jobs);
        budget(jobs);
        files(jobs);
        schema();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
    std::cout << "effect bundles: all checks passed\n";
    return 0;
}
