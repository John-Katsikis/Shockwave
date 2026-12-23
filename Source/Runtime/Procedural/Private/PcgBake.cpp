// Putting what a graph made into the scene, and taking it out again.
#include <Procedural/PcgComponents.h>

#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/Foliage.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/Terrain.h>
#include <Procedural/Random.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace shockwave {

namespace {
std::string idOf(const World& world, Entity e) {
    const auto* id = world.get<PersistentIdentity>(e);
    return id ? id->id : std::string();
}

// Destroys generated entities that match and the prefab parts under them. Anything else
// that hangs there was put by hand: it moves up to the nearest entity that stays.
size_t removeGenerated(World& world, const std::function<bool(const PcgGenerated&)>& matches) {
    std::unordered_set<uint32_t> doomed;
    size_t count = 0;
    world.each<const PcgGenerated>([&](Entity e, const PcgGenerated& generated) {
        if (matches(generated) && doomed.insert(e.index).second) ++count;
    });
    if (count == 0) return 0;
    world.each<const PrefabPart>([&](Entity e, const PrefabPart&) {
        const Entity root = prefabRootOf(world, e);
        if (root.valid() && doomed.contains(root.index)) doomed.insert(e.index);
    });
    std::vector<Entity> gone;
    std::vector<std::pair<Entity, Entity>> moved;
    world.forEachEntity([&](Entity e) {
        if (doomed.contains(e.index)) {
            gone.push_back(e);
            return;
        }
        Entity parent = parentOf(world, e);
        if (!parent.valid() || !doomed.contains(parent.index)) return;
        for (int depth = 0; parent.valid() && doomed.contains(parent.index) && depth < kMaxHierarchyDepth; ++depth)
            parent = parentOf(world, parent);
        moved.emplace_back(e, parent);
    });
    for (const auto& [child, parent] : moved) setParent(world, child, parent);
    for (const Entity e : gone) world.destroy(e);
    return count;
}

std::string baseName(const std::string& path) { return std::filesystem::path(path).stem().string(); }

// The same id for the same spawn of the same volume, every time.
std::string derivedId(const std::string& volume, uint32_t seed, uint32_t copy) {
    const uint64_t high = PcgHash().text(volume).number(seed).number(copy).value();
    const uint64_t low = PcgHash().text("low").number(high).text(volume).value();
    char text[37];
    std::snprintf(
        text, sizeof(text), "%08x-%04x-8%03x-%04x-%012llx", static_cast<unsigned>(high >> 32u),
        static_cast<unsigned>((high >> 16u) & 0xffffu), static_cast<unsigned>(high & 0xfffu),
        static_cast<unsigned>(((low >> 48u) & 0x3fffu) | 0x8000u),
        static_cast<unsigned long long>(low & 0xffffffffffffull));   // version 8: made our own way
    return text;
}

bool hashFile(PcgHash& hash, const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    // Text counts the same whichever line endings this machine's checkout has.
    if (const auto ext = file.extension(); ext == ".swpcg" || ext == ".swprefab") std::erase(bytes, '\r');
    hash.text(bytes);
    return true;
}

// Rounded, because a rotation saved as angles comes back a hair different.
void hashRounded(PcgHash& hash, const glm::vec3& v) {
    for (int axis = 0; axis < 3; ++axis)
        hash.number(static_cast<uint64_t>(static_cast<int64_t>(std::llround(double(v[axis]) * 1000.0))));
}
// A graph by what it does: laying it out differently, or commenting it, leaves what's
// baked up to date.
bool hashGraph(PcgHash& hash, const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    PcgDocument document;
    std::string error;
    if (!in || !parsePcg(in, path.string(), document, error)) return false;
    document.description.clear();
    for (PcgDocument::Param& param : document.params) {
        param.comment.clear();
        param.hasRange = false;
    }
    for (auto* ports : {&document.inputs, &document.outputs})
        for (PcgDocument::Port& port : *ports) port.comment.clear();
    for (PcgDocument::Node& node : document.nodes) {
        node.note.clear();
        node.placed = false;
    }
    std::ostringstream text;
    writePcg(text, document);
    hash.text(text.str());
    return true;
}

// The terrain points a volume's box covers, and one more each way, as x0, z0, x1, z1.
glm::ivec4 terrainUnder(const World& world, Entity volume, const PcgTerrain& terrain) {
    const PcgVolume* v = world.get<PcgVolume>(volume);
    const glm::mat4 matrix = worldMatrix(world, volume);
    glm::vec2 low(1e30f), high(-1e30f);
    for (int i = 0; i < 4; ++i) {
        for (const float y : {-v->halfExtents.y, v->halfExtents.y}) {
            const glm::vec3 corner(
                (i & 1) ? v->halfExtents.x : -v->halfExtents.x, y, (i & 2) ? v->halfExtents.z : -v->halfExtents.z);
            const glm::vec3 at = glm::vec3(matrix * glm::vec4(corner, 1.0f)) - terrain.corner;
            low = glm::min(low, glm::vec2(at.x, at.z));
            high = glm::max(high, glm::vec2(at.x, at.z));
        }
    }
    const float size = terrain.data->size();
    if (!(high.x >= 0.0f && high.y >= 0.0f && low.x <= size && low.y <= size)) return {1, 1, 0, 0};
    const auto point = [&](float metres, float more) {
        return static_cast<int>(std::floor(std::clamp(metres, 0.0f, size) / terrain.data->spacing + more));
    };
    const int last = static_cast<int>(terrain.data->samples) - 1;
    return {
        std::max(point(low.x, -1), 0), std::max(point(low.y, -1), 0), std::min(point(high.x, 2), last),
        std::min(point(high.y, 2), last)};
}

void hashTerrain(PcgHash& hash, const World& world, const Assets& assets, Entity volume, bool layers) {
    for (const PcgTerrain& terrain : pcgTerrains(world, assets)) {
        const glm::ivec4 rect = terrainUnder(world, volume, terrain);
        if (rect.x > rect.z || rect.y > rect.w) continue;
        const TerrainData& data = *terrain.data;
        hashRounded(hash, terrain.corner);
        hashRounded(hash, {data.spacing, data.low, data.high});
        for (int axis = 0; axis < 4; ++axis) hash.number(static_cast<uint64_t>(rect[axis]));
        for (const uint16_t height : terrainRegion(data, rect)) {
            const unsigned char bytes[] = {
                static_cast<unsigned char>(height), static_cast<unsigned char>(height >> 8u)};
            hash.bytes(bytes, sizeof(bytes));
        }
        if (!layers || !data.painted()) continue;
        const std::vector<uint8_t> weights = terrainWeightsRegion(data, rect);
        hash.bytes(weights.data(), weights.size());
    }
}

Entity foliageShowing(const World& world, std::string_view asset) {
    Entity found;
    world.forEachEntity([&](Entity e) {
        const Foliage* foliage = world.get<Foliage>(e);
        if (!found.valid() && foliage && foliage->asset == asset) found = e;
    });
    return found;
}

}   // namespace

