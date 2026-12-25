#include <GameFramework/EffectBundle.h>

#include <GameFramework/GameMode.h>

#include <AI/AIWorld.h>
#include <Assets/AssetGraph.h>
#include <Assets/Assets.h>
#include <Audio/Audio.h>
#include <Core/Log.h>
#include <Core/SafePath.h>
#include <Effects/EffectsWorld.h>
#include <Engine/CameraRig.h>
#include <Engine/Components.h>
#include <Engine/Decals.h>
#include <Engine/Engine.h>
#include <Engine/Hierarchy.h>
#include <Engine/LightFlash.h>
#include <Engine/Systems.h>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace shockwave {

namespace {

// ---- The format, as a table: the parser and the schema both read it ----

struct KeySpec {
    const char* name;
    int values;   // numbers after the key
    float min, max;
    bool minExclusive;   // more than min, not at least
    const char* fallback;   // the default, as text
    const char* meaning;
};

struct LineSpec {
    const char* kind;
    const char* path;   // what the Content path after the kind is; null: none
    const char* extension;   // the path must end in this; null: any
    int positional;   // numbers straight after the kind (light_offset); 0: none
    size_t most;   // lines of this kind a bundle may have
    std::vector<KeySpec> keys;
    const char* meaning;
    float low = -10.0f, high = 10.0f;   // the positional numbers' range
    const char* unit = " metres";
};

const std::vector<LineSpec>& lineSpecs() {
    static const std::vector<LineSpec> specs = {
        {"particles",
         "a particle effect (.efkefc)",
         nullptr,
         0,
         kMaxBundleParticles,
         {{"scale", 1, 0.0f, 100.0f, true, "1", "multiplies the effect's size (and BundlePlay::scale)"}},
         "Plays the effect at the position, its up along the normal. Up to four lines."},
        {"light",
         nullptr,
         nullptr,
         0,
         1,
         {{"color", 3, 0.0f, 100.0f, false, "1 1 1", "linear red, green, blue"},
          {"intensity", 1, 0.0f, 100000.0f, true, "10", "the light at the peak"},
          {"range", 1, 0.0f, 1000.0f, true, "6", "metres it reaches"},
          {"time", 1, 0.0f, 10.0f, false, "0.1", "seconds at the peak"},
          {"fade", 1, 0.0f, 10.0f, false, "0.1", "seconds from the peak to nothing"}},
         "A point light that flashes: at the peak at once, then fades. No shadows. The "
         "project's effect_lights caps how many are alive; time and fade can't both be 0."},
        {"light_offset",
         nullptr,
         nullptr,
         3,
         1,
         {},
         "Three numbers, -10 to 10: where the light is, in metres from the position, turned so "
         "+Y is along the normal. Default 0 0 0."},
        {"sound",
         "an audio clip",
         nullptr,
         0,
         kMaxBundleSounds,
         {{"volume", 1, 0.0f, 4.0f, false, "1", "loudness"},
          {"pitch_random", 1, 0.0f, 0.9f, false, "0", "the pitch varies up to this much either way (0.08: 8%)"}},
         "A sound at the position. Up to eight lines: each play picks one, by BundlePlay::seed."},
        {"decal",
         "a decal material (.swmaterial)",
         ".swmaterial",
         0,
         1,
         {{"size", 1, 0.0f, 20.0f, true, "0.5", "metres across (times BundlePlay::scale)"},
          {"life", 1, 0.0f, 3600.0f, false, "30", "seconds; it fades over the last 2. 0 lasts until removed"}},
         "A mark on the surface, facing out along the normal, as impacts leave."},
        {"shake",
         nullptr,
         nullptr,
         0,
         1,
         {{"trauma", 1, 0.0f, 1.0f, true, "0.3", "added to the primary camera's CameraShake"},
          {"radius", 1, 0.0f, 500.0f, true, "10", "metres: all of it within a third, none at the radius"}},
         "Shakes the camera of whoever is near."},
        {"noise",
         nullptr,
         nullptr,
         0,
         1,
         {{"radius", 1, 0.0f, 1000.0f, true, "20", "metres the AI hears it from"}},
         "Tells the AI (docs/AI.md) it happened: agents of other teams in range remember it."},
        {"priority",
         nullptr,
         nullptr,
         1,
         1,
         {},
         "0, 1 or 2 (PT6): when the particle pool fills, 0 (background) is refused first and "
         "stopped to make room, 2 (important) always plays. Default 1. BundlePlay::priority "
         "can override it.",
         0.0f,
         2.0f,
         ""},
        {"max_distance",
         nullptr,
         nullptr,
         1,
         1,
         {},
         "Metres, 0 to 100000: beyond this from the camera the particles aren't started "
         "(particle_quality shortens it). Default 0: always.",
         0.0f,
         100000.0f},
        {"low_res",
         nullptr,
         nullptr,
         1,
         1,
         {},
         "0 or 1 (PT7b): 1 lets its see-through smoke draw at half resolution when the "
         "particle_resolution setting is half. For big soft clouds, not sparks. Default 0.",
         0.0f,
         1.0f,
         ""},
        {"bounds",
         nullptr,
         nullptr,
         1,
         1,
         {},
         "Metres, 0 to 1000: the particles' radius around the position, for skipping them off "
         "screen. Default 0: measured as they play.",
         0.0f,
         1000.0f},
    };
    return specs;
}

const LineSpec* findSpec(std::string_view kind) {
    for (const LineSpec& s : lineSpecs())
        if (kind == s.kind) return &s;
    return nullptr;
}

std::string kinds() {
    std::string out;
    for (const LineSpec& s : lineSpecs()) out += (out.empty() ? "" : ", ") + std::string(s.kind);
    return out;
}

bool readNumber(std::istringstream& row, float& v) {
    std::string word;
    if (!(row >> word)) return false;
    char* end = nullptr;
    const double d = std::strtod(word.c_str(), &end);
    if (end == word.c_str() || *end != '\0' || !std::isfinite(d)) return false;
    v = float(d);
    return true;
}

std::string numberText(float v) {
    std::ostringstream o;
    o << v;
    return o.str();
}

std::string rangeText(const KeySpec& k) {
    std::ostringstream o;
    o << (k.minExclusive ? "more than " : "") << k.min << (k.minExclusive ? " and at most " : " to ") << k.max;
    return o.str();
}

// The shortest rotation taking +Y to n (unit).
glm::quat upTo(const glm::vec3& n) {
    const glm::vec3 up(0, 1, 0);
    const float c = glm::dot(up, n);
    if (c < -0.9999f) return glm::quat(0, 0, 0, 1);
    const glm::vec3 axis = glm::cross(up, n);
    return glm::normalize(glm::quat(1.0f + c, axis.x, axis.y, axis.z));
}

uint32_t hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

}   // namespace

