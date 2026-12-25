// The built-in nodes, by category (docs/PcgNodes.md).
#include "PcgSpace.h"

#include <Assets/Assets.h>
#include <Assets/Model.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Procedural/PcgCells.h>
#include <Procedural/PcgExecute.h>
#include <Procedural/PcgNodes.h>
#include <Procedural/Random.h>
#include <Renderer/Mesh.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <utility>

namespace shockwave {

namespace {

constexpr glm::vec3 kUp{0.0f, 1.0f, 0.0f};
// Where ProjectToGround keeps what it hit: the entity's index. Whole numbers up to 2^24
// are exact in a float.
constexpr const char* kGroundAttribute = "ground_entity";
// The distance written when there's nothing to measure to: attributes stay finite.
constexpr float kFar = 1e6f;

// ---- Helpers -----------------------------------------------------------------------------------

PcgPinDesc in(std::string name, PcgType type, std::string defaultValue = {}) {
    PcgPinDesc pin;
    pin.name = std::move(name);
    pin.type = type;
    pin.defaultValue = std::move(defaultValue);
    return pin;
}
PcgPinDesc needs(std::string name, PcgType type) {
    PcgPinDesc pin = in(std::move(name), type);
    pin.required = true;
    return pin;
}
PcgPinDesc range(std::string name, PcgType type, std::string defaultValue) {
    PcgPinDesc pin = in(std::move(name), type, std::move(defaultValue));
    pin.range = true;
    return pin;
}
PcgPinDesc choice(std::string name, std::vector<std::string> options) {
    PcgPinDesc pin = in(std::move(name), PcgType::String, "\"" + options.front() + "\"");
    pin.options = std::move(options);
    return pin;
}
PcgPinDesc asset(std::string name, AssetKind kind, bool required) {
    PcgPinDesc pin = in(std::move(name), PcgType::Asset);
    pin.asset = kind;
    pin.required = required;
    return pin;
}
// Functions, not constants: a game can register a node, and so these, before this file's constants exist.
PcgPinDesc pointsIn() { return needs("points", PcgType::Points); }
PcgPinDesc pointsOut() { return in("points", PcgType::Points); }

// The input's points, to change in place.
PcgPointSet& copyPoints(PcgCall& call) {
    PcgPointSet& out = call.output();
    out = call.points(0);
    return out;
}

// Keeps the points keep(index) says to. When that's all of them the set itself goes on.
template <class Keep>
bool filter(PcgCall& call, Keep&& keep, size_t output = 0) {
    const PcgPointSet& from = call.points(0);
    std::vector<uint32_t> kept;
    kept.reserve(from.size());
    for (uint32_t i = 0; i < from.size(); ++i)
        if (keep(i)) kept.push_back(i);
    if (kept.size() == from.size() && call.inputs[0]->points)
        call.outputs[output] = *call.inputs[0];
    else
        call.output(output) = from.pick(kept);
    return true;
}

// The least turn that takes one unit direction to another.
glm::quat arc(const glm::vec3& from, const glm::vec3& to) {
    const float d = glm::dot(from, to);
    if (d < -0.99999f) {
        const glm::vec3 side = std::abs(from.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1);
        const glm::vec3 axis = glm::normalize(glm::cross(from, side));
        return {0.0f, axis.x, axis.y, axis.z};
    }
    const glm::vec3 c = glm::cross(from, to);
    return glm::normalize(glm::quat(1.0f + d, c.x, c.y, c.z));
}

std::string entityName(const World& world, Entity e) {
    const Name* name = world.get<Name>(e);
    return name ? name->value : std::string();
}

const float* needAttribute(PcgCall& call, const std::string& name) {
    const float* values = call.points(0).attribute(name);
    if (!values) call.fail("the points have no attribute '" + name + "'");
    return values;
}

const std::string kTooManyAttributes =
    "points can have at most " + std::to_string(PcgPointSet::kMaxAttributes) + " attributes";

float* makeAttribute(PcgCall& call, PcgPointSet& set, const std::string& name) {
    if (name.empty()) {
        call.fail("the attribute has no name");
        return nullptr;
    }
    float* values = set.addAttribute(name, 0.0f);
    if (!values) call.fail(kTooManyAttributes);
    return values;
}

// ---- Source -----------------------------------------------------------------------------------

bool sourceVolume(PcgCall& call) {
    const Transform t = Transform::fromMatrix(call.context.volumeTransform);
    PcgPoint point;
    point.position = t.position;
    point.rotation = t.rotation;
    point.boundsMax = glm::abs(call.context.volumeHalfExtents * t.scale);
    point.boundsMin = -point.boundsMax;
    point.seed = call.pointSeed(point.position);
    call.output().points.push_back(point);
    return true;
}

bool sourceEntities(PcgCall& call) {
    const std::string& tag = call.text(0);
    if (tag.empty()) return call.fail("tag is empty: it's what the entities' names start with");
    if (!call.context.world) return call.fail("there's no scene to look in");
    const World& world = *call.context.world;
    PcgPointSet& out = call.output();
    std::map<std::pair<bool, uint32_t>, Bounds> known;
    world.forEachEntity([&](Entity e) {
        const Name* name = world.get<Name>(e);
        if (!name || !name->value.starts_with(tag) || e == call.context.volume || !world.has<Transform>(e)) return;
        const Transform t = Transform::fromMatrix(worldMatrix(world, e));
        PcgPoint point;
        point.position = t.position;
        point.rotation = t.rotation;
        point.scale = t.scale;
        point.seed = call.pointSeed(point.position);
        const Assets* assets = call.context.assets;
        if (const auto* model = world.get<ModelRenderer>(e); model && assets) {
            if (const auto loaded = assets->model(model->model)) {
                point.boundsMin = loaded->data.bounds.min;
                point.boundsMax = loaded->data.bounds.max;
            }
        } else if (const auto* mesh = world.get<MeshRenderer>(e); mesh && assets) {
            if (const auto data = assets->meshData(mesh->mesh)) {
                const Bounds bounds = computeBounds(*data);
                point.boundsMin = bounds.min;
                point.boundsMax = bounds.max;
            }
        }
        out.points.push_back(point);
    });
    return true;
}

// What stands on terrain: where it is, with up out of the ground.
bool onTerrain(const PcgContext& context, PcgPoint& point, bool align) {
    float height = 0.0f;
    glm::vec3 normal(kUp);
    if (!context.terrainHeight(point.position.x, point.position.z, height, normal)) return false;
    point.position.y = height;
    if (align) point.rotation = glm::normalize(arc(point.up(), normal) * point.rotation);
    return true;
}
constexpr const char* kNoTerrain = "the scene has no terrain, or its asset isn't loaded";

// Points on one mesh's triangles: each gets its share by area, rounded by chance.
bool scatterOnMesh(
    PcgCall& call, const MeshData& mesh, const glm::mat4& matrix, float perM2, Pcg32& random, PcgPointSet& out) {
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        glm::vec3 corner[3];
        for (size_t c = 0; c < 3; ++c)
            corner[c] = glm::vec3(matrix * glm::vec4(mesh.vertices[mesh.indices[i + c]].position, 1.0f));
        const glm::vec3 cross = glm::cross(corner[1] - corner[0], corner[2] - corner[0]);
        const float twice = glm::length(cross);
        if (!(twice > 1e-12f)) continue;
        const float share = twice * 0.5f * perM2 + random.unit();
        if (double(share) + double(out.size()) > double(PcgPointSet::kMaxPoints))
            return call.fail("per_m2 makes too many points on a surface this large");
        const glm::quat rotation = arc(kUp, cross / twice);
        for (int n = static_cast<int>(share); n > 0; --n) {
            float u = random.unit(), v = random.unit();
            if (u + v > 1.0f) {
                u = 1.0f - u;
                v = 1.0f - v;
            }
            PcgPoint point;
            point.position = corner[0] + (corner[1] - corner[0]) * u + (corner[2] - corner[0]) * v;
            point.rotation = rotation;
            point.seed = call.pointSeed(point.position);
            out.points.push_back(point);
        }
    }
    return true;
}

// The first entity with this name.
Entity entityCalled(const World& world, const std::string& name) {
    Entity found;
    world.forEachEntity([&](Entity e) {
        if (!found.valid() && entityName(world, e) == name) found = e;
    });
    return found;
}

bool sourceSpline(PcgCall& call) {
    const std::string& name = call.text(0);
    if (!call.context.world) return call.fail("there's no scene to look in");
    const World& world = *call.context.world;
    const Entity found = entityCalled(world, name);
    if (!found.valid()) return call.fail("there's no entity called '" + name + "'");
    std::string why;
    auto curve = splineCurve(world, found, &why);
    if (!curve) return call.fail("'" + name + "': " + why);
    call.outputSpline(0, {std::move(*curve), std::max(world.get<Spline>(found)->width, 0.0f)});
    return true;
}

bool sourceMeshSurface(PcgCall& call) {
    const std::string& name = call.text(0);
    const float perM2 = call.number(1);
    if (perM2 < 0.0f) return call.fail("per_m2 can't be negative");
    if (!call.context.world || !call.context.assets) return call.fail("there's no scene to look in");
    const World& world = *call.context.world;
    const Entity found = entityCalled(world, name);
    if (!found.valid()) return call.fail("there's no entity called '" + name + "'");
    const glm::mat4 matrix = worldMatrix(world, found);
    Pcg32 random(call.nodeSeed);
    PcgPointSet& out = call.output();
    if (const auto* renderer = world.get<ModelRenderer>(found)) {
        const auto model = call.context.assets->model(renderer->model);
        if (!model) return call.fail("'" + name + "' has no model loaded");
        for (const ModelNode& node : model->data.nodes)
            for (const uint32_t m : node.meshes) {
                const ModelMesh& mesh = model->data.meshes[m];
                if (!scatterOnMesh(call, mesh.data, mesh.skinned() ? matrix : matrix * node.world, perM2, random, out))
                    return false;
            }
        return true;
    }
    const auto* renderer = world.get<MeshRenderer>(found);
    const auto mesh = renderer ? call.context.assets->meshData(renderer->mesh) : nullptr;
    if (!mesh) return call.fail("'" + name + "' has no mesh");
    return scatterOnMesh(call, *mesh, matrix, perM2, random, out);
}

// ---- Sample -----------------------------------------------------------------------------------

// The cell to make points for, when the others make theirs from the same input.
const PcgCell* partOf(const PcgCall& call) { return call.cell && call.cell->part ? call.cell : nullptr; }

// The inside of a point's bounds to sample: positions are metres from the middle, turned
// as the point is.

struct SampleBox {
    glm::vec3 centre, size;
    glm::mat3 turn;
    const PcgPoint& source;

