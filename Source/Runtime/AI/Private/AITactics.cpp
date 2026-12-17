// Cover and position queries (AI3): see AITactics.h and docs/AI.md#cover-and-positions.
#include <AI/AITactics.h>

#include "AIState.h"

#include <AI/AIComponents.h>
#include <AI/AIWorld.h>

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Navigation/NavMesh.h>
#include <Navigation/Navigation.h>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <charconv>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace shockwave {

namespace {

constexpr float kCandidateSpacing = 1.5f;   // metres between candidates along a wall edge
constexpr float kInset = 0.4f;   // candidates sit this far in from the edge (an agent's radius)
constexpr float kLowRay = 0.6f, kHighRay = 1.5f, kRayLength = 1.0f;
constexpr float kMinSeparation = 1.0f;
constexpr float kCrouch = 1.0f, kStanding = 1.8f;

constexpr int kCoverCandidates = 12;   // nearest points findCover scores per call
constexpr float kWrongSide = -0.3f;   // dot(normal, to threat) above this: the threat isn't behind the cover
constexpr float kTooClose = 4.0f;   // metres from the threat
constexpr float kBlockedBonus = 0.3f;
constexpr float kChest = 1.3f;   // a threat's chest above its feet
constexpr float kClaimLeash = 3.0f, kClaimLeashSeconds = 5.0f;
constexpr float kEye = 1.5f;   // position queries' rays: from and to this height
constexpr uint64_t kEntityPoint = uint64_t(1) << 63;

float pathLength(NavigationWorld* nav, const glm::vec3& from, const glm::vec3& to, bool& reachable) {
    reachable = true;
    if (!nav || !nav->navMesh()) return glm::length(to - from);
    thread_local std::vector<glm::vec3> points;
    bool partial = false;
    if (!nav->findPath(from, to, points, &partial) || partial || points.empty()) {
        reachable = false;
        return 0;
    }
    float length = 0;
    for (size_t i = 0; i + 1 < points.size(); ++i) length += glm::length(points[i + 1] - points[i]);
    return length;
}

// True when something is hit before `to`.
bool blocked(const AIRaycast& raycast, const glm::vec3& from, const glm::vec3& to, Entity ignore) {
    if (!raycast) return false;
    const glm::vec3 d = to - from;
    const float length = glm::length(d);
    if (length < 1e-3f) return false;
    const auto hit = raycast(from, d / length, length, ignore);
    return hit && hit->distance < length - 0.05f;
}

glm::vec3 positionOf(const World& world, Entity e) { return glm::vec3(worldMatrix(world, e)[3]); }

struct CoverCache {
    std::mutex mutex;
    std::map<uint64_t, std::shared_ptr<const std::vector<AICover>>> byHash;
};
CoverCache& coverCache() {
    static CoverCache cache;
    return cache;
}

}   // namespace

// ---- Generation ----

std::vector<AICover> generateCover(const NavMesh& mesh, const AIRaycast& raycast) {
    std::vector<AICover> out;
    if (!raycast) return out;
    for (const NavWallSegment& wall : mesh.wallSegments()) {
        const float length = glm::length(wall.b - wall.a);
        const int count = std::max(1, static_cast<int>(length / kCandidateSpacing));
        for (int i = 0; i < count; ++i) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const glm::vec3 inset = glm::mix(wall.a, wall.b, t) + wall.inward * kInset;
            const auto onMesh = mesh.nearestPoint(inset, {0.3f, 1.0f, 0.3f});
            if (!onMesh) continue;
            const glm::vec3 p = *onMesh;
            auto hits = [&](float height) {
                return raycast(p + glm::vec3(0, height, 0), -wall.inward, kRayLength, kNullEntity).has_value();
            };
            if (!hits(kLowRay)) continue;   // nothing to hide behind: an open drop
            const float height = hits(kHighRay) ? kStanding : kCrouch;
            const bool crowded = std::any_of(
                out.begin(), out.end(), [&](const AICover& c) { return glm::length(c.position - p) < kMinSeparation; });
            if (!crowded) out.push_back({p, wall.inward, height});
        }
    }
    return out;
}

// ---- The .swcover file ----

std::filesystem::path coverPathFor(const std::filesystem::path& scene) {
    std::filesystem::path file = scene;
    file.replace_extension(".swcover");
    return file;
}