std::vector<PcgTerrain> pcgTerrains(const World& world, const Assets& assets) {
    std::vector<PcgTerrain> terrains;
    world.forEachEntity([&](Entity e) {
        const Terrain* terrain = world.get<Terrain>(e);
        const auto asset = terrain ? assets.terrain(terrain->asset) : nullptr;
        if (asset && asset->data && !asset->data->heights.empty())
            terrains.push_back({glm::vec3(worldMatrix(world, e)[3]), asset->data});
    });
    return terrains;
}

std::vector<PcgFoliage> pcgFoliages(const World& world, const Assets& assets) {
    std::vector<PcgFoliage> foliages;
    world.forEachEntity([&](Entity e) {
        const Foliage* foliage = world.get<Foliage>(e);
        if (auto data = foliage ? assets.foliage(foliage->asset) : nullptr)
            foliages.push_back({foliage->asset, std::move(data)});
    });
    return foliages;
}

bool pcgOverTerrain(const World& world, const Assets& assets, Entity volume) {
    if (!world.has<PcgVolume>(volume)) return false;
    return std::ranges::any_of(pcgTerrains(world, assets), [&](const PcgTerrain& terrain) {
        const glm::ivec4 rect = terrainUnder(world, volume, terrain);
        return rect.x <= rect.z && rect.y <= rect.w;
    });
}

World pcgSourceWorld(const World& world) {
    World copy = world;
    removeGenerated(copy, [](const PcgGenerated&) { return true; });
    return copy;
}