    explicit SampleBox(const PcgPoint& p) : turn(glm::mat3_cast(p.rotation)), source(p) {
        centre = p.position + turn * ((p.boundsMin + p.boundsMax) * 0.5f * p.scale);
        size = glm::abs((p.boundsMax - p.boundsMin) * p.scale);
    }
    // Where a cell is among those positions, seen from above, whatever its height.
    void bounds(const PcgCell& cell, glm::vec3& low, glm::vec3& high) const {
        const glm::vec4 rect = cell.grid.rect(cell.index);
        const glm::mat4 toWorld = glm::inverse(cell.grid.toVolume);
        low = glm::vec3(std::numeric_limits<float>::max());
        high = -low;
        const float tall = glm::length(size) + glm::length(centre - glm::vec3(toWorld[3]));
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 corner((i & 1) ? rect.z : rect.x, (i & 4) ? tall : -tall, (i & 2) ? rect.w : rect.y);
            const glm::vec3 at = glm::transpose(turn) * (glm::vec3(toWorld * glm::vec4(corner, 1.0f)) - centre);
            low = glm::min(low, at);
            high = glm::max(high, at);
        }
    }
    // A point here, unless it lies in another cell than the one call is to fill.
    void add(const PcgCall& call, PcgPointSet& out, const glm::vec3& local) const {
        PcgPoint point;
        point.position = centre + turn * local;
        if (const PcgCell* cell = partOf(call); cell && !cell->has(point.position)) return;
        point.rotation = source.rotation;
        point.density = source.density;
        point.seed = call.pointSeed(point.position);
        out.points.push_back(point);
    }
};

bool tooMany(PcgCall& call, double more, size_t have) {
    if (more + double(have) <= double(PcgPointSet::kMaxPoints)) return false;
    call.fail("this makes more than " + std::to_string(PcgPointSet::kMaxPoints) + " points; use a wider spacing");
    return true;
}

// Adds rows of points in p's bounds; one, in the middle, along an axis with no step.
bool gridIn(PcgCall& call, const PcgPoint& p, const glm::vec3& step, PcgPointSet& out) {
    const SampleBox box(p);
    double cells[3], first[3] = {}, last[3];   // of all the box's rows, those to make
    for (int axis = 0; axis < 3; ++axis) {
        cells[axis] = step[axis] > 0.0f ? std::max(1.0, std::floor(double(box.size[axis] / step[axis]) + 1e-4)) : 1.0;
        last[axis] = cells[axis];
    }
    if (const PcgCell* cell = partOf(call)) {
        glm::vec3 low, high;
        box.bounds(*cell, low, high);
        for (const int axis : {0, 2}) {
            if (!(step[axis] > 0.0f)) continue;
            const double middle = (cells[axis] - 1.0) * 0.5;
            first[axis] = std::clamp(std::floor(double(low[axis] / step[axis]) + middle), 0.0, cells[axis]);
            last[axis] = std::clamp(std::ceil(double(high[axis] / step[axis]) + middle) + 1.0, 0.0, cells[axis]);
        }
    }
    double count = 1.0;
    for (int axis = 0; axis < 3; ++axis) count *= std::max(last[axis] - first[axis], 0.0);
    if (tooMany(call, count, out.size())) return false;
    out.points.reserve(out.size() + size_t(count));
    auto at = [&](int axis, int i) {
        return (static_cast<float>(i) - (float(cells[axis]) - 1.0f) * 0.5f) * step[axis];
    };
    for (int y = 0; y < int(cells[1]); ++y)
        for (int z = int(first[2]); z < int(last[2]); ++z)
            for (int x = int(first[0]); x < int(last[0]); ++x) box.add(call, out, {at(0, x), at(1, y), at(2, z)});
    return true;
}