std::string coverText(std::span<const AICover> points, uint64_t navMeshHash) {
    std::string out = "swcover 1\n";
    char line[192];
    std::snprintf(line, sizeof line, "navmesh %016" PRIx64 "\n", navMeshHash);
    out += line;
    // + 0.0f turns -0 into 0, so files diff cleanly.
    for (const AICover& c : points) {
        std::snprintf(
            line, sizeof line, "point %.3f %.3f %.3f %.3f %.3f %.3f %.1f\n", c.position.x + 0.0f, c.position.y + 0.0f,
            c.position.z + 0.0f, c.normal.x + 0.0f, c.normal.y + 0.0f, c.normal.z + 0.0f, c.height);
        out += line;
    }
    return out;
}

bool parseCover(std::string_view text, std::vector<AICover>& points, uint64_t& navMeshHash, std::string& error) {
    std::istringstream in{std::string(text)};
    std::string line, word;
    int number = 0;
    bool header = false, hash = false;
    std::vector<AICover> read;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream row(line);
        if (!(row >> word) || word[0] == '#') continue;
        auto fail = [&](const std::string& why) {
            error = "line " + std::to_string(number) + ": " + why;
            return false;
        };
        if (!header) {
            int version = 0;
            if (word != "swcover" || !(row >> version) || version != 1) return fail("expected 'swcover 1'");
            header = true;
        } else if (word == "navmesh") {
            std::string hex;
            row >> hex;
            uint64_t value = 0;
            const auto [end, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), value, 16);
            if (ec != std::errc() || end != hex.data() + hex.size() || hex.empty())
                return fail("navmesh takes the mesh's hash in hex");
            navMeshHash = value;
            hash = true;
        } else if (word == "point") {
            AICover c;
            if (!(row >> c.position.x >> c.position.y >> c.position.z >> c.normal.x >> c.normal.y >> c.normal.z >>
                  c.height))
                return fail("point takes x y z nx ny nz height");
            if (!(c.height > 0) || !std::isfinite(c.position.x + c.position.y + c.position.z))
                return fail("a point needs a finite position and a positive height");
            read.push_back(c);
        } else {
            return fail("unknown line '" + word + "'");
        }
    }
    if (!header) {
        error = "empty file: expected 'swcover 1'";
        return false;
    }
    if (!hash) {
        error = "no 'navmesh' line";
        return false;
    }
    points = std::move(read);
    return true;
}

bool writeCoverFile(
    const std::filesystem::path& file, std::span<const AICover> points, uint64_t navMeshHash, std::string& error) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "can't write " + file.string();
        return false;
    }
    out << coverText(points, navMeshHash);
    if (!out.flush()) {
        error = "can't write " + file.string();
        return false;
    }
    aicover::put(navMeshHash, std::make_shared<const std::vector<AICover>>(points.begin(), points.end()));
    return true;
}

