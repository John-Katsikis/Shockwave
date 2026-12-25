// player --check for particle effects: each ParticleEffect a scene has, then every
// .efkefc in Content that no scene uses (game code can still play it). Problems fail the
// check; warnings (parts of an effect that aren't drawn yet) are printed and don't.
// And --effect-info: one effect's support report (A04), or an effect bundle's (PT4), and
// --effect-bundle-schema.
#include "Player.h"

#include <Engine/Components.h>
#include <GameFramework/EffectBundle.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace player {

namespace {

std::string quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char escape[8];
            std::snprintf(escape, sizeof(escape), "\\u%04x", c);
            out += escape;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

}   // namespace

int effectInfo(const fs::path& effect, const fs::path& json) {
    // No project needed: the effect's folder stands in for Content, which is where
    // Effekseer finds its textures and models from.
    shockwave::Effects effects(nullptr);
    effects.setContentFolder(effect.parent_path().empty() ? fs::path(".") : effect.parent_path());
    const shockwave::EffectInfo info = effects.info(effect.filename().generic_string());
    std::string out =
        "{\"effect\": " + quote(effect.generic_string()) + ", \"loaded\": " + (info.loaded ? "true" : "false");
    char duration[32];
    std::snprintf(duration, sizeof(duration), "%.6g", info.duration);
    out += ", \"duration\": " + std::string(duration) + ", \"nodes\": " + std::to_string(info.nodes) +
           ", \"textures\": " + std::to_string(info.textures) + ", \"models\": " + std::to_string(info.models) +
           ", \"sortable_nodes\": " + std::to_string(info.sortableNodes) +
           ", \"materials\": " + std::to_string(info.materials) + ", \"sounds\": " + std::to_string(info.sounds);
    out += ",\n \"problems\": [";
    for (size_t i = 0; i < info.problems.size(); ++i)
        out += std::string(i ? "," : "") + "\n  {\"message\": " + quote(info.problems[i].message) +
               ", \"warning\": " + (info.problems[i].warning ? "true" : "false") + "}";
    out += info.problems.empty() ? "]" : "\n ]";
    out += ",\n \"features\": [";
    for (size_t i = 0; i < info.features.size(); ++i) {
        const shockwave::EffectFeature& f = info.features[i];
        out += std::string(i ? "," : "") + "\n  {\"node\": " + quote(f.node) + ", \"feature\": " + quote(f.feature) +
               ", \"status\": " + quote(f.status) + ", \"detail\": " + quote(f.detail) +
               ", \"setting\": " + quote(f.setting) + "}";
    }
    out += info.features.empty() ? "]}\n" : "\n ]}\n";
    if (json.empty()) {
        // Readable on the terminal; --json for the full report.
        std::printf("%s: %s\n", effect.generic_string().c_str(), info.loaded ? "loaded" : "didn't load");
        for (const auto& p : info.problems)
            std::printf("  %s %s\n", p.warning ? "warning" : "problem", p.message.c_str());
        for (const auto& f : info.features)
            std::printf(
                "  node %-6s %-13s %s%s%s%s\n", f.node.c_str(), f.status.c_str(), f.feature.c_str(),
                f.detail.empty() ? "" : ": ", f.detail.c_str(),
                f.setting.empty() ? "" : (" [" + f.setting + "]").c_str());
    } else {
        std::ofstream file(json);
        file << out;
        file.close();
        if (!file) throw std::runtime_error("can't write " + json.string());
    }
    const bool problem = !info.loaded || std::any_of(info.problems.begin(), info.problems.end(), [](const auto& p) {
        return !p.warning;
    });
    return problem ? 1 : 0;
}

namespace {

// Where a bundle's Content paths start, with no project: the nearest folder above it from
// which every file it names is there, else the nearest named Content, else its own.
fs::path bundleContentRoot(const fs::path& file, const shockwave::EffectBundle& bundle) {
    const fs::path start = fs::absolute(file).parent_path();
    std::vector<std::string> paths;
    for (const auto& p : bundle.particles) paths.push_back(p.path);
    for (const auto& s : bundle.sounds) paths.push_back(s.path);
    if (bundle.decal) paths.push_back(bundle.decal->path);
    for (fs::path dir = start; !dir.empty(); dir = dir.parent_path()) {
        std::error_code ec;
        if (!paths.empty() && std::all_of(paths.begin(), paths.end(), [&](const std::string& p) {
                return fs::is_regular_file(dir / p, ec);
            }))
            return dir;
        if (dir == dir.parent_path()) break;
    }
    for (fs::path dir = start; !dir.empty(); dir = dir.parent_path()) {
        if (dir.filename() == "Content") return dir;
        if (dir == dir.parent_path()) break;
    }
    return start;
}

}   // namespace