bool sampleGrid(PcgCall& call) {
    const float spacing = call.number(1), rise = call.number(2);
    if (!(spacing > 0.0f)) return call.fail("spacing has to be more than 0");
    if (rise < 0.0f) return call.fail("height_spacing can't be negative");
    PcgPointSet& out = call.output();
    for (const PcgPoint& p : call.points(0).points)
        if (!gridIn(call, p, {spacing, rise, spacing}, out)) return false;
    return true;
}

bool sampleRandom(PcgCall& call) {
    if (!call.has(1) && !call.has(2)) return call.fail("give it a count or a per_m2");
    const bool anyHeight = call.boolean(3);
    PcgPointSet& out = call.output();
    for (const PcgPoint& p : call.points(0).points) {
        const SampleBox box(p);
        Pcg32 random(call.choice(p));
        const float chance = random.unit();
        const double count =
            call.has(1) ? double(call.integer(1))
                        : std::floor(double(box.size.x) * double(box.size.z) * double(call.number(2)) + double(chance));
        if (count < 0.0) return call.fail("the number of points can't be negative");
        if (tooMany(call, count, out.size())) return false;
        out.points.reserve(out.size() + size_t(count));
        for (size_t i = 0; i < size_t(count); ++i) {
            glm::vec3 local = random.inBox(box.size * -0.5f, box.size * 0.5f);
            if (!anyHeight) local.y = 0.0f;
            box.add(call, out, local);
        }
    }
    return true;
}

// Bridson's algorithm (Fast Poisson Disk Sampling in Arbitrary Dimensions, 2007), 30 tries
// a point, over a rectangle from 0 0 to size. Keeps clear of taken, too: points around it.
void poissonFill(
    Pcg32& random, const glm::vec2& size, float spacing, std::vector<glm::vec2>& made,
    const std::vector<glm::vec2>& taken = {}) {
    constexpr int kTries = 30, kFirstTries = 200;
    const float cell = spacing / std::sqrt(2.0f);   // at most one point fits in a cell
    const int w = int(size.x / cell) + 1, d = int(size.y / cell) + 1;
    std::vector<uint32_t> grid(size_t(w) * size_t(d), UINT32_MAX), active;
    std::vector<std::vector<uint32_t>> rows(taken.empty() ? 0 : size_t(d));   // of taken, that reach into each row
    for (uint32_t i = 0; i < taken.size(); ++i) {
        const int from = std::max(int(std::floor((taken[i].y - spacing) / cell)), 0);
        const int to = std::min(int(std::floor((taken[i].y + spacing) / cell)), d - 1);
        for (int row = from; row <= to; ++row) rows[size_t(row)].push_back(i);
    }
    made.clear();
    auto cellOf = [&](const glm::vec2& at) {
        return glm::ivec2(std::min(int(at.x / cell), w - 1), std::min(int(at.y / cell), d - 1));
    };
    auto add = [&](const glm::vec2& at) {
        const glm::ivec2 c = cellOf(at);
        grid[size_t(c.y) * size_t(w) + size_t(c.x)] = uint32_t(made.size());
        active.push_back(uint32_t(made.size()));
        made.push_back(at);
    };
    auto near = [&](const glm::vec2& a, const glm::vec2& b) {
        const glm::vec2 between = a - b;
        return glm::dot(between, between) < spacing * spacing;
    };
    auto free = [&](const glm::vec2& at) {
        const glm::ivec2 c = cellOf(at);
        for (int y = std::max(c.y - 2, 0); y <= std::min(c.y + 2, d - 1); ++y)
            for (int x = std::max(c.x - 2, 0); x <= std::min(c.x + 2, w - 1); ++x) {
                const uint32_t other = grid[size_t(y) * size_t(w) + size_t(x)];
                if (other != UINT32_MAX && near(at, made[other])) return false;
            }
        return rows.empty() ||
               std::ranges::none_of(rows[size_t(c.y)], [&](uint32_t other) { return near(at, taken[other]); });
    };
    for (int i = 0; i < kFirstTries && active.empty(); ++i) {
        const float firstX = random.range(0.0f, size.x);
        const glm::vec2 first(firstX, random.range(0.0f, size.y));
        if (free(first)) add(first);
    }
    while (!active.empty()) {
        const size_t pick = random.next() % active.size();
        const glm::vec2 from = made[active[pick]];
        bool placed = false;
        for (int i = 0; i < kTries && !placed; ++i) {
            // Between one and two spacings away, by trying a square: no sin or cos,
            // whose last digits differ between machines.
            glm::vec2 away;
            float far;
            do {
                away.x = random.range(-2.0f, 2.0f);
                away.y = random.range(-2.0f, 2.0f);
                far = glm::dot(away, away);
            } while (far < 1.0f || far > 4.0f);
            const glm::vec2 at = from + away * spacing;
            if (at.x < 0.0f || at.y < 0.0f || at.x > size.x || at.y > size.y || !free(at)) continue;
            add(at);
            placed = true;
        }
        if (placed) continue;
        active[pick] = active.back();
        active.pop_back();
    }
}
// The most points poissonFill could make is about this.
double poissonMost(const glm::vec2& size, float spacing) {
    const float cell = spacing / std::sqrt(2.0f);
    return (std::floor(double(size.x / cell)) + 1.0) * (std::floor(double(size.y / cell)) + 1.0) * 0.5;
}

// The volume's own box, as Source.Volume gives it, or one as large: a cell's part of it is a
// rectangle to fill by itself. Smaller ones are filled whole by every cell they touch.
bool fillsCells(const PcgCell& cell, const SampleBox& box) {
    if (box.size.x <= cell.grid.side.x && box.size.z <= cell.grid.side.y) return false;
    const glm::mat3 turn = glm::mat3(cell.grid.toVolume) * box.turn;
    return turn[0].x > 0.99999f && turn[2].z > 0.99999f;
}

