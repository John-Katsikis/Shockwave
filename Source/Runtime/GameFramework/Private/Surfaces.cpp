#include <GameFramework/Surfaces.h>

#include <Assets/AssetGraph.h>
#include <Assets/Assets.h>
#include <Assets/Material.h>
#include <Audio/Audio.h>
#include <Core/Log.h>
#include <Effects/EffectsWorld.h>
#include <Engine/Decals.h>
#include <Engine/Engine.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/GameMode.h>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

namespace shockwave {

namespace {

constexpr const char* kFlesh = "flesh";   // the surface gore = false leaves out

// A problem with one row, logged the first time only.
void warnOnce(const SurfaceResponse& r, const std::string& what) {
    static std::set<std::string> said;
    if (said.insert(r.name + ": " + what).second)
        SW_LOG(LogGame, Warning, "surface {}: {}; its impacts leave no mark", r.name, what);
}

// The shortest rotation taking +Y to n (unit).
glm::quat upTo(const glm::vec3& n) {
    const glm::vec3 up(0, 1, 0);
    const float c = glm::dot(up, n);
    if (c < -0.9999f) return glm::quat(0, 0, 0, 1);   // straight down: half a turn about Z
    const glm::vec3 axis = glm::cross(up, n);
    return glm::normalize(glm::quat(1.0f + c, axis.x, axis.y, axis.z));
}

bool readFloat(std::istringstream& row, float& v) {
    double d = 0;
    if (!(row >> d) || !std::isfinite(d)) return false;
    v = float(d);
    return true;
}

uint32_t seedFor(const glm::vec3& p) {
    uint32_t bits[3];
    std::memcpy(bits, &p, sizeof bits);
    uint32_t h = 2166136261u;
    for (uint32_t b : bits) h = (h ^ b) * 16777619u;
    return h ? h : 1;
}

}   // namespace

const SurfaceResponse* SurfaceTable::exact(std::string_view surface) const {
    for (const SurfaceResponse& r : surfaces)
        if (r.name == surface) return &r;
    return nullptr;
}

const SurfaceResponse* SurfaceTable::find(std::string_view surface) const {
    if (const SurfaceResponse* r = exact(surface)) return r;
    if (surface != "default" && m_warned->insert(std::string(surface)).second)
        SW_LOG(LogGame, Warning, "surface '{}' isn't in Config/Surfaces.swsurfaces; using default", surface);
    return exact("default");
}

std::filesystem::path surfaceTablePath(const std::filesystem::path& projectRoot) {
    return projectRoot / "Config" / "Surfaces.swsurfaces";
}

bool parseSurfaces(
    std::string_view text, const std::string& file, SurfaceTable& out, std::vector<Diagnostic>& problems) {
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
    SurfaceTable read;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream row(line);
        std::string word;
        if (!(row >> word) || word[0] == '#') continue;
        if (!header) {
            int version = 0;
            if (word != "swsurfaces" || !(row >> version) || version != 1) {
                problem(number, "SurfacesHeader", "the file must start with 'swsurfaces 1'");
                return false;
            }
            header = true;
            continue;
        }
        if (word != "surface") {
            problem(number, "SurfacesSyntax", "unknown line '" + word + "' (only surface lines)");
            continue;
        }
        SurfaceResponse r;
        r.line = number;
        if (!(row >> r.name) || !validSurfaceName(r.name)) {
            problem(
                number, "SurfacesSyntax", "surface needs a name: 1 to 32 of a-z, 0-9 and _, starting with a letter");
            continue;
        }
        std::set<std::string> seen;
        bool ok = true;
        std::string key;
        while (ok && row >> key) {
            if (key[0] == '#') break;
            if (key != "decal" && key != "size" && key != "life" && key != "effect" && key != "sound" &&
                key != "bundle") {
                problem(
                    number, "SurfacesSyntax", "unknown key '" + key + "' (decal, size, life, effect, sound, bundle)");
                ok = false;
                break;
            }
            if (!seen.insert(key).second) {
                problem(number, "SurfacesSyntax", key + " given twice");
                ok = false;
                break;
            }
            if (key == "size" || key == "life") {
                float v = 0;
                if (!readFloat(row, v)) {
                    problem(number, "SurfacesSyntax", key + " needs a number");
                    ok = false;
                } else if (key == "size" && !(v > 0 && v <= 10)) {
                    problem(number, "SurfacesRange", "size must be more than 0 and at most 10 metres");
                    ok = false;
                } else if (key == "life" && !(v >= 0 && v <= 3600)) {
                    problem(number, "SurfacesRange", "life must be 0 to 3600 seconds (0 lasts until removed)");
                    ok = false;
                }
                (key == "size" ? r.size : r.life) = v;
                continue;
            }
            std::string path;
            if (!(row >> path) || path[0] == '#') {
                problem(number, "SurfacesSyntax", key + " needs a Content path");
                ok = false;
                break;
            }
            if (path.find("..") != std::string::npos || path.find('\\') != std::string::npos || path[0] == '/') {
                problem(number, "SurfacesSyntax", key + " must be a path inside Content with / between folders");
                ok = false;
                break;
            }
            if (key == "decal" && std::filesystem::path(path).extension() != ".swmaterial") {
                problem(number, "SurfacesSyntax", "decal names a .swmaterial, not '" + path + "'");
                ok = false;
                break;
            }
            if (key == "bundle" && std::filesystem::path(path).extension() != ".swfx") {
                problem(number, "SurfacesSyntax", "bundle names a .swfx, not '" + path + "'");
                ok = false;
                break;
            }
            (key == "decal" ? r.decal : key == "effect" ? r.effect : key == "bundle" ? r.bundle : r.sound) = path;
        }
        if (!ok) continue;
        if (read.exact(r.name)) {
            problem(number, "SurfacesDuplicate", "surface " + r.name + " is defined twice");
            continue;
        }
        read.surfaces.push_back(std::move(r));
    }
    if (!header) problem(0, "SurfacesHeader", "empty file: it must start with 'swsurfaces 1'");
    if (problems.size() != before) return false;
    read.loaded = true;
    out = std::move(read);
    return true;
}