int effectBundleInfo(const fs::path& file, const fs::path& json) {
    shockwave::EffectBundle bundle;
    std::vector<shockwave::Diagnostic> problems;
    const bool read = shockwave::readEffectBundle(file, file.generic_string(), bundle, problems);
    const fs::path root = bundleContentRoot(file, bundle);
    if (read) shockwave::checkEffectBundleFiles(bundle, root, file.generic_string(), problems);
    std::string out = "{\"bundle\": " + quote(file.generic_string()) + ", \"read\": " + (read ? "true" : "false");
    char number[96];
    out += ", \"particles\": [";
    for (size_t i = 0; i < bundle.particles.size(); ++i) {
        std::snprintf(number, sizeof number, "%.6g", double(bundle.particles[i].scale));
        out += std::string(i ? ", " : "") + "{\"path\": " + quote(bundle.particles[i].path) + ", \"scale\": " + number +
               "}";
    }
    out += "], \"light\": ";
    if (bundle.light) {
        const auto& l = *bundle.light;
        std::snprintf(
            number, sizeof number, "[%.6g, %.6g, %.6g]", double(l.color.r), double(l.color.g), double(l.color.b));
        out += "{\"color\": " + std::string(number);
        std::snprintf(
            number, sizeof number, ", \"intensity\": %.6g, \"range\": %.6g, \"time\": %.6g, \"fade\": %.6g}",
            double(l.intensity), double(l.range), double(l.time), double(l.fade));
        out += number;
    } else {
        out += "null";
    }
    out += ", \"sounds\": [";
    for (size_t i = 0; i < bundle.sounds.size(); ++i) out += std::string(i ? ", " : "") + quote(bundle.sounds[i].path);
    out += "], \"decal\": " + (bundle.decal ? quote(bundle.decal->path) : std::string("null"));
    std::snprintf(
        number, sizeof number, ", \"shake\": %s, \"noise\": %s", bundle.shake ? "true" : "false",
        bundle.noise ? "true" : "false");
    out += number;
    out += ",\n \"problems\": [";
    for (size_t i = 0; i < problems.size(); ++i)
        out += std::string(i ? "," : "") + "\n  " + shockwave::diagnosticJson(problems[i]);
    out += problems.empty() ? "]}\n" : "\n ]}\n";

    bool failed = !read || shockwave::hasErrors(problems);
    if (json.empty()) {
        std::printf("%s: %s\n", file.generic_string().c_str(), read ? "read" : "has problems");
        for (const auto& p : bundle.particles)
            std::printf("  particles %s scale %.3g\n", p.path.c_str(), double(p.scale));
        if (bundle.light)
            std::printf(
                "  light intensity %.3g range %.3g for %.3g s, fading %.3g s\n", double(bundle.light->intensity),
                double(bundle.light->range), double(bundle.light->time), double(bundle.light->fade));
        for (const auto& s : bundle.sounds) std::printf("  sound %s\n", s.path.c_str());
        if (bundle.decal) std::printf("  decal %s size %.3g\n", bundle.decal->path.c_str(), double(bundle.decal->size));
        if (bundle.shake)
            std::printf(
                "  shake trauma %.3g radius %.3g\n", double(bundle.shake->trauma), double(bundle.shake->radius));
        if (bundle.noise) std::printf("  noise radius %.3g\n", double(bundle.noise->radius));
        for (const auto& p : problems)
            std::printf("  %s %s\n", shockwave::diagnosticSeverityName(p.severity), p.text().c_str());
        // Each effect's own report, as --effect-info gives it.
        for (const auto& p : bundle.particles) {
            std::error_code ec;
            if (!fs::is_regular_file(root / p.path, ec)) continue;
            if (effectInfo(root / p.path, {}) != 0) failed = true;
        }
    } else {
        std::ofstream stream(json);
        stream << out;
        stream.close();
        if (!stream) throw std::runtime_error("can't write " + json.string());
    }
    return failed ? 1 : 0;
}