// On each box's level middle.
bool samplePoisson(PcgCall& call) {
    const float spacing = call.number(1);
    if (!(spacing > 0.0f)) return call.fail("spacing has to be more than 0");
    const PcgCell* cell = partOf(call);
    if (cell && spacing > cell->grid.seam())
        return call.fail("in a volume with cells, spacing can't be more than a quarter of one: use a larger cell_size");
    PcgPointSet& out = call.output();
    std::vector<glm::vec2> made;
    for (const PcgPoint& p : call.points(0).points) {
        const SampleBox box(p);
        const glm::vec2 size(box.size.x, box.size.z);
        if (cell && fillsCells(*cell, box)) {
            const glm::vec3 middle(cell->grid.toVolume * glm::vec4(box.centre, 1.0f));
            const glm::vec4 rect = cell->grid.rect(cell->index) - glm::vec4(middle.x, middle.z, middle.x, middle.z);
            const glm::vec2 from = glm::max(glm::vec2(rect.x, rect.y), size * -0.5f);
            const glm::vec2 part = glm::min(glm::vec2(rect.z, rect.w), size * 0.5f) - from;
            if (!(part.x > 0.0f && part.y > 0.0f)) continue;
            if (tooMany(call, poissonMost(part, spacing), out.size())) return false;
            std::vector<glm::vec2> taken;
            for (const PcgPoint& other : cell->neighbours->points) {
                const glm::vec3 local = glm::transpose(box.turn) * (other.position - box.centre);
                const glm::vec2 at = glm::vec2(local.x, local.z) - from;
                if (at.x > -spacing && at.y > -spacing && at.x < part.x + spacing && at.y < part.y + spacing)
                    taken.push_back(at);
            }
            Pcg32 random(PcgHash().number(call.choice(p)).number(uint64_t(cell->index)).value());
            poissonFill(random, part, spacing, made, taken);
            for (const glm::vec2& at : made) box.add(call, out, {from.x + at.x, 0.0f, from.y + at.y});
            continue;
        }
        if (tooMany(call, poissonMost(size, spacing), out.size())) return false;
        Pcg32 random(call.choice(p));
        poissonFill(random, size, spacing, made);
        out.points.reserve(out.size() + made.size());
        for (const glm::vec2& at : made) box.add(call, out, {at.x - size.x * 0.5f, 0.0f, at.y - size.y * 0.5f});
    }
    return true;
}

bool sampleAlongSpline(PcgCall& call) {
    const PcgSpline& spline = *call.spline(0);
    const float spacing = call.number(1), sideways = call.number(2);
    if (!(spacing > 0.0f)) return call.fail("spacing has to be more than 0");
    if (tooMany(call, spline.curve.sampleCount(spacing), 0)) return false;
    PcgPointSet& out = call.output();
    for (const auto& sample : spline.curve.sampleByDistance(spacing, call.boolean(3))) {
        // Forward (-Z) along the curve, level unless it's to lean with it.
        const glm::vec3 level(sample.tangent.x, 0.0f, sample.tangent.z);
        const float flat = glm::length(level);
        const glm::vec3 across = flat > 1.0e-4f ? glm::vec3(-level.z, 0.0f, level.x) / flat : glm::vec3(1, 0, 0);
        const glm::vec3 back = call.boolean(4) || flat <= 1.0e-4f ? -sample.tangent : -level / flat;
        PcgPoint point;
        point.position = sample.position + across * sideways;
        point.rotation = glm::normalize(glm::quat_cast(glm::mat3(across, glm::cross(back, across), back)));
        point.seed = call.pointSeed(point.position);
        out.points.push_back(point);
    }
    return true;
}

bool sampleInsideSpline(PcgCall& call) {
    const PcgSpline& spline = *call.spline(0);
    const float spacing = call.number(1);
    if (!spline.curve.closed()) return call.fail("the spline isn't closed, so it has no inside");
    if (!(spacing > 0.0f)) return call.fail("spacing has to be more than 0");
    const SplineOutline outline(spline.curve);
    const glm::vec2 size = outline.max() - outline.min();
    if (tooMany(call, poissonMost(size, spacing), 0)) return false;
    float height = 0.0f;   // level, at the points' mean height: ProjectToGround does the rest
    for (const glm::vec3& p : spline.curve.points()) height += p.y / float(spline.curve.points().size());
    Pcg32 random(call.nodeSeed);
    std::vector<glm::vec2> made;
    poissonFill(random, size, spacing, made);
    PcgPointSet& out = call.output();
    for (const glm::vec2& at : made) {
        const glm::vec2 xz = outline.min() + at;
        if (!outline.contains(xz)) continue;
        PcgPoint point;
        point.position = {xz.x, height, xz.y};
        point.seed = call.pointSeed(point.position);
        out.points.push_back(point);
    }
    return true;
}

bool sourceTerrain(PcgCall& call) {
    if (call.context.terrains.empty()) return call.fail(kNoTerrain);
    const float spacing = call.number(0);
    if (!(spacing > 0.0f)) return call.fail("spacing has to be more than 0");
    const Transform t = Transform::fromMatrix(call.context.volumeTransform);
    PcgPoint area;
    area.position = t.position;
    area.rotation = t.rotation;
    area.boundsMax = glm::abs(call.context.volumeHalfExtents * t.scale);
    area.boundsMin = -area.boundsMax;
    PcgPointSet grid;
    if (!gridIn(call, area, {spacing, 0.0f, spacing}, grid)) return false;
    PcgPointSet& out = call.output();
    for (PcgPoint& point : grid.points) {
        if (!onTerrain(call.context, point, true)) continue;
        point.seed = call.pointSeed(point.position);
        out.points.push_back(point);
    }
    return true;
}

// ---- Transform --------------------------------------------------------------------------------

bool projectToGround(PcgCall& call) {
    if (!call.context.raycast) return call.fail("there's no physics here to find the ground with");
    const bool align = call.boolean(1);
    const float drop = call.number(2), above = call.number(3);
    if (drop < 0.0f || above < 0.0f) return call.fail("max_drop and from_above can't be negative");
    const PcgPointSet& from = call.points(0);
    std::vector<uint32_t> kept;
    kept.reserve(from.size());
    struct Ground {
        glm::vec3 point, normal;
        uint32_t entity;
    };
    std::vector<Ground> ground;
    ground.reserve(from.size());
    for (uint32_t i = 0; i < from.size(); ++i) {
        Ground g{};
        Entity hit;
        const glm::vec3 start = from.points[i].position + kUp * above;
        if (!call.context.raycast(start, -kUp, above + drop, g.point, g.normal, hit)) continue;
        g.entity = hit.index;
        kept.push_back(i);
        ground.push_back(g);
    }
    PcgPointSet& out = call.output();
    out = from.pick(kept);
    float* entities = makeAttribute(call, out, kGroundAttribute);
    if (!entities) return false;
    for (size_t i = 0; i < ground.size(); ++i) {
        PcgPoint& point = out.points[i];
        point.position = ground[i].point;
        if (align) point.rotation = glm::normalize(arc(point.up(), ground[i].normal) * point.rotation);
        entities[i] = static_cast<float>(ground[i].entity);
    }
    return true;
}

bool projectToTerrain(PcgCall& call) {
    if (call.context.terrains.empty()) return call.fail(kNoTerrain);
    PcgPointSet moved = call.points(0);
    std::vector<uint32_t> kept;
    kept.reserve(moved.size());
    for (uint32_t i = 0; i < moved.size(); ++i)
        if (onTerrain(call.context, moved.points[i], call.boolean(1))) kept.push_back(i);
    call.output() = kept.size() == moved.size() ? std::move(moved) : moved.pick(kept);
    return true;
}