bool parseEffectBundle(
    std::string_view text, const std::string& file, EffectBundle& out, std::vector<Diagnostic>& problems) {
    const size_t before = problems.size();
    auto problem = [&](int line, std::string code, std::string message) {
        Diagnostic d;
        d.code = std::move(code);
        d.file = file;
        d.line = line;
        d.message = std::move(message);
        problems.push_back(std::move(d));
    };
    std::istringstream in{std::string(text)};
    std::string line;
    int number = 0;
    bool header = false;
    EffectBundle read;
    std::map<std::string, size_t> counts;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (const size_t hashAt = line.find('#'); hashAt != std::string::npos) line.erase(hashAt);
        std::istringstream row(line);
        std::string word;
        if (!(row >> word)) continue;
        if (!header) {
            int version = 0;
            std::string rest;
            if (word != "swfx" || !(row >> version) || version != 1 || (row >> rest)) {
                problem(number, "BundleHeader", "the file must start with 'swfx 1'");
                return false;
            }
            header = true;
            continue;
        }
        const LineSpec* spec = findSpec(word);
        if (!spec) {
            problem(number, "BundleSyntax", "unknown line '" + word + "' (" + kinds() + ")");
            continue;
        }
        if (++counts[word] > spec->most) {
            problem(
                number, "BundleTooMany",
                spec->most == 1 ? word + " given twice"
                                : "more than " + std::to_string(spec->most) + " " + word + " lines");
            continue;
        }
        std::string path;
        bool ok = true;
        if (spec->path) {
            std::string why;
            if (!(row >> path)) {
                problem(number, "BundleSyntax", word + " needs " + spec->path + ", as a Content path");
                continue;
            }
            if (!checkRelativePath(path, why)) {
                problem(number, "BundleSyntax", word + " " + path + ": " + why);
                continue;
            }
            if (spec->extension && std::filesystem::path(path).extension() != spec->extension) {
                problem(number, "BundleSyntax", word + " names a " + spec->extension + ", not '" + path + "'");
                continue;
            }
        }
        std::vector<float> positional(size_t(spec->positional), 0.0f);
        for (float& v : positional)
            if (ok && !readNumber(row, v)) {
                problem(
                    number, "BundleSyntax",
                    word + " needs " +
                        (spec->positional == 1 ? std::string("a number")
                                               : std::to_string(spec->positional) + " numbers"));
                ok = false;
            } else if (ok && (v < spec->low || v > spec->high)) {
                problem(
                    number, "BundleRange",
                    word + (spec->positional == 1 ? " must be " : " numbers must be ") + numberText(spec->low) +
                        " to " + numberText(spec->high) + spec->unit);
                ok = false;
            }
        std::map<std::string, std::vector<float>> values;
        std::string key;
        while (ok && row >> key) {
            const KeySpec* k = nullptr;
            for (const KeySpec& candidate : spec->keys)
                if (key == candidate.name) k = &candidate;
            if (!k) {
                std::string names;
                for (const KeySpec& candidate : spec->keys)
                    names += (names.empty() ? "" : ", ") + std::string(candidate.name);
                problem(
                    number, "BundleSyntax",
                    "unknown key '" + key + "' for " + word +
                        (names.empty() ? " (it takes none)" : " (" + names + ")"));
                ok = false;
                break;
            }
            if (values.count(key)) {
                problem(number, "BundleSyntax", key + " given twice");
                ok = false;
                break;
            }
            std::vector<float>& v = values[key];
            v.resize(size_t(k->values));
            for (float& x : v) {
                if (!readNumber(row, x)) {
                    problem(
                        number, "BundleSyntax",
                        key + " needs " +
                            (k->values == 1 ? std::string("a number") : std::to_string(k->values) + " numbers"));
                    ok = false;
                    break;
                }
                if ((k->minExclusive ? x <= k->min : x < k->min) || x > k->max) {
                    problem(number, "BundleRange", word + " " + key + " must be " + rangeText(*k));
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) continue;
        auto get = [&](const char* name, float fallback, size_t i = 0) {
            auto it = values.find(name);
            return it == values.end() ? fallback : it->second[i];
        };
        if (word == "particles") {
            read.particles.push_back({path, get("scale", 1.0f), number});
        } else if (word == "light") {
            BundleLight l;
            l.color = glm::vec3(get("color", 1.0f, 0), get("color", 1.0f, 1), get("color", 1.0f, 2));
            l.intensity = get("intensity", l.intensity);
            l.range = get("range", l.range);
            l.time = get("time", l.time);
            l.fade = get("fade", l.fade);
            l.line = number;
            if (l.time + l.fade <= 0.0f) {
                problem(number, "BundleRange", "light time and fade can't both be 0: it would never show");
                continue;
            }
            read.light = l;
        } else if (word == "light_offset") {
            read.lightOffset = glm::vec3(positional[0], positional[1], positional[2]);
        } else if (word == "sound") {
            read.sounds.push_back({path, get("volume", 1.0f), get("pitch_random", 0.0f), number});
        } else if (word == "decal") {
            read.decal = BundleDecal{path, get("size", 0.5f), get("life", 30.0f), number};
        } else if (word == "shake") {
            read.shake = BundleShake{get("trauma", 0.3f), get("radius", 10.0f), number};
        } else if (word == "noise") {
            read.noise = BundleNoise{get("radius", 20.0f), number};
        } else if (word == "priority") {
            if (positional[0] != std::floor(positional[0])) {
                problem(number, "BundleRange", "priority must be 0, 1 or 2");
                continue;
            }
            read.priority = static_cast<int>(positional[0]);
        } else if (word == "max_distance") {
            read.maxDistance = positional[0];
        } else if (word == "bounds") {
            read.bounds = positional[0];
        } else if (word == "low_res") {
            if (positional[0] != 0.0f && positional[0] != 1.0f) {
                problem(number, "BundleRange", "low_res must be 0 or 1");
                continue;
            }
            read.lowRes = positional[0] == 1.0f;
        }
    }
    if (!header) problem(0, "BundleHeader", "empty file: it must start with 'swfx 1'");
    if (problems.size() != before) return false;
    out = std::move(read);
    return true;
}

bool readEffectBundle(
    const std::filesystem::path& path, const std::string& file, EffectBundle& out, std::vector<Diagnostic>& problems) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        Diagnostic d;
        d.code = "BundleMissingFile";
        d.file = file;
        d.message = "can't read " + path.string();
        problems.push_back(std::move(d));
        return false;
    }
    std::stringstream text;
    text << in.rdbuf();
    return parseEffectBundle(text.str(), file, out, problems);
}