std::string pcgVolumeHash(const World& world, const Assets& assets, Entity volume, std::string& error) {
    const PcgVolume* v = world.get<PcgVolume>(volume);
    if (!v) {
        error = "it isn't a PcgVolume";
        return {};
    }
    std::vector<std::string> problems;
    const auto program = pcgLibrary().load(v->graph, &problems);
    if (!program) {
        error = problems.empty() ? "'" + v->graph + "' doesn't compile" : problems.front();
        return {};
    }
    std::set<std::string> files{v->graph}, texts;
    files.insert(program->graphs.begin(), program->graphs.end());
    for (const PcgValue& value : program->constants) {
        if (value.type == PcgType::Asset) files.insert(value.text);
        if (value.type == PcgType::String) texts.insert(value.text);
    }
    const auto overrides = parsePcgParams(v->params);
    for (const PcgProgram::Param& param : program->params) {
        PcgValue value = param.value;
        for (const auto& [name, text] : overrides)
            if (name == param.name && !pcgParamValue(param, text, prefabs().contentFolder(), value, error)) {
                error = "param '" + name + "': " + error;
                return {};
            }
        if (value.type == PcgType::Asset && !value.text.empty()) files.insert(value.text);
        if (value.type == PcgType::String) texts.insert(value.text);
    }
    PcgHash hash;
    hash.text("pcg 1");
    for (const std::string& file : files) {
        hash.text(file);
        if (isFoliageFile(file)) {   // baking writes to it, so only where it stands counts
            if (const Entity e = foliageShowing(world, file); e.valid()) {
                const glm::mat4 at = worldMatrix(world, e);
                for (int column = 0; column < 4; ++column) hashRounded(hash, glm::vec3(at[column]));
            }
            continue;
        }
        const auto path = pcgLibrary().file(file);
        if (file.ends_with(".swpcg") ? hashGraph(hash, path) : hashFile(hash, path)) continue;
        error = "can't read " + file;
        return {};
    }
    hash.text(formatPcgParams(overrides)).number(static_cast<uint32_t>(v->seed));
    hashRounded(hash, v->halfExtents);
    const glm::mat4 matrix = worldMatrix(world, volume);
    for (int column = 0; column < 4; ++column) hashRounded(hash, glm::vec3(matrix[column]));
    // The splines it names: reshaping a road makes the forest round it out of date.
    world.forEachEntity([&](Entity e) {
        const Spline* spline = world.get<Spline>(e);
        const Name* name = spline ? world.get<Name>(e) : nullptr;
        if (!name || !texts.contains(name->value)) return;
        hash.text(name->value).text(spline->points).number(spline->closed ? 1 : 0);
        hashRounded(hash, glm::vec3(spline->width));
        const glm::mat4 at = worldMatrix(world, e);
        for (int column = 0; column < 4; ++column) hashRounded(hash, glm::vec3(at[column]));
    });
    PcgTerrainUse terrain = PcgTerrainUse::None;
    for (const PcgProgram::Step& step : program->steps)
        if (step.used) terrain = std::max(terrain, step.node->terrain);
    if (terrain != PcgTerrainUse::None) hashTerrain(hash, world, assets, volume, terrain == PcgTerrainUse::Layers);
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash.value()));
    return text;
}