bool loadSurfaces(const std::filesystem::path& projectRoot, SurfaceTable& out, std::vector<Diagnostic>& problems) {
    const std::filesystem::path path = surfaceTablePath(projectRoot);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        out = SurfaceTable{};
        return true;
    }
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return parseSurfaces(text.str(), "Config/Surfaces.swsurfaces", out, problems);
}

void checkSurfaceFiles(
    const SurfaceTable& table, const std::filesystem::path& contentRoot, const std::string& file,
    std::vector<Diagnostic>& problems) {
    for (const SurfaceResponse& r : table.surfaces)
        for (const std::string* path : {&r.decal, &r.effect, &r.sound, &r.bundle}) {
            if (path->empty()) continue;
            std::error_code ec;
            if (std::filesystem::is_regular_file(contentRoot / *path, ec)) continue;
            Diagnostic d;
            d.code = "SurfacesMissingFile";
            d.file = file;
            d.line = r.line;
            d.object = r.name;
            d.message = "surface " + r.name + ": " + *path + " isn't in Content";
            problems.push_back(std::move(d));
        }
}

void registerSurfaceAssets() {
    static bool done = false;
    if (done) return;
    done = true;
    registerAssetProvider("surfaces", {".swsurfaces"}, [](AssetReader& r, std::string& error) {
        SurfaceTable table;
        std::vector<Diagnostic> problems;
        const bool ok = parseSurfaces(r.text(), r.id(), table, problems);
        if (!ok && !problems.empty()) error = problems.front().text();
        for (const SurfaceResponse& s : table.surfaces) {
            if (!s.decal.empty()) r.content(s.decal, "surface " + s.name + " decal", s.line, AssetKind::Material);
            if (!s.effect.empty()) r.content(s.effect, "surface " + s.name + " effect", s.line, AssetKind::Effect);
            if (!s.sound.empty()) r.content(s.sound, "surface " + s.name + " sound", s.line, AssetKind::Audio);
            if (!s.bundle.empty()) r.content(s.bundle, "surface " + s.name + " bundle", s.line);
        }
        return ok;
    });
}

SurfaceTable& projectSurfaces() {
    static SurfaceTable table;
    return table;
}