bool randomise(PcgCall& call) {
    const glm::vec3 low = call.has(1) ? call.inputs[1]->low : glm::vec3(0.0f);
    const glm::vec3 high = call.has(1) ? call.inputs[1]->high : glm::vec3(0.0f);
    const glm::vec2 yaw = call.range(2), scale = call.range(3);
    for (PcgPoint& point : copyPoints(call).points) {
        // Everything is drawn every time, so changing one range leaves the others' results.
        Pcg32 random(call.choice(point));
        point.position += random.inBox(low, high);
        point.rotation = glm::normalize(point.rotation * glm::angleAxis(glm::radians(random.range(yaw.x, yaw.y)), kUp));
        point.scale *= random.range(scale.x, scale.y);
    }
    return true;
}

bool offsetPoints(PcgCall& call) {
    const glm::vec3 offset = call.vec3(1);
    const bool local = call.boolean(2);
    for (PcgPoint& point : copyPoints(call).points) point.position += local ? point.rotation * offset : offset;
    return true;
}

bool alignTo(PcgCall& call) {
    const glm::vec3 direction = call.vec3(1);
    const float length = glm::length(direction);
    if (!(length > 1e-6f)) return call.fail("direction has no length");
    for (PcgPoint& point : copyPoints(call).points)
        point.rotation = glm::normalize(arc(point.up(), direction / length) * point.rotation);
    return true;
}

bool setBounds(PcgCall& call) {
    const glm::vec3 low = call.vec3(1), high = call.vec3(2);
    if (low.x > high.x || low.y > high.y || low.z > high.z) return call.fail("min is more than max");
    for (PcgPoint& point : copyPoints(call).points) {
        point.boundsMin = low;
        point.boundsMax = high;
    }
    return true;
}

// ---- Filter -----------------------------------------------------------------------------------

bool filterDensity(PcgCall& call) {
    const float keep = call.number(1);
    return filter(call, [&](uint32_t i) {
        const PcgPoint& point = call.points(0).points[i];
        return Pcg32(call.choice(point)).unit() < point.density * keep;
    });
}

bool filterSlope(PcgCall& call) {
    const float low = call.number(1), high = call.number(2);
    return filter(call, [&](uint32_t i) {
        const float y = std::clamp(call.points(0).points[i].up().y, -1.0f, 1.0f);
        const float degrees = glm::degrees(std::acos(y));
        return degrees >= low - 1e-3f && degrees <= high + 1e-3f;
    });
}

// Whether a value is at least pin low and at most pin high, where each was given.
bool within(const PcgCall& call, float value, size_t low, size_t high) {
    return (!call.has(low) || value >= call.number(low)) && (!call.has(high) || value <= call.number(high));
}

bool filterHeight(PcgCall& call) {
    return filter(call, [&](uint32_t i) { return within(call, call.points(0).points[i].position.y, 1, 2); });
}

bool filterAttribute(PcgCall& call) {
    const float* values = needAttribute(call, call.text(1));
    if (!values) return false;
    return filter(call, [&](uint32_t i) { return within(call, values[i], 2, 3); });
}

bool filterInsideVolume(PcgCall& call) {
    const glm::mat4 toVolume = glm::inverse(call.context.volumeTransform);
    const glm::vec3 half = call.context.volumeHalfExtents + 1e-4f;
    return filter(call, [&](uint32_t i) {
        const glm::vec3 p = glm::abs(glm::vec3(toVolume * glm::vec4(call.points(0).points[i].position, 1.0f)));
        return p.x <= half.x && p.y <= half.y && p.z <= half.z;
    });
}

bool filterDistanceTo(PcgCall& call) {
    if (call.number(2) > call.reach || (call.has(3) && call.number(3) > call.reach))
        return call.fail("in a volume with cells, min and max can't be more than one: use a larger cell_size");
    const pcg::NearestPoints others(call.points(1), call.boolean(4));
    return filter(
        call, [&](uint32_t i) { return within(call, others.distance(call.points(0).points[i].position), 2, 3); });
}

// How far from a spline, across the ground.
float splineDistance(const PcgSpline& spline, const glm::vec3& p) {
    float t = 0.0f, distance = 0.0f;
    spline.curve.closestPoint(p, t, distance, true);
    return distance;
}

bool filterNearSpline(PcgCall& call) {
    const PcgSpline& spline = *call.spline(1);
    const bool alone = !call.has(2) && !call.has(3);   // neither given: what the spline's width covers
    return filter(call, [&](uint32_t i) {
        const float distance = splineDistance(spline, call.points(0).points[i].position);
        return alone ? distance <= spline.width * 0.5f : within(call, distance, 2, 3);
    });
}

bool filterSelfPrune(PcgCall& call) {
    const bool round = call.text(1) == "spheres";
    const std::vector<PcgPoint>& points = call.points(0).points;
    std::vector<uint32_t> order(points.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        if (points[a].density != points[b].density) return points[a].density > points[b].density;
        if (points[a].seed != points[b].seed) return points[a].seed < points[b].seed;
        return a < b;
    });
    float largest = 0.0f;
    for (const PcgPoint& point : points) largest = std::max(largest, pcg::OrientedBox(point).radius());
    const PcgPointSet* across = call.cell ? call.cell->neighbours : nullptr;   // decided on already
    if (across)
        for (const PcgPoint& point : across->points) largest = std::max(largest, pcg::OrientedBox(point).radius());
    pcg::BoxGrid kept(largest);
    if (across)
        for (const PcgPoint& point : across->points) kept.add(pcg::OrientedBox(point));
    std::vector<bool> keep(points.size());
    for (const uint32_t i : order) {
        const pcg::OrientedBox box(points[i]);
        if (kept.hits(box, round)) continue;
        kept.add(box);
        keep[i] = true;
    }
    return filter(call, [&](uint32_t i) { return bool(keep[i]); });
}

bool filterTag(PcgCall& call) {
    const std::string& tag = call.text(1);
    const PcgPointSet& from = call.points(0);
    if (from.points.empty()) return filter(call, [](uint32_t) { return true; });
    const float* entities = from.attribute(kGroundAttribute);
    if (!entities) return call.fail("the points weren't put on the ground: use Transform.ProjectToGround first");
    if (!call.context.world) return call.fail("there's no scene to look in");
    const World& world = *call.context.world;
    // The entity it stands on, or anything that one is part of.
    std::vector<bool> tagged;
    world.forEachEntity([&](Entity e) {
        if (tagged.size() <= e.index) tagged.resize(size_t(e.index) + 1);
        Entity at = e;
        for (int depth = 0; at.valid() && depth < kMaxHierarchyDepth && !tagged[e.index]; ++depth) {
            tagged[e.index] = entityName(world, at).starts_with(tag);
            at = parentOf(world, at);
        }
    });
    return filter(call, [&](uint32_t i) {
        const auto index = static_cast<size_t>(entities[i]);
        return index < tagged.size() && tagged[index];
    });
}

// ---- Set --------------------------------------------------------------------------------------

bool setMerge(PcgCall& call) {
    const PcgPointSet& b = call.points(1);
    PcgPointSet& out = copyPoints(call);
    if (tooMany(call, double(b.size()), out.size())) return false;
    return out.append(b) || call.fail(kTooManyAttributes);
}