PcgBakeReport bakePcgVolume(World& world, const Assets& assets, Entity volume, const PcgResult& result) {
    PcgBakeReport report;
    if (!result.ok || !world.has<PcgVolume>(volume)) return report;
    if (idOf(world, volume).empty()) world.add<PersistentIdentity>(volume, {newPersistentId()});
    const std::string id = idOf(world, volume);
    report.removed = clearPcgVolume(world, volume);

    const glm::mat4 toVolume = glm::inverse(worldMatrix(world, volume));
    const SceneLayer* layer = world.get<SceneLayer>(volume);
    const std::optional<SceneLayer> inLayer = layer ? std::optional(*layer) : std::nullopt;
    std::map<std::string, std::shared_ptr<const PrefabAsset>> loaded;
    std::map<std::string, ModelHandle> models;
    std::map<std::string, size_t> counts;
    std::unordered_map<uint32_t, uint32_t> seen;
    for (const PcgSpawn& spawn : result.spawns) {
        const bool prefab = !spawn.prefab.empty();
        const std::string& path = prefab ? spawn.prefab : spawn.model;
        Entity made;
        if (prefab) {
            auto [it, first] = loaded.try_emplace(path);
            if (first) {
                std::string error;
                it->second = prefabs().load(path, &error);
                if (!it->second) report.problems.push_back("can't place " + path + ": " + error);
            }
            if (!it->second) continue;
            // The point says where; the prefab keeps the turn and size it was made with.
            glm::mat4 own(1.0f);
            if (const Transform* t = it->second->world.get<Transform>(it->second->root)) {
                Transform still = *t;
                still.position = glm::vec3(0.0f);
                own = still.matrix();
            }
            const Transform at = Transform::fromMatrix(toVolume * spawn.transform * own);
            made = spawnPrefab(world, it->second, &at, volume);
        } else {
            auto [it, first] = models.try_emplace(path);
            if (first) {
                it->second = assets.findModel(path);
                if (!it->second.valid()) report.problems.push_back("can't place " + path + ": it isn't loaded");
            }
            if (!it->second.valid()) continue;
            made = world.create();
            world.add<Transform>(made, Transform::fromMatrix(toVolume * spawn.transform));
            world.add<Parent>(made, {volume});
            ModelRenderer renderer;
            renderer.model = it->second;
            world.add<ModelRenderer>(made, std::move(renderer));
        }
        const std::string base = baseName(path);
        world.add<Name>(made, {base + " " + std::to_string(++counts[base])});
        world.add<PcgGenerated>(made, {id});
        world.add<PersistentIdentity>(made, {derivedId(id, spawn.seed, seen[spawn.seed]++)});
        if (inLayer)
            for (const Entity e : prefab ? subtree(world, made) : std::vector<Entity>{made})
                world.add<SceneLayer>(e, *inLayer);
        ++report.made;
    }
    // Foliage: what this run made for each asset, and nothing for those it no longer uses.
    std::map<std::string, std::vector<FoliageInstance>> foliage;
    for (const PcgInstances& made : result.instances) {
        const Entity shown = foliageShowing(world, made.foliage);
        if (!shown.valid()) {
            report.problems.push_back("nothing in the scene shows " + made.foliage);
            continue;
        }
        const glm::mat4 toFoliage = glm::inverse(worldMatrix(world, shown));
        std::vector<FoliageInstance>& to = foliage[made.foliage];
        to.reserve(to.size() + made.instances.size());
        for (FoliageInstance instance : made.instances) {
            const glm::mat4 at = toFoliage * foliageMatrix(instance);
            instance.position = glm::vec3(at[3]);
            // Rounded, so machines whose sines differ in the last place write the same file.
            instance.yaw = std::round(std::atan2(-at[0].z, at[0].x) * 1e4f) / 1e4f;
            instance.scale = std::round(glm::length(glm::vec3(at[1])) * 1e4f) / 1e4f;
            to.push_back(instance);
        }
        report.instances += made.instances.size();
    }
    for (const std::string& asset : assets.foliages()) foliage.try_emplace(asset);
    for (auto& [asset, instances] : foliage) {
        const auto before = assets.foliage(asset);
        if (!before) {
            if (!instances.empty()) report.problems.push_back("can't add to " + asset + ": it isn't loaded");
            continue;
        }
        if (instances.empty() && generatedFoliageCount(*before, id) == 0) continue;
        auto after = std::make_shared<FoliageData>(*before);
        if (setGeneratedFoliage(*after, id, std::move(instances))) report.foliage.push_back({asset, std::move(after)});
    }
    std::string error;
    world.get<PcgVolume>(volume)->bakedHash = pcgVolumeHash(world, assets, volume, error);
    if (!error.empty()) report.problems.push_back(error);
    return report;
}

size_t clearPcgVolume(World& world, Entity volume) {
    const std::string id = idOf(world, volume);
    if (PcgVolume* v = world.get<PcgVolume>(volume)) v->bakedHash.clear();
    if (id.empty()) return 0;
    return removeGenerated(world, [&](const PcgGenerated& generated) { return generated.volume == id; });
}

std::vector<PcgFoliageChange> clearPcgFoliage(const Assets& assets, std::string_view volume) {
    std::vector<PcgFoliageChange> changes;
    for (const std::string& asset : assets.foliages()) {
        const auto before = assets.foliage(asset);
        if (!before || before->generated.empty()) continue;
        auto after = std::make_shared<FoliageData>(*before);
        if (setGeneratedFoliage(*after, volume, {})) changes.push_back({asset, std::move(after)});
    }
    return changes;
}