void checkEffectBundleFiles(
    const EffectBundle& bundle, const std::filesystem::path& contentRoot, const std::string& file,
    std::vector<Diagnostic>& problems) {
    auto need = [&](const std::string& path, int line) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(contentRoot / path, ec)) return;
        Diagnostic d;
        d.code = "BundleMissingFile";
        d.file = file;
        d.line = line;
        d.message = path + " isn't in Content";
        problems.push_back(std::move(d));
    };
    for (const BundleParticles& p : bundle.particles) need(p.path, p.line);
    for (const BundleSound& s : bundle.sounds) need(s.path, s.line);
    if (bundle.decal) need(bundle.decal->path, bundle.decal->line);
}

std::string effectBundleSchemaText() {
    std::ostringstream o;
    o << R"(# Effect bundle file reference

Generated by `player --effect-bundle-schema docs/EffectBundleSchema.md`. See
[Effect bundles](EffectBundles.md) for how games play them.

## Content/**/*.swfx

Strict text: the first line is `swfx 1`, then one line per part, each optional. `#` starts a
comment. Paths are inside Content, with `/` between folders.

```text
swfx 1
particles Effects/explosion_small.efkefc scale 1.0
light color 1.0 0.7 0.35 intensity 40 range 9 time 0.18 fade 0.12
light_offset 0 0.4 0
sound Audio/Explosions/small_01.ogg volume 1.0 pitch_random 0.08
sound Audio/Explosions/small_02.ogg volume 1.0 pitch_random 0.08
decal Decals/scorch.swmaterial size 1.6 life 45
shake trauma 0.5 radius 12
noise radius 40
```

)";
    for (const LineSpec& s : lineSpecs()) {
        o << "### " << s.kind << "\n\n" << s.meaning << "\n\n";
        if (s.path) o << "Takes " << s.path << " first.";
        if (s.most > 1) o << (s.path ? " " : "") << "At most " << s.most << " lines.";
        if (s.path || s.most > 1) o << "\n\n";
        if (s.keys.empty()) continue;
        o << "| Key | Values | Default | Meaning |\n|---|---|---|---|\n";
        for (const KeySpec& k : s.keys)
            o << "| " << k.name << " | " << (k.values == 1 ? "" : std::to_string(k.values) + " numbers, ")
              << rangeText(k) << " | " << k.fallback << " | " << k.meaning << " |\n";
        o << "\n";
    }
    o << R"(## Problems