bool setDifference(PcgCall& call) {
    const std::vector<PcgPoint>& remove = call.points(1).points;
    float largest = 0.0f;
    for (const auto* set : {&call.points(0).points, &remove})
        for (const PcgPoint& point : *set) largest = std::max(largest, pcg::OrientedBox(point).radius());
    pcg::BoxGrid grid(largest);
    for (const PcgPoint& point : remove) grid.add(pcg::OrientedBox(point));
    return filter(call, [&](uint32_t i) { return !grid.hits(pcg::OrientedBox(call.points(0).points[i])); });
}

bool setSplit(PcgCall& call) {
    const float fraction = call.number(1);
    auto first = [&](uint32_t i) { return Pcg32(call.choice(call.points(0).points[i])).unit() < fraction; };
    return filter(call, first, 0) && filter(call, [&](uint32_t i) { return !first(i); }, 1);
}

bool setCount(PcgCall& call) {
    call.outputInt(0, static_cast<int32_t>(call.points(0).size()));
    return true;
}

// ---- Attribute --------------------------------------------------------------------------------

bool attributeNoise(PcgCall& call) {
    const float frequency = call.number(2);
    const int octaves = call.integer(3);
    if (octaves < 1 || octaves > 8) return call.fail("octaves goes from 1 to 8");
    const bool smooth = call.text(4) == "gradient";
    PcgPointSet& out = copyPoints(call);
    float* values = makeAttribute(call, out, call.text(1));
    if (!values) return false;
    const PcgNoise noise(call.nodeSeed);
    for (size_t i = 0; i < out.size(); ++i)
        values[i] = noise.fractal(out.points[i].position * frequency, octaves, smooth);
    return true;
}

bool attributeDistance(PcgCall& call) {
    const pcg::NearestPoints others(call.points(1), call.boolean(3));
    PcgPointSet& out = copyPoints(call);
    float* values = makeAttribute(call, out, call.text(2));
    if (!values) return false;
    for (size_t i = 0; i < out.size(); ++i) values[i] = std::min(others.distance(out.points[i].position), kFar);
    return true;
}

bool attributeSplineDistance(PcgCall& call) {
    const PcgSpline& spline = *call.spline(1);
    std::optional<SplineOutline> outline;
    if (spline.curve.closed()) outline.emplace(spline.curve);
    PcgPointSet& out = copyPoints(call);
    float* values = makeAttribute(call, out, call.text(2));
    if (!values) return false;
    for (size_t i = 0; i < out.size(); ++i) {
        const glm::vec3& p = out.points[i].position;
        values[i] = splineDistance(spline, p);
        if (outline && outline->contains({p.x, p.z})) values[i] = -values[i];
    }
    return true;
}

bool attributeTerrainLayer(PcgCall& call) {
    if (call.context.terrains.empty()) return call.fail(kNoTerrain);
    const int layer = call.integer(1);
    if (layer < 0 || layer >= int(kTerrainLayerCount)) return call.fail("layer goes from 0 to 3");
    PcgPointSet& out = copyPoints(call);
    float* values = makeAttribute(call, out, call.text(2));
    if (!values) return false;
    for (size_t i = 0; i < out.size(); ++i) {
        const glm::vec3& p = out.points[i].position;
        float height = 0.0f;
        glm::vec3 normal;
        size_t which = 0;
        if (!call.context.terrainHeight(p.x, p.z, height, normal, &which)) continue;
        const PcgTerrain& terrain = call.context.terrains[which];
        values[i] = terrainLayerShare(
            *terrain.data, static_cast<uint32_t>(layer), p.x - terrain.corner.x, p.z - terrain.corner.z);
    }
    return true;
}

bool attributeRemap(PcgCall& call) {
    if (!needAttribute(call, call.text(1))) return false;
    const glm::vec2 from = call.range(2);
    const float low = call.number(3), high = call.number(4);
    if (!(from.y > from.x)) return call.fail("from needs two different numbers");
    const bool clamp = call.boolean(5);
    PcgPointSet& out = copyPoints(call);
    float* values = out.attribute(call.text(1));
    for (size_t i = 0; i < out.size(); ++i) {
        float t = (values[i] - from.x) / (from.y - from.x);
        if (clamp) t = std::clamp(t, 0.0f, 1.0f);
        values[i] = low + (high - low) * t;
    }
    return true;
}

bool attributeToDensity(PcgCall& call) {
    const float* values = needAttribute(call, call.text(1));
    if (!values) return false;
    PcgPointSet& out = copyPoints(call);
    for (size_t i = 0; i < out.size(); ++i) out.points[i].density = std::clamp(values[i], 0.0f, 1.0f);
    return true;
}

// ---- Output -----------------------------------------------------------------------------------

uint32_t spawnSeed(const PcgCall& call, const PcgPoint& point) { return Pcg32(call.choice(point)).next(); }

bool outputPrefab(PcgCall& call) {
    // Pins: points, then prefab and weight in pairs.
    constexpr size_t kChoices = 4;
    float weights[kChoices] = {}, total = 0.0f;
    for (size_t c = 0; c < kChoices; ++c) {
        if (!call.has(1 + c * 2)) continue;
        weights[c] = call.number(2 + c * 2);
        if (weights[c] < 0.0f) return call.fail("weights can't be negative");
        total += weights[c];
    }
    if (!(total > 0.0f)) return call.fail("every weight is 0");
    const std::vector<PcgPoint>& points = call.points(0).points;
    call.result.spawns.reserve(call.result.spawns.size() + points.size());
    for (const PcgPoint& point : points) {
        Pcg32 random(call.choice(point));
        const uint32_t seed = random.next();
        float left = random.unit() * total;
        size_t picked = 0;
        for (size_t c = 0; c < kChoices; ++c) {
            if (!(weights[c] > 0.0f)) continue;
            picked = c;
            left -= weights[c];
            if (left < 0.0f) break;
        }
        call.result.spawns.push_back({call.text(1 + picked * 2), {}, point.matrix(), seed});
    }
    return true;
}

bool outputModel(PcgCall& call) {
    const std::vector<PcgPoint>& points = call.points(0).points;
    call.result.spawns.reserve(call.result.spawns.size() + points.size());
    for (const PcgPoint& point : points)
        call.result.spawns.push_back({{}, call.text(1), point.matrix(), spawnSeed(call, point)});
    return true;
}

