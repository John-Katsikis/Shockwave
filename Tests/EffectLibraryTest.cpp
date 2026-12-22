// The shooter effect library (PT5; docs/EffectLibrary.md): every bundle in
// Templates/Effects reads without problems and names files that are there, and every
// effect, simulated at 60 Hz with no GPU, stays within the particle budget its bundle
// states, ends by itself within its stated seconds (ambient ones run on), and builds
// triangles with no NaN in them.
#include <Effects/Effects.h>
#include <Engine/Camera.h>
#include <Engine/World.h>
#include <GameFramework/EffectBundle.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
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

// The "# library: budget N seconds S size M m" line Tools/MakeEffects.py writes; seconds
// is "ambient" for effects that run until stopped (negative here).
struct Stated {
    int budget = -1;
    float seconds = -1.0f;
};

Stated stated(const fs::path& file) {
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("# library:", 0) != 0) continue;
        std::istringstream words(line.substr(10));
        std::string key, value;
        Stated out;
        while (words >> key >> value) {
            if (key == "budget") out.budget = std::stoi(value);
            if (key == "seconds" && value != "ambient") out.seconds = std::stof(value);
        }
        return out;
    }
    return {};
}

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

struct Result {
    int peak = 0;
    float endedAt = -1.0f;   // seconds; negative: still running at the end
    size_t vertices = 0;
};

// Plays one effect from the origin, firing up, as playBundle does with an up normal.
Result simulate(Effects& effects, const std::string& effect, float seconds, const std::string& what) {
    World world;
    const glm::mat4 view = glm::lookAt(glm::vec3(0, 2, 10), glm::vec3(0, 1.5f, 0), glm::vec3(0, 1, 0));
    const glm::mat4 projection = perspectiveReverseZ(glm::radians(60.0f), 16.0f / 9.0f, 0.1f);
    const Effects::Handle handle = effects.play(effect, glm::mat4(1.0f));
    check(handle >= 0, what + ": didn't play");
    Result out;
    const int frames = static_cast<int>(std::ceil(seconds * 60.0f));
    for (int frame = 1; frame <= frames; ++frame) {
        effects.update(world, 1.0 / 60.0);
        const ParticleDrawList list = effects.build(view, projection);
        out.peak = std::max<int>(out.peak, static_cast<int>(effects.stats().particles));
        out.vertices += list.vertices.size();
        for (const ParticleVertex& v : list.vertices)
            check(
                finite(v.position) && finite(v.uv) && finite(v.alphaUV) && finite(v.nextUV),
                what + ": a vertex isn't a number on frame " + std::to_string(frame));
        if (!effects.exists(handle)) {
            out.endedAt = frame / 60.0f;
            break;
        }
    }
    effects.stopAll();
    effects.update(world, 1.0 / 60.0);
    return out;
}

}   // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2, "usage: effect_library_test <source folder>");
        const fs::path content = fs::path(argv[1]) / "Templates" / "Effects";
        const fs::path library = content / "Effects" / "Library";
        std::vector<fs::path> bundles;
        for (const auto& entry : fs::directory_iterator(library))
            if (entry.path().extension() == ".swfx") bundles.push_back(entry.path());
        std::sort(bundles.begin(), bundles.end());
        check(bundles.size() == 21, "expected 21 bundles in the library, found " + std::to_string(bundles.size()));

        Effects effects(nullptr);
        effects.setContentFolder(content);
        int ambient = 0;
        for (const fs::path& path : bundles) {
            const std::string name = path.stem().string();
            const std::string file = "Effects/Library/" + path.filename().string();
            EffectBundle bundle;
            std::vector<Diagnostic> problems;
            check(readEffectBundle(path, file, bundle, problems) && problems.empty(), name + ": bundle has problems");
            checkEffectBundleFiles(bundle, content, file, problems);
            if (!problems.empty()) check(false, name + ": names a file that isn't there: " + problems.front().message);
            check(bundle.particles.size() == 1, name + ": expected one particles line");
            const std::string& effect = bundle.particles[0].path;
            for (const EffectProblem& problem : effects.validate(effect)) check(false, name + ": " + problem.message);

            const Stated limits = stated(path);
            check(limits.budget > 0, name + ": no \"# library: budget\" line");
            const bool endless = limits.seconds < 0;
            // Not effects.duration(): an emitter with no count limit (the smoke grenade's
            // plume, the tracer's trail) reads as endless there even when its parent ends it.
            // Ambient effects run ten seconds, long enough to reach their steady count.
            const Result result = simulate(effects, effect, endless ? 10.0f : limits.seconds + 0.5f, name);
            std::printf(
                "%-18s peak %4d of %4d, %s\n", name.c_str(), result.peak, limits.budget,
                endless ? "ambient" : ("ended at " + std::to_string(result.endedAt) + " s").c_str());
            check(result.vertices > 0, name + ": never drew anything");
            check(
                result.peak <= limits.budget,
                name + ": " + std::to_string(result.peak) + " particles, over its budget");
            if (endless) {
                ++ambient;
                check(result.endedAt < 0, name + ": an ambient effect stopped by itself");
            } else {
                check(result.endedAt > 0, name + ": still running after its seconds");
                check(result.endedAt <= limits.seconds + 1.0f / 60.0f, name + ": ran longer than its seconds");
            }
        }
        check(ambient == 5, "expected five ambient effects");
        std::cout << "effect library: all " << bundles.size() << " effects ok\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