std::shared_ptr<const std::vector<AICover>> loadSceneCover(const std::filesystem::path& scene, std::string& error) {
    error.clear();
    const std::filesystem::path file = coverPathFor(scene);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return nullptr;
    std::ifstream in(file, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    std::vector<AICover> points;
    uint64_t hash = 0;
    if (!in || !parseCover(text.str(), points, hash, error)) {
        error = file.filename().string() + ": " + (error.empty() ? std::string("can't be read") : error);
        return nullptr;
    }
    auto shared = std::make_shared<const std::vector<AICover>>(std::move(points));
    aicover::put(hash, shared);
    return shared;
}

namespace aicover {
void put(uint64_t navMeshHash, std::shared_ptr<const std::vector<AICover>> points) {
    CoverCache& c = coverCache();
    std::lock_guard lock(c.mutex);
    c.byHash[navMeshHash] = std::move(points);
}
std::shared_ptr<const std::vector<AICover>> find(uint64_t navMeshHash) {
    CoverCache& c = coverCache();
    std::lock_guard lock(c.mutex);
    const auto it = c.byHash.find(navMeshHash);
    return it == c.byHash.end() ? nullptr : it->second;
}
void clear() {
    CoverCache& c = coverCache();
    std::lock_guard lock(c.mutex);
    c.byHash.clear();
}
}   // namespace aicover

// ---- AIWorld ----

void AIState::resolveBaked() {
    if (bakedSet || !navigation) return;
    const NavMesh* mesh = navigation->navMesh();
    if (!mesh || (baked && bakedFor == mesh->inputHash())) return;
    bakedFor = mesh->inputHash();
    baked = aicover::find(bakedFor);
}

bool AIState::spendQuery() {
    if (!settings.enabled || stats.queries >= settings.queriesPerTick) return false;
    ++stats.queries;
    return true;
}

void AIState::tickCover(double dt) {
    resolveBaked();
    for (auto it = claims.begin(); it != claims.end();) {
        Claim& c = it->second;
        if (!world.alive(c.agent) || !world.has<Transform>(c.agent)) {
            it = claims.erase(it);
            continue;
        }
        const glm::vec3 at = positionOf(world, c.agent);
        c.away = glm::length(at - c.position) > kClaimLeash ? c.away + float(dt) : 0.0f;
        if (c.away >= kClaimLeashSeconds)
            it = claims.erase(it);
        else
            ++it;
    }
}

namespace {
struct CoverCandidate {
    AICover cover;
    uint64_t id = 0;
    float distance = 0;
};
}   // namespace

std::vector<AICover> AIWorld::coverPoints() const {
    std::vector<AICover> out;
    if (m->baked) out = *m->baked;
    const World& world = m->world;
    world.forEachEntity([&](Entity e) {
        const CoverPoint* p = world.get<CoverPoint>(e);
        if (!p || !p->enabled || !world.has<Transform>(e)) return;
        const glm::mat4 matrix = worldMatrix(world, e);
        glm::vec3 normal(matrix * glm::vec4(p->normal, 0.0f));
        normal.y = 0;
        normal = glm::dot(normal, normal) < 1e-8f ? glm::vec3(0, 0, 1) : glm::normalize(normal);
        out.push_back({glm::vec3(matrix[3]), normal, p->height});
    });
    return out;
}

void AIWorld::setCover(std::vector<AICover> points) {
    m->baked = std::make_shared<const std::vector<AICover>>(std::move(points));
    m->bakedSet = true;
    m->claims.clear();
}

bool AIWorld::queryBudgetLeft() const { return m->settings.enabled && m->stats.queries < m->settings.queriesPerTick; }

std::optional<glm::vec3> AIWorld::claimedCover(Entity agent) const {
    const auto it = m->claims.find(agent.index);
    if (it == m->claims.end() || it->second.agent != agent) return std::nullopt;
    return it->second.position;
}

void AIWorld::releaseCover(Entity agent) {
    const auto it = m->claims.find(agent.index);
    if (it != m->claims.end() && it->second.agent == agent) m->claims.erase(it);
}

std::optional<glm::vec3> AIWorld::findCover(Entity agent, const glm::vec3& threat, float radius) {
    World& world = m->world;
    if (!world.alive(agent) || !world.has<Transform>(agent) || !(radius > 0)) return std::nullopt;
    if (!m->spendQuery()) return std::nullopt;
    m->resolveBaked();
    const glm::vec3 from = positionOf(world, agent);

    // Every point, with its identity, that no other agent holds.
    std::vector<CoverCandidate> candidates;
    auto consider = [&](const AICover& cover, uint64_t id) {
        const float distance = glm::length(cover.position - from);
        if (distance > radius) return;
        for (const auto& [index, claim] : m->claims)
            if (claim.point == id && claim.agent != agent) return;
        candidates.push_back({cover, id, distance});
    };
    if (m->baked)
        for (size_t i = 0; i < m->baked->size(); ++i) consider((*m->baked)[i], uint64_t(i));
    world.forEachEntity([&](Entity e) {
        const CoverPoint* p = world.get<CoverPoint>(e);
        if (!p || !p->enabled || !world.has<Transform>(e)) return;
        const glm::mat4 matrix = worldMatrix(world, e);
        glm::vec3 normal(matrix * glm::vec4(p->normal, 0.0f));
        normal.y = 0;
        normal = glm::dot(normal, normal) < 1e-8f ? glm::vec3(0, 0, 1) : glm::normalize(normal);
        consider({glm::vec3(matrix[3]), normal, p->height}, kEntityPoint | (uint64_t(e.generation) << 32) | e.index);
    });
    std::sort(candidates.begin(), candidates.end(), [](const CoverCandidate& a, const CoverCandidate& b) {
        return a.distance != b.distance ? a.distance < b.distance : a.id < b.id;
    });
    if (candidates.size() > size_t(kCoverCandidates)) candidates.resize(size_t(kCoverCandidates));

    const CoverCandidate* best = nullptr;
    float bestScore = -1e30f;
    for (const CoverCandidate& c : candidates) {
        const glm::vec3 toThreat = threat - c.cover.position;
        const float threatDistance = glm::length(toThreat);
        if (threatDistance < kTooClose) continue;
        if (glm::dot(c.cover.normal, toThreat / threatDistance) > kWrongSide) continue;
        bool reachable = false;
        const float walk = pathLength(m->navigation, from, c.cover.position, reachable);
        if (!reachable) continue;
        float score = 1.0f - walk / (2.0f * radius);
        const glm::vec3 eye = c.cover.position + glm::vec3(0, std::min(c.cover.height, 1.0f) - 0.2f, 0);
        if (blocked(m->raycast, eye, threat + glm::vec3(0, kChest, 0), agent)) score += kBlockedBonus;
        if (score > bestScore) {
            bestScore = score;
            best = &c;
        }
    }
    if (!best) return std::nullopt;
    m->claims[agent.index] = {agent, best->id, best->cover.position, 0.0f};
    return best->cover.position;
}

std::optional<glm::vec3> AIWorld::findPosition(const AIPositionQuery& query) {
    World& world = m->world;
    if (!m->spendQuery()) return std::nullopt;
    const bool hasAgent = world.alive(query.agent) && world.has<Transform>(query.agent);
    const glm::vec3 from = hasAgent ? positionOf(world, query.agent) : query.centre;
    NavigationWorld* nav = m->navigation && m->navigation->navMesh() ? m->navigation : nullptr;

    std::vector<glm::vec3> points;
    float extent = 1.0f;
    if (query.shape == AIPositionQuery::Shape::Ring) {
        const int count = std::clamp(query.count, 1, 32);
        extent = std::max(query.radius, 1.0f);
        for (int i = 0; i < count; ++i) {
            const float a = glm::two_pi<float>() * float(i) / float(count);
            points.push_back(query.centre + glm::vec3(std::cos(a), 0, std::sin(a)) * query.radius);
        }
    } else {
        const float spacing = std::max(query.spacing, 0.25f);
        const int side = std::clamp(static_cast<int>(query.size / spacing) + 1, 1, 6);
        const float start = -0.5f * spacing * float(side - 1);
        extent = std::max(query.size, 1.0f);
        for (int z = 0; z < side; ++z)
            for (int x = 0; x < side; ++x)
                points.push_back(query.centre + glm::vec3(start + spacing * float(x), 0, start + spacing * float(z)));
    }

    std::optional<glm::vec3> best;
    float bestScore = -1e30f;
    for (glm::vec3 p : points) {
        if (nav) {
            const auto snapped = nav->nearestPoint(p);
            if (!snapped) continue;
            p = *snapped;
        }
        bool reachable = true;
        const float walk = hasAgent ? pathLength(nav, from, p, reachable) : 0.0f;
        if (!reachable) continue;
        float score = 0;
        for (const AIPositionScorer& s : query.scorers) {
            switch (s.kind) {
            case AIPositionScorer::Kind::DistanceTo: {
                const float d = glm::length(p - s.point);
                score += s.weight * (1.0f - std::min(1.0f, std::abs(d - s.preferred) / std::max(s.preferred, 1.0f)));
                break;
            }
            case AIPositionScorer::Kind::VisibleFrom:
            case AIPositionScorer::Kind::HiddenFrom: {
                const bool hidden =
                    blocked(m->raycast, p + glm::vec3(0, kEye, 0), s.point + glm::vec3(0, kEye, 0), query.agent);
                if (hidden == (s.kind == AIPositionScorer::Kind::HiddenFrom)) score += s.weight;
                break;
            }
            case AIPositionScorer::Kind::PathLength:
                score += s.weight * (1.0f - std::min(1.0f, walk / (2.0f * extent)));
                break;
            }
        }
        if (score > bestScore) {
            bestScore = score;
            best = p;
        }
    }
    return best;
}

}   // namespace shockwave