bool outputFoliage(PcgCall& call) {
    const std::string& asset = call.text(1);
    const std::string& name = call.text(2);
    const auto& all = call.context.foliages;
    const auto found = std::ranges::find_if(all, [&](const PcgFoliage& each) { return each.asset == asset; });
    if (found == all.end())
        return call.fail(
            "nothing in the scene shows " + asset + ": add an entity with a Foliage of it (Window > Foliage)");
    // Its place in the file: by the model's path or just its name, grass for models/grass.glb.
    const auto& types = found->data->types;
    const auto type = std::ranges::find_if(types, [&](const FoliageType& each) {
        return each.model == name || std::filesystem::path(each.model).stem().string() == name;
    });
    if (type == types.end()) {
        std::string has;
        for (const FoliageType& each : types)
            has += (has.empty() ? "" : ", ") + std::filesystem::path(each.model).stem().string();
        return call.fail(asset + " has no type '" + name + "'" + (has.empty() ? "" : "; it has " + has));
    }
    PcgInstances made;
    made.foliage = asset;
    made.instances.reserve(call.points(0).size());
    for (const PcgPoint& point : call.points(0).points) {
        // Foliage stands upright, so what's left of the point's turn is which way its side points.
        const glm::vec3 side = point.rotation * glm::vec3(1.0f, 0.0f, 0.0f);
        FoliageInstance instance;
        instance.type = static_cast<uint16_t>(type - types.begin());
        instance.position = point.position;
        instance.yaw = std::atan2(-side.z, side.x);
        instance.scale = point.scale.y;
        made.instances.push_back(instance);
    }
    call.result.instances.push_back(std::move(made));
    return true;
}

bool flattenAlong(PcgCall& call) {
    const PcgSpline& spline = *call.spline(0);
    PcgFlatten flatten;
    flatten.spline = call.inputs[0]->spline;
    flatten.falloff = call.number(1);
    flatten.width = call.has(2) ? call.number(2) : spline.width;
    if (flatten.falloff < 0.0f || flatten.width < 0.0f) return call.fail("falloff and width can't be negative");
    call.result.flatten.push_back(std::move(flatten));
    return true;
}

bool outputDebug(PcgCall& call) {
    if (call.inputs[0]->points) call.result.debug.push_back({call.vec3(1), call.inputs[0]->points});
    return true;
}

}   // namespace

