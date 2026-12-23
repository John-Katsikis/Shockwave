#include "PcgSceneHash.h"

#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Prefab.h>
#include <Renderer/Mesh.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>

namespace shockwave::pcg {

namespace {
constexpr float kEverywhere = std::numeric_limits<float>::max();
}

void hashRounded(PcgHash& hash, const glm::vec3& v) {
    for (int axis = 0; axis < 3; ++axis)
        hash.number(static_cast<uint64_t>(static_cast<int64_t>(std::llround(double(v[axis]) * 1000.0))));
}

void hashMatrix(PcgHash& hash, const glm::mat4& matrix) {
    for (int column = 0; column < 4; ++column) hashRounded(hash, glm::vec3(matrix[column]));
}

glm::ivec4 terrainRect(const PcgTerrain& terrain, const glm::vec4& world) {
    const float size = terrain.data->size();
    const glm::vec4 at = world - glm::vec4(terrain.corner.x, terrain.corner.z, terrain.corner.x, terrain.corner.z);
    if (!(at.z >= 0.0f && at.w >= 0.0f && at.x <= size && at.y <= size)) return {1, 1, 0, 0};
    const auto point = [&](float metres, float more) {
        return static_cast<int>(std::floor(std::clamp(metres, 0.0f, size) / terrain.data->spacing + more));
    };
    const int last = static_cast<int>(terrain.data->samples) - 1;
    return {
        std::max(point(at.x, -1), 0), std::max(point(at.y, -1), 0), std::min(point(at.z, 2), last),
        std::min(point(at.w, 2), last)};
}

void hashTerrain(PcgHash& hash, const PcgTerrain& terrain, const glm::ivec4& rect, bool layers) {
    if (rect.x > rect.z || rect.y > rect.w) return;
    const TerrainData& data = *terrain.data;
    hashRounded(hash, terrain.corner);
    hashRounded(hash, {data.spacing, data.low, data.high});
    for (int axis = 0; axis < 4; ++axis) hash.number(static_cast<uint64_t>(rect[axis]));
    for (const uint16_t height : terrainRegion(data, rect)) {
        const unsigned char bytes[] = {static_cast<unsigned char>(height), static_cast<unsigned char>(height >> 8u)};
        hash.bytes(bytes, sizeof(bytes));
    }
    if (!layers || !data.painted()) return;
    const std::vector<uint8_t> weights = terrainWeightsRegion(data, rect);
    hash.bytes(weights.data(), weights.size());
}

SceneHash::SceneHash(const PcgContext& context, const PcgProgram& program) : m_terrains(context.terrains) {
    for (const PcgProgram::Step& step : program.steps)
        if (step.used) m_use = std::max(m_use, step.node->terrain);
    // Only rays see anything but terrain, and they come with ProjectToGround's kind of node.
    if (!context.world || !context.raycast) return;
    const World& world = *context.world;
    std::map<std::string, uint64_t> files;   // models, by size and time: reading them all is slow
    const auto fileHash = [&](const std::string& path) {
        const auto [it, first] = files.try_emplace(path, 0);
        if (first) {
            std::error_code ec;
            const auto file = context.content / path;
            PcgHash hash;
            hash.text(path).number(std::filesystem::file_size(file, ec));
            hash.number(static_cast<uint64_t>(std::filesystem::last_write_time(file, ec).time_since_epoch().count()));
            it->second = hash.value();
        }
        return it->second;
    };
    world.forEachEntity([&](Entity e) {
        const Collider* collider = world.get<Collider>(e);
        const CharacterController* character = world.get<CharacterController>(e);
        if (!collider && !character) return;
        if (collider && collider->shape == Collider::Shape::Terrain) return;   // its heights are looked at instead
        const glm::mat4 matrix = worldMatrix(world, e);
        PcgHash hash;
        hashMatrix(hash, matrix);
        glm::vec3 low(0.0f), high(0.0f);
        bool known = true;
        if (collider) {
            hash.number(static_cast<uint64_t>(collider->shape)).number(collider->enabled ? 1 : 0);
            hashRounded(hash, collider->halfExtents);
            hashRounded(hash, {collider->radius, collider->halfHeight, 0.0f});
            hashRounded(hash, collider->offset);
            glm::vec3 half = collider->halfExtents;
            if (collider->shape == Collider::Shape::Sphere) half = glm::vec3(collider->radius);
            if (collider->shape == Collider::Shape::Capsule)
                half = {collider->radius, collider->radius + collider->halfHeight, collider->radius};
            low = collider->offset - half;
            high = collider->offset + half;
            if (collider->shape == Collider::Shape::ConvexModel || collider->shape == Collider::Shape::TriangleModel) {
                const auto* renderer = world.get<ModelRenderer>(e);
                const auto model = renderer && context.assets ? context.assets->model(renderer->model) : nullptr;
                known = model != nullptr;
                if (model) {
                    low = collider->offset + model->data.bounds.min;
                    high = collider->offset + model->data.bounds.max;
                    hash.number(fileHash(context.assets->modelName(renderer->model)));
                }
            }
        }
        if (character) {
            const glm::vec3 half(
                character->radius, character->radius * 2.0f + character->halfHeight * 2.0f, character->radius);
            hashRounded(hash, half);
            low = glm::min(low, -half);
            high = glm::max(high, half);
        }
        if (const RigidBody* body = world.get<RigidBody>(e))
            hash.number(static_cast<uint64_t>(body->motion))
                .number(body->enabled ? 1 : 0)
                .number(body->sensor ? 1 : 0)
                .number(static_cast<uint32_t>(body->collisionMask))
                .number(static_cast<uint32_t>(body->collisionLayer));
        // Filter.Tag asks for the names from here up.
        Entity at = e;
        for (int depth = 0; at.valid() && depth < kMaxHierarchyDepth; ++depth, at = parentOf(world, at)) {
            const Name* name = world.get<Name>(at);
            hash.text(name ? name->value : std::string());
        }
        glm::vec4 rect(-kEverywhere, -kEverywhere, kEverywhere, kEverywhere);
        if (known) {
            rect = {kEverywhere, kEverywhere, -kEverywhere, -kEverywhere};
            for (int i = 0; i < 8; ++i) {
                const glm::vec3 corner(
                    matrix *
                    glm::vec4((i & 1) ? high.x : low.x, (i & 2) ? high.y : low.y, (i & 4) ? high.z : low.z, 1.0f));
                constexpr float kSkin = 0.1f;   // shapes are rounded a little
                rect = {
                    std::min(rect.x, corner.x - kSkin), std::min(rect.y, corner.z - kSkin),
                    std::max(rect.z, corner.x + kSkin), std::max(rect.w, corner.z + kSkin)};
            }
        }
        m_things.push_back({rect, hash.value()});
    });
}

uint64_t SceneHash::in(const glm::vec4& rect) const {
    if (rect.x > rect.z || rect.y > rect.w) return 0;
    // Added up, so the order of the entities doesn't matter.
    uint64_t things = 0;
    for (const Thing& thing : m_things)
        if (thing.rect.x <= rect.z && thing.rect.z >= rect.x && thing.rect.y <= rect.w && thing.rect.w >= rect.y)
            things += PcgHash().number(thing.hash).value();
    PcgHash hash;
    hash.number(things);
    if (m_use != PcgTerrainUse::None)
        for (const PcgTerrain& terrain : m_terrains)
            hashTerrain(hash, terrain, terrainRect(terrain, rect), m_use == PcgTerrainUse::Layers);
    return std::max<uint64_t>(hash.value(), 1);
}

}   // namespace shockwave::pcg