| Code | Meaning |
|---|---|
| BundleHeader | The first line isn't `swfx 1`. |
| BundleSyntax | An unknown line or key, a missing value, or a path that isn't a Content path. |
| BundleRange | A number outside its range. |
| BundleTooMany | More of a line than a bundle may have. |
| BundleMissingFile | A path that isn't in Content (`player --check`). |
)";
    return o.str();
}

void registerEffectBundleAssets() {
    static bool done = false;
    if (done) return;
    done = true;
    registerAssetProvider("effect bundles", {".swfx"}, [](AssetReader& r, std::string& error) {
        EffectBundle bundle;
        std::vector<Diagnostic> problems;
        const bool ok = parseEffectBundle(r.text(), r.id(), bundle, problems);
        if (!ok && !problems.empty()) error = problems.front().text();
        for (const BundleParticles& p : bundle.particles) r.content(p.path, "particles", p.line, AssetKind::Effect);
        for (const BundleSound& s : bundle.sounds) r.content(s.path, "sound", s.line, AssetKind::Audio);
        if (bundle.decal) r.content(bundle.decal->path, "decal", bundle.decal->line, AssetKind::Material);
        return ok;
    });
}

BundleSoundChoice chooseBundleSound(const EffectBundle& bundle, uint32_t seed) {
    BundleSoundChoice choice;
    if (bundle.sounds.empty()) return choice;
    const uint32_t a = hash(seed * 2u + 1u), b = hash(seed * 2u + 2u);
    choice.index = int(a % uint32_t(bundle.sounds.size()));
    const float spread = bundle.sounds[size_t(choice.index)].pitchRandom;
    const float unit = float(b >> 8) / float(1u << 24);   // 0..1
    choice.pitch = 1.0f + spread * (unit * 2.0f - 1.0f);
    return choice;
}