void registerCorePcgNodes(void (*add)(PcgNodeDesc)) {
    using enum PcgType;
    auto node = [&](const char* id, const char* description, std::vector<PcgPinDesc> inputs, PcgNodeFn run,
                    std::vector<PcgPinDesc> outputs = {pointsOut()}, PcgTerrainUse terrain = PcgTerrainUse::None) {
        PcgNodeDesc desc;
        desc.id = id;
        desc.category = desc.id.substr(0, desc.id.find('.'));
        desc.description = description;
        desc.inputs = std::move(inputs);
        desc.outputs = std::move(outputs);
        desc.run = std::move(run);
        desc.output = desc.category == "Output" || desc.category == "Terrain";
        desc.terrain = terrain;
        desc.core = true;
        desc.cells = PcgCells::Each;
        for (const auto& [name, cells] :
             {std::pair("Source.MeshSurface", PcgCells::Make), std::pair("Source.Terrain", PcgCells::MakePart),
              std::pair("Sample.Grid", PcgCells::MakePart), std::pair("Sample.Random", PcgCells::Make),
              std::pair("Sample.Poisson", PcgCells::MakeApart), std::pair("Sample.AlongSpline", PcgCells::Make),
              std::pair("Sample.InsideSpline", PcgCells::Make), std::pair("Filter.SelfPrune", PcgCells::Apart),
              std::pair("Set.Count", PcgCells::Together)})
            if (desc.id == name) desc.cells = cells;
        add(std::move(desc));
    };
    auto across = [](PcgPinDesc pin, PcgAcross how, std::vector<size_t> upTo = {}) {
        pin.across = how;
        pin.upTo = std::move(upTo);
        return pin;
    };

    node("Source.Volume", "One point in the middle of the volume, with bounds as large as it.", {}, sourceVolume);
    node(
        "Source.Entities",
        "A point for every entity in the scene whose name starts with tag, where it is and with\n"
        "its mesh's bounds. Entities volumes made don't count.",
        {needs("tag", String)}, sourceEntities);
    node(
        "Source.MeshSurface",
        "Points all over the mesh or model of the entity with this name, per_m2 of them to the\n"
        "square metre, turned so up points out of the surface.",
        {needs("entity", String), in("per_m2", Float, "1")}, sourceMeshSurface);

    node(
        "Source.Spline", "The curve of the entity with this name, which has a Spline component, and its width.",
        {needs("entity", String)}, sourceSpline, {in("spline", PcgType::Spline)});
    node(
        "Source.Terrain",
        "Rows of points over the part of the volume that has terrain, spacing metres apart, on the\n"
        "ground and turned so up points out of it.",
        {in("spacing", Float, "2")}, sourceTerrain, {pointsOut()}, PcgTerrainUse::Heights);

    node(
        "Sample.Grid",
        "Rows of points in each point's bounds, spacing metres apart, at the middle height. With a\n"
        "height_spacing, layers of them from bottom to top.",
        {pointsIn(), in("spacing", Float, "1"), in("height_spacing", Float, "0")}, sampleGrid);
    node(
        "Sample.Random",
        "Points anywhere in each point's bounds: count of them, or per_m2 to the square metre. At the\n"
        "middle height, or with any_height from bottom to top.",
        {pointsIn(), in("count", Int), in("per_m2", Float), in("any_height", Bool, "false")}, sampleRandom);
    node(
        "Sample.Poisson",
        "Points spread over each point's bounds at the middle height, none closer together than\n"
        "spacing metres and with no large gaps. What most scattering starts with.",
        {pointsIn(), in("spacing", Float, "1")}, samplePoisson);

    node(
        "Sample.AlongSpline",
        "Points every spacing metres along a curve, facing the way it goes (forward is -Z), offset\n"
        "metres to its right. fit changes the spacing a little so the last is at the end. They stand\n"
        "upright, or with lean tilt as it climbs.",
        {needs("spline", PcgType::Spline), in("spacing", Float, "2"), in("offset", Float, "0"),
         in("fit", Bool, "false"), in("lean", Bool, "false")},
        sampleAlongSpline);
    node(
        "Sample.InsideSpline",
        "Points spread over the inside of a closed curve, none closer together than spacing metres,\n"
        "level at its mean height.",
        {needs("spline", PcgType::Spline), in("spacing", Float, "1")}, sampleInsideSpline);

    node(
        "Transform.ProjectToGround",
        "Drops every point onto what's below it, looking from from_above metres over the point to\n"
        "max_drop metres under it. Points over nothing are removed. align turns them to stand on\n"
        "the slope. What each landed on is kept for Filter.Tag.",
        {pointsIn(), in("align", Bool, "false"), in("max_drop", Float, "100"), in("from_above", Float, "50")},
        projectToGround, {pointsOut()}, PcgTerrainUse::Heights);
    node(
        "Transform.ProjectToTerrain",
        "Puts every point on the terrain over or under it, however far that is, and removes those\n"
        "beside it. align turns them to stand on the slope. Much faster than ProjectToGround, and\n"
        "sees nothing but terrain.",
        {pointsIn(), in("align", Bool, "false")}, projectToTerrain, {pointsOut()}, PcgTerrainUse::Heights);
    node(
        "Transform.Randomise",
        "Moves each point by a random offset (metres, along the world's axes), turns it by a random\n"
        "yaw (degrees, about its own up) and scales it by a random factor.",
        {pointsIn(), range("offset", Vec3, "0 0 0"), range("yaw", Float, "0 0"), range("scale", Float, "1 1")},
        randomise);
    node(
        "Transform.Offset", "Moves every point by offset metres: along the world's axes, or with local along its own.",
        {pointsIn(), needs("offset", Vec3), in("local", Bool, "false")}, offsetPoints);
    node(
        "Transform.AlignTo", "Turns every point so its up points in direction.",
        {pointsIn(), in("direction", Vec3, "0 1 0")}, alignTo);
    node(
        "Transform.SetBounds",
        "Gives every point a box from min to max, around the point and before its scale. Overlap\n"
        "tests and Sample nodes use it.",
        {pointsIn(), needs("min", Vec3), needs("max", Vec3)}, setBounds);

    node(
        "Filter.Density", "Keeps each point with the chance density * keep.", {pointsIn(), in("keep", Float, "0.5")},
        filterDensity);
    node(
        "Filter.Slope", "Keeps points whose up leans from the world's up by min_degrees to max_degrees.",
        {pointsIn(), in("min_degrees", Float, "0"), in("max_degrees", Float, "90")}, filterSlope);
    node(
        "Filter.Height", "Keeps points from min to max metres high in the world. Leave one out for no limit.",
        {pointsIn(), in("min", Float), in("max", Float)}, filterHeight);
    node(
        "Filter.Attribute", "Keeps points whose attribute is at least above and at most below.",
        {pointsIn(), needs("name", String), in("above", Float), in("below", Float)}, filterAttribute);
    node(
        "Filter.InsideVolume",
        "Removes points outside the volume, where ProjectToGround or an offset may have put them.", {pointsIn()},
        filterInsideVolume);
    node(
        "Filter.DistanceTo",
        "Keeps points whose nearest point in others is at least min and at most max metres away.\n"
        "flat measures across the ground, ignoring height.",
        {pointsIn(), across(needs("others", Points), PcgAcross::Reach, {2, 3}), in("min", Float, "0"), in("max", Float),
         in("flat", Bool, "false")},
        filterDistanceTo);
    node(
        "Filter.NearSpline",
        "Keeps points at least min and at most max metres from a curve, across the ground. With\n"
        "neither, points its width covers; with min alone, everything farther: what clears a road.",
        {pointsIn(), needs("spline", PcgType::Spline), in("min", Float), in("max", Float)}, filterNearSpline);
    node(
        "Filter.SelfPrune",
        "Removes points that overlap one that's kept, by their boxes or by spheres around those. The\n"
        "denser point stays; between equals, the lower seed.",
        {pointsIn(), choice("by", {"bounds", "spheres"})}, filterSelfPrune);
    node(
        "Filter.Tag",
        "Keeps points that Transform.ProjectToGround put on an entity whose name, or that of anything\n"
        "it's under, starts with tag.",
        {pointsIn(), needs("tag", String)}, filterTag);

    node(
        "Set.Merge", "The points of both. Attributes only one side has are 0 on the other's points.",
        {needs("a", Points), needs("b", Points)}, setMerge);
    node(
        "Set.Difference", "Removes points whose bounds overlap any point's in remove.",
        {pointsIn(), across(needs("remove", Points), PcgAcross::Seam)}, setDifference);
    node(
        "Set.Split", "Deals the points into two sets at random: about fraction of them into a, the others into b.",
        {pointsIn(), in("fraction", Float, "0.5")}, setSplit, {in("a", Points), in("b", Points)});
    node("Set.Count", "How many points there are.", {pointsIn()}, setCount, {in("count", Int)});

    node(
        "Attribute.Noise",
        "Writes smooth noise from 0 to 1 at each point's position. frequency is how many bumps to the\n"
        "metre (0.05: one every 20 m); more octaves add finer ones.",
        {pointsIn(), needs("name", String), in("frequency", Float, "0.1"), in("octaves", Int, "3"),
         choice("kind", {"gradient", "value"})},
        attributeNoise);
    node(
        "Attribute.Distance",
        "Writes how far the nearest point in others is, in metres (1000000 when there are none). flat\n"
        "ignores height. In a volume with cells, others farther than one count as none.",
        {pointsIn(), across(needs("others", Points), PcgAcross::Reach), needs("name", String),
         in("flat", Bool, "false")},
        attributeDistance);
    node(
        "Attribute.SplineDistance",
        "Writes how far each point is from a curve across the ground, in metres. Less than 0 inside\n"
        "a closed one.",
        {pointsIn(), needs("spline", PcgType::Spline), needs("name", String)}, attributeSplineDistance);
    node(
        "Attribute.TerrainLayer",
        "Writes how much of the terrain is painted with layer (0 to 3) at each point, from 0 to 1.\n"
        "0 where there's no terrain.",
        {pointsIn(), needs("layer", Int), needs("name", String)}, attributeTerrainLayer, {pointsOut()},
        PcgTerrainUse::Layers);
    node(
        "Attribute.Remap",
        "Rescales an attribute so the range from becomes to_low to to_high, which can go down. clamp\n"
        "keeps what's outside from at the ends.",
        {pointsIn(), needs("name", String), range("from", Float, "0 1"), in("to_low", Float, "0"),
         in("to_high", Float, "1"), in("clamp", Bool, "true")},
        attributeRemap);
    node(
        "Attribute.ToDensity", "Copies an attribute into the points' density, kept within 0 to 1.",
        {pointsIn(), needs("name", String)}, attributeToDensity);

    node(
        "Output.Prefab", "Places a prefab at every point. With more than one, each point picks by weight.",
        {pointsIn(), asset("prefab", AssetKind::Prefab, true), in("weight", Float, "1"),
         asset("prefab_2", AssetKind::Prefab, false), in("weight_2", Float, "1"),
         asset("prefab_3", AssetKind::Prefab, false), in("weight_3", Float, "1"),
         asset("prefab_4", AssetKind::Prefab, false), in("weight_4", Float, "1")},
        outputPrefab, {});
    node(
        "Output.Model", "Places a model at every point, with no prefab: nothing but its looks.",
        {pointsIn(), asset("model", AssetKind::Model, true)}, outputModel, {});
    node(
        "Output.Foliage",
        "Adds an instance at every point to foliage the scene shows, in a file of the volume's own.\n"
        "type is the model's name in it. For grass by the thousand: no entities. It stands upright.",
        {pointsIn(), asset("foliage", AssetKind::Foliage, true), needs("type", String)}, outputFoliage, {});
    node(
        "Output.Debug", "Places nothing; the points can be looked at while the graph is made.",
        {pointsIn(), in("color", Vec3, "1 0.6 0")}, outputDebug, {});

    node(
        "Terrain.FlattenAlong",
        "Levels the terrain across a curve to the curve's height, over width metres (the spline's own\n"
        "when left out) and back to the old ground over falloff more. Generating doesn't do this:\n"
        "the volume's Apply to terrain button does.",
        {needs("spline", PcgType::Spline), in("falloff", Float, "4"), in("width", Float)}, flattenAlong, {});
}

}   // namespace shockwave