size_t pcgFoliageCount(const Assets& assets, std::string_view volume) {
    size_t count = 0;
    if (volume.empty()) return 0;
    for (const std::string& asset : assets.foliages())
        if (const auto data = assets.foliage(asset)) count += generatedFoliageCount(*data, volume);
    return count;
}

bool applyPcgFlatten(TerrainData& terrain, const glm::vec3& corner, const PcgFlatten& flatten, glm::ivec4& rect) {
    rect = {1, 1, 0, 0};
    if (!flatten.spline || terrain.heights.empty()) return false;
    const SplineCurve& curve = flatten.spline->curve;
    const float half = flatten.width * 0.5f, reach = half + flatten.falloff;
    glm::vec2 low(1e30f), high(-1e30f);
    for (const auto& sample : curve.sampleByDistance(std::max(terrain.spacing, 0.25f), true)) {
        low = glm::min(low, glm::vec2(sample.position.x - corner.x, sample.position.z - corner.z));
        high = glm::max(high, glm::vec2(sample.position.x - corner.x, sample.position.z - corner.z));
    }
    const float margin = reach + terrain.spacing, size = terrain.size();
    low -= margin;
    high += margin;
    if (!(high.x >= 0.0f && high.y >= 0.0f && low.x <= size && low.y <= size)) return false;
    const auto from = [&](float metres) {
        return static_cast<int>(std::ceil(std::max(metres, 0.0f) / terrain.spacing));
    };
    const auto to = [&](float metres) {
        return static_cast<int>(std::floor(std::min(metres, size) / terrain.spacing));
    };
    for (int z = from(low.y); z <= to(high.y); ++z)
        for (int x = from(low.x); x <= to(high.x); ++x) {
            const glm::vec3 at = corner + glm::vec3(float(x) * terrain.spacing, 0.0f, float(z) * terrain.spacing);
            float t = 0.0f, distance = 0.0f;
            const glm::vec3 nearest = curve.closestPoint(at, t, distance, true);
            if (distance > reach || (distance >= reach && flatten.falloff > 0.0f)) continue;
            const float out = distance <= half ? 0.0f : (distance - half) / flatten.falloff;
            const float keep = out * out * (3.0f - 2.0f * out);
            uint16_t& height = terrain.heights[size_t(z) * terrain.samples + size_t(x)];
            const uint16_t now = terrain.value(glm::mix(nearest.y - corner.y, terrain.metres(height), keep));
            if (now == height) continue;
            height = now;
            rect = unionRect(rect, {x, z, x, z});
        }
    return rect.x <= rect.z;
}

bool pcgFlattens(const PcgProgram& program) {
    return std::ranges::any_of(program.steps, [](const PcgProgram::Step& step) {
        return step.used && step.node->id == "Terrain.FlattenAlong";
    });
}

std::vector<Entity> pcgOrphans(const World& world) {
    std::unordered_set<std::string> volumes;
    std::vector<Entity> orphans;
    world.forEachEntity([&](Entity e) {
        if (world.has<PcgVolume>(e)) volumes.insert(idOf(world, e));
    });
    world.forEachEntity([&](Entity e) {
        const auto* generated = world.get<PcgGenerated>(e);
        if (generated && (generated->volume.empty() || !volumes.contains(generated->volume))) orphans.push_back(e);
    });
    return orphans;
}

size_t removePcgOrphans(World& world) {
    std::set<std::string> volumes;
    for (const Entity e : pcgOrphans(world)) volumes.insert(world.get<PcgGenerated>(e)->volume);
    return removeGenerated(world, [&](const PcgGenerated& generated) { return volumes.contains(generated.volume); });
}

size_t relinkPcgGenerated(World& world, const std::vector<Entity>& entities) {
    std::unordered_set<uint32_t> copied;
    for (const Entity e : entities) copied.insert(e.index);
    size_t changed = 0;
    for (const Entity e : entities) {
        PcgGenerated* generated = world.get<PcgGenerated>(e);
        if (!generated) continue;
        Entity above = parentOf(world, e);
        for (int depth = 0; above.valid() && !world.has<PcgVolume>(above) && depth < kMaxHierarchyDepth; ++depth)
            above = parentOf(world, above);
        if (above.valid() && copied.contains(above.index))
            generated->volume = idOf(world, above);
        else   // a copy of one generated thing: the user's own now
            world.remove<PcgGenerated>(e);
        ++changed;
    }
    return changed;
}

}   // namespace shockwave