float bundleShakeTrauma(const BundleShake& shake, float distance) {
    if (!(shake.radius > 0.0f) || distance >= shake.radius) return 0.0f;
    const float full = shake.radius / 3.0f;
    if (distance <= full) return shake.trauma;
    return shake.trauma * (1.0f - (distance - full) / (shake.radius - full));
}

EffectBundleSettings& effectBundleSettings() {
    static EffectBundleSettings settings;
    return settings;
}

namespace {

struct CachedBundle {
    std::filesystem::file_time_type written{};
    std::shared_ptr<const EffectBundle> bundle;
    bool missing = false;
};
std::mutex& cacheMutex() {
    static std::mutex m;
    return m;
}
std::map<std::string, CachedBundle>& cache() {
    static std::map<std::string, CachedBundle> c;
    return c;
}

}   // namespace

std::shared_ptr<const EffectBundle> findEffectBundle(const std::filesystem::path& contentRoot, std::string_view path) {
    std::string why;
    if (!checkRelativePath(path, why)) {
        SW_LOG(LogGame, Warning, "effect bundle {}: {}", path, why);
        return nullptr;
    }
    const std::filesystem::path file = contentRoot / std::string(path);
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(file, ec);
    std::lock_guard lock(cacheMutex());
    CachedBundle& entry = cache()[file.generic_string()];
    if (ec) {
        if (!entry.missing) SW_LOG(LogGame, Warning, "effect bundle {} isn't in Content", path);
        entry = CachedBundle{};
        entry.missing = true;   // said once, until it's there again
        return nullptr;
    }
    entry.missing = false;
    if (entry.written == written) return entry.bundle;   // as read last time (null: it had problems)
    entry.written = written;
    auto bundle = std::make_shared<EffectBundle>();
    std::vector<Diagnostic> problems;
    if (!readEffectBundle(file, std::string(path), *bundle, problems)) {
        for (const Diagnostic& d : problems) SW_LOG(LogGame, Warning, "{}", d.text());
        entry.bundle = nullptr;
        return nullptr;
    }
    entry.bundle = std::move(bundle);
    return entry.bundle;
}