Entity spawnImpact(
    GameContext& game, const glm::vec3& point, const glm::vec3& normal, std::string_view surface,
    const ImpactOptions& options) {
    const SurfaceTable& table = projectSurfaces();
    if (!table.loaded) return kNullEntity;   // no table: impacts are off
    const SurfaceResponse* r = table.find(surface);
    if (!r) return kNullEntity;
    const float scale = options.scale > 0 ? options.scale : 1.0f;
    const bool gore = options.gore || r->name != kFlesh;
    if (!r->bundle.empty()) {
        // The bundle (PT4) says everything: decal, particles, sound, light.
        if (!gore) return kNullEntity;
        BundlePlay play;
        play.position = point;
        play.normal = normal;
        play.scale = scale;
        play.receiver = options.receiver;
        play.seed = seedFor(point);
        playBundle(game, r->bundle, play);
        return kNullEntity;
    }
    Entity mark;
    // A decal material that isn't loaded would draw as a plain square: leave the mark out.
    MaterialHandle decalMaterial{};
    bool decalReady = !r->decal.empty() && glm::dot(normal, normal) > 1e-8f;
    if (decalReady && game.engine) {
        decalMaterial = game.engine->assets().findMaterial(r->decal);
        decalReady = decalMaterial.valid();
        if (!decalReady) warnOnce(*r, "decal " + r->decal + " isn't loaded");
    }
    if (decalReady) {
        ImpactDecal impact;
        impact.position = point;
        impact.normal = glm::normalize(normal);
        impact.receiver = options.receiver;
        impact.decal.material = decalMaterial;
        const float size = r->size * scale;
        impact.decal.size = glm::vec3(size, size, std::max(0.05f, size * 0.5f));
        impact.seed = seedFor(point);
        impact.lifetime = r->life;
        impact.fade = std::min(2.0f, r->life);
        mark = spawnImpactDecal(game.world, impact);
    }
    if (gore && !r->effect.empty()) {
        glm::quat facing(1, 0, 0, 0);
        if (glm::dot(normal, normal) > 1e-8f)
            facing = upTo(glm::normalize(normal));   // the effect's up out of the surface
        game.effects().play(r->effect, point, facing, scale);
    }
    if (gore && !r->sound.empty()) {
        AudioSource sound;
        sound.volume = 0.5f;
        sound.maxDistance = 30.0f;
        game.audio().playAt(r->sound, point, sound);
    }
    return mark;
}

std::string surfaceSchemaText() {
    return R"(# Surfaces file reference

Generated by `player --surface-schema docs/SurfaceSchema.md`. See [Surfaces](Surfaces.md) for how
games use it.

## Config/Surfaces.swsurfaces

Optional: without it, `spawnImpact` does nothing. Strict text: the first line is
`swsurfaces 1`, then one line per surface. `#` starts a comment.

```text
swsurfaces 1
surface default decal Decals/bullet_generic.swmaterial size 0.08 life 20 effect Effects/impact_dust.efkefc
surface metal   decal Decals/bullet_metal.swmaterial size 0.06 life 30 effect Effects/impact_sparks.efkefc sound Audio/Impacts/metal.wav
surface flesh   effect Effects/impact_blood.efkefc sound Audio/Impacts/flesh.wav
```

A surface's name is 1 to 32 of `a-z`, `0-9` and `_`, starting with a letter. Materials name
it with `surface metal` (docs/MaterialSchema.md), colliders with a `PhysicsSurface`
component; anything else is `default`. A name the table doesn't have uses `default`, with
one warning per name.

| Key | Value | Default | Meaning |
|---|---|---|---|
| `decal` | a `.swmaterial` in Content | none | The mark left on the surface. |
| `size` | more than 0, up to 10 | `0.08` | Metres across the mark. |
| `life` | 0 to 3600 | `20` | Seconds the mark stays, fading over the last 2; 0 until removed. |
| `effect` | a particle effect in Content | none | Played at the hit, its up along the surface normal. |
| `sound` | an audio clip in Content | none | Played at the hit. |
| `bundle` | an effect bundle (`.swfx`) in Content | none | Played at the hit instead of the decal, effect and sound (docs/EffectBundles.md). |

Every key is optional. The `flesh` surface's effect and sound (or its bundle) are left out
when the game passes `gore = false` (a player setting).

| Code | Problem |
|---|---|
| `SurfacesHeader` | The file doesn't start with `swsurfaces 1`. |
| `SurfacesSyntax` | An unknown line or key, a key given twice, a missing value, or a path outside Content. |
| `SurfacesRange` | `size` or `life` out of range. |
| `SurfacesDuplicate` | Two surfaces with the same name. |
| `SurfacesMissingFile` | A decal, effect, sound or bundle that isn't in Content (`player --check`). |
| `SurfacesUnknown` | A material names a surface the table doesn't have (`player --check`, a warning). |
)";
}

}   // namespace shockwave