int effectBundleSchema(const fs::path& file) {
    const std::string text = shockwave::effectBundleSchemaText();
    if (file == "-") {
        std::fputs(text.c_str(), stdout);
        return 0;
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out || !(out << text)) {
        std::fprintf(stderr, "Player: can't write %s\n", file.string().c_str());
        return 1;
    }
    std::printf("Wrote %s\n", file.string().c_str());
    return 0;
}

void Player::checkParticleEffects(
    shockwave::World& world, const std::string& scene, std::vector<std::string>& problems,
    std::vector<std::string>& checkedEffects) {
    const std::string shownScene = m_project.relative(scene);
    world.each<const shockwave::ParticleEffect>([&](shockwave::Entity e, const shockwave::ParticleEffect& effect) {
        const shockwave::Name* name = world.get<shockwave::Name>(e);
        const std::string where = shownScene + ": entity '" + (name ? name->value : "?") + "': ParticleEffect";
        if (!world.has<shockwave::Transform>(e)) problems.push_back(where + " needs a Transform to be placed");
        if (effect.scale <= 0.0f) problems.push_back(where + " scale must be above 0");
        if (effect.speed < 0.0f) problems.push_back(where + " speed can't be negative");
        // PT6: the budget's fields.
        if (effect.priority < 0 || effect.priority > 2)
            problems.push_back(where + " priority must be 0, 1 or 2 (background, normal, important)");
        if (effect.maxDistance < 0.0f) problems.push_back(where + " max_distance can't be negative (0: never hidden)");
        if (effect.effect.empty()) {
            problems.push_back(where + " has no effect file");
            return;
        }
        checkedEffects.push_back(effect.effect);
        for (const auto& problem : m_effects->validate(effect.effect)) {
            if (problem.warning)
                std::printf("warning %s %s: %s\n", where.c_str(), effect.effect.c_str(), problem.message.c_str());
            else
                problems.push_back(where + " " + effect.effect + ": " + problem.message);
        }
        // PT3: per-particle sorting orders only see-through sprites and models.
        if (effect.sorting == shockwave::ParticleEffect::Sorting::PerParticle &&
            m_effects->info(effect.effect).sortableNodes == 0)
            std::printf(
                "warning %s %s: sorting per_particle has nothing to sort (it orders sprites and models with alpha "
                "or multiply blending); parts is enough\n",
                where.c_str(), effect.effect.c_str());
    });
}

void Player::checkUnusedEffects(const std::vector<std::string>& checkedEffects, std::vector<std::string>& problems) {
    for (const std::string& effect : m_effects->effectFiles()) {
        if (std::find(checkedEffects.begin(), checkedEffects.end(), effect) != checkedEffects.end()) continue;
        const std::string shown = m_project.relative(m_project.assetFolder / effect);
        bool ok = true;
        for (const auto& problem : m_effects->validate(effect)) {
            if (problem.warning) {
                std::printf("warning %s: %s\n", shown.c_str(), problem.message.c_str());
            } else {
                problems.push_back(shown + ": " + problem.message);
                ok = false;
            }
        }
        if (ok) std::printf("ok %s\n", shown.c_str());
    }
}

void Player::checkEffectBundles(std::vector<std::string>& problems) {
    const fs::path content = m_project.assetFolder;
    std::error_code ec;
    if (!fs::is_directory(content, ec)) return;
    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(content, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
        if (it->is_regular_file(ec) && it->path().extension() == ".swfx") files.push_back(it->path());
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files) {
        const std::string shown = m_project.relative(file);
        shockwave::EffectBundle bundle;
        std::vector<shockwave::Diagnostic> found;
        if (shockwave::readEffectBundle(file, shown, bundle, found))
            shockwave::checkEffectBundleFiles(bundle, content, shown, found);
        for (const auto& d : found) problems.push_back(d.text());
        if (found.empty()) std::printf("ok %s\n", shown.c_str());
    }
}

}   // namespace player