void clearEffectBundles() {
    std::lock_guard lock(cacheMutex());
    cache().clear();
}

bool playBundle(GameContext& game, std::string_view bundle, const BundlePlay& play) {
    std::filesystem::path root = effectBundleSettings().contentRoot;
    if (root.empty() && game.engine) root = game.engine->assets().contentRoot();
    const std::shared_ptr<const EffectBundle> b = findEffectBundle(root, bundle);
    return b && playBundle(game, *b, play);
}

bool playBundle(GameContext& game, const EffectBundle& bundle, const BundlePlay& play) {
    const glm::vec3 p = play.position;
    const bool hasNormal = glm::dot(play.normal, play.normal) > 1e-8f;
    const glm::vec3 n = hasNormal ? glm::normalize(play.normal) : glm::vec3(0, 1, 0);
    const glm::quat facing = upTo(n);
    const float scale = play.scale > 0.0f ? play.scale : 1.0f;

    // PT6: the bundle's priority (or the play's), max distance and bounds.
    const Effects::PlayOptions options{
        std::clamp(play.priority >= 0 ? play.priority : bundle.priority, 0, 2), bundle.maxDistance, bundle.bounds,
        bundle.lowRes};
    for (const BundleParticles& part : bundle.particles)
        game.effects().play(part.path, p, facing, part.scale * scale, options);

    if (bundle.light) {
        LightFlashDesc flash;
        flash.color = bundle.light->color;
        flash.intensity = bundle.light->intensity;
        flash.range = bundle.light->range;
        flash.time = bundle.light->time;
        flash.fade = bundle.light->fade;
        spawnLightFlash(game.world, p + facing * bundle.lightOffset, flash, effectBundleSettings().maxLights);
    }

    if (const BundleSoundChoice choice = chooseBundleSound(bundle, play.seed); choice.index >= 0) {
        const BundleSound& s = bundle.sounds[size_t(choice.index)];
        AudioSource source;
        source.volume = s.volume;
        source.pitch = choice.pitch;
        source.maxDistance = 60.0f;
        game.audio().playAt(s.path, p, source);
    }

    // The mark needs its material loaded: without one it would draw as a plain square (tools
    // and tests without an engine still get the entity, as spawnImpact does).
    if (bundle.decal && hasNormal) {
        const MaterialHandle material =
            game.engine ? game.engine->assets().findMaterial(bundle.decal->path) : MaterialHandle{};
        if (material.valid() || !game.engine) {
            ImpactDecal impact;
            impact.position = p;
            impact.normal = n;
            impact.receiver = play.receiver;
            impact.decal.material = material;
            const float size = bundle.decal->size * scale;
            impact.decal.size = glm::vec3(size, size, std::max(0.05f, size * 0.5f));
            impact.seed = hash(play.seed + 0x9e3779b9u) | 1u;
            impact.lifetime = bundle.decal->life;
            impact.fade = std::min(2.0f, bundle.decal->life);
            spawnImpactDecal(game.world, impact);
        } else {
            SW_LOG(LogGame, Warning, "effect bundle decal {} isn't loaded; no mark", bundle.decal->path);
        }
    }

    if (bundle.shake) {
        const Entity camera = primaryCamera(game.world);
        if (camera.valid()) {
            const glm::vec3 eye(worldMatrix(game.world, camera)[3]);
            const float trauma = bundleShakeTrauma(*bundle.shake, glm::length(eye - p));
            if (trauma > 0.0f) {
                CameraShake* shake = game.world.get<CameraShake>(camera);
                if (!shake) shake = &game.world.add<CameraShake>(camera);
                shake->trauma = std::min(1.0f, shake->trauma + trauma);
            }
        }
    }

    if (bundle.noise) game.ai().reportNoise(p, bundle.noise->radius, play.source, play.team);
    return true;
}

}   // namespace shockwave
