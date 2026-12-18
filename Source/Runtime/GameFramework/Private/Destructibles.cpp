#include <GameFramework/Destructibles.h>

#include <Assets/Assets.h>
#include <Assets/Model.h>
#include <Audio/Audio.h>
#include <Core/Log.h>
#include <Effects/EffectsWorld.h>
#include <Engine/Components.h>
#include <Engine/Destructible.h>
#include <Engine/Engine.h>
#include <Engine/Hierarchy.h>
#include <Engine/PhysicsComponents.h>
#include <GameFramework/GameMode.h>
#include <GameFramework/Surfaces.h>
#include <Multiplayer/NetworkWorld.h>
#include <Navigation/NavComponents.h>
#include <Physics/CosmeticPhysics.h>
#include <Physics/Physics.h>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace shockwave {

namespace {

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// splitmix64: the same spin for the same break on every machine.
uint64_t mix(uint64_t& state) {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
float unit(uint64_t& state) { return float(mix(state) >> 40) / float(1ull << 24) * 2.0f - 1.0f; }

// The prop and everything under it: hidden, colliders off.
void hideProp(World& world, Entity prop) {
    for (Entity e : subtree(world, prop)) {
        if (auto* mesh = world.get<MeshRenderer>(e)) mesh->visible = false;
        if (auto* model = world.get<ModelRenderer>(e)) model->visible = false;
        if (auto* collider = world.get<Collider>(e)) collider->enabled = false;
    }
}

struct PieceSource {
    std::vector<uint32_t> meshes;   // one node's meshes: a piece with an inside material is two
    glm::mat4 local{1.0f};   // the meshes' node, in the model
    glm::vec3 centre{0.0f}, half{0.0f};   // their vertices' bounds, mesh space
    float volume = 0;
};

// The model's pieces, largest bounding box first, at most maxPieces. A piece is a node's
// meshes together: an exporter writes a piece with two materials (outside and inside, as
// --fracture and Blender's Cell Fracture do) as one node with two meshes. A mesh no node
// places is a piece of its own.
std::vector<PieceSource> pieceSources(const ModelData& model, int maxPieces) {
    std::vector<PieceSource> out;
    std::vector<bool> placed(model.meshes.size(), false);
    auto add = [&](PieceSource p) {
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        for (uint32_t m : p.meshes)
            for (const Vertex& v : model.meshes[m].data.vertices) {
                lo = glm::min(lo, v.position);
                hi = glm::max(hi, v.position);
            }
        if (lo.x > hi.x) return;   // no vertices
        p.centre = (lo + hi) * 0.5f;
        p.half = glm::max((hi - lo) * 0.5f, glm::vec3(0.005f));
        p.volume = p.half.x * p.half.y * p.half.z;
        out.push_back(std::move(p));
    };
    for (const ModelNode& n : model.nodes) {
        PieceSource p;
        p.local = n.world;
        for (uint32_t m : n.meshes)
            if (m < placed.size() && !placed[m]) {
                placed[m] = true;
                p.meshes.push_back(m);
            }
        if (!p.meshes.empty()) add(std::move(p));
    }
    for (uint32_t i = 0; i < model.meshes.size(); ++i)
        if (!placed[i]) {
            PieceSource p;
            p.meshes = {i};
            add(std::move(p));
        }
    std::stable_sort(
        out.begin(), out.end(), [](const PieceSource& a, const PieceSource& b) { return a.volume > b.volume; });
    if (out.size() > size_t(std::clamp(maxPieces, 1, 128))) out.resize(size_t(std::clamp(maxPieces, 1, 128)));
    return out;
}

// Only the authority breaks: gameplay changes, then the event every machine shows it from.
bool breakNow(GameContext& game, Entity prop, Destructible& d, const glm::vec3& point, const glm::vec3& direction) {
    d.broken = true;
    d.health = 0;
    hideProp(game.world, prop);
    game.physics().synchronize();   // a ray that hit it now passes through
    game.network().markChanged(prop);   // a Static network object sends its state when told
    const glm::vec3 at = glm::vec3(worldMatrix(game.world, prop)[3]);
    net::ProfileValue payload;
    net::setVec3(payload.fields[0], point.x, point.y, point.z);
    const glm::vec3 dir = glm::length(direction) > 1e-6f ? glm::normalize(direction) : glm::vec3(0.0f);
    net::setVec3(payload.fields[1], dir.x, dir.y, dir.z);
    net::setVec3(payload.fields[2], at.x, at.y, at.z);
    if (auto sent = game.network().sendEvent(net::kEventDestructibleBroken, prop, payload); !sent)
        SW_LOG(LogGame, Warning, "Destructible: the break event wasn't sent: {}", sent.error().message);
    return true;
}

}   // namespace

int destructibleStage(const Destructible& d) {
    const float below[3] = {d.stage1Below, d.stage2Below, d.stage3Below};
    const ModelHandle* model[3] = {&d.stage1Model, &d.stage2Model, &d.stage3Model};
    int stage = 0;
    for (int i = 0; i < 3; ++i)
        if (below[i] > 0 && model[i]->valid() && d.health < below[i]) stage = i + 1;
    return stage;
}

bool damageDestructible(
    GameContext& game, Entity prop, float amount, const glm::vec3& point, const glm::vec3& direction) {
    if (!game.network().authority() || !game.world.alive(prop) || !std::isfinite(amount) || amount <= 0) return false;
    Destructible* d = game.world.get<Destructible>(prop);
    if (!d || !d->enabled || d->broken || !finite(point) || !finite(direction)) return false;
    d->health = std::max(0.0f, d->health - amount);
    if (d->health > 0) {
        // DS3: a stage only goes up; every machine shows it from the replicated value.
        if (const int stage = destructibleStage(*d); stage > d->stage) {
            d->stage = stage;
            game.network().markChanged(prop);
        }
        return false;
    }
    return breakNow(game, prop, *d, point, direction);
}

bool breakDestructible(GameContext& game, Entity prop, const glm::vec3& point, const glm::vec3& direction) {
    if (!game.network().authority() || !game.world.alive(prop)) return false;
    Destructible* d = game.world.get<Destructible>(prop);
    if (!d || d->broken || !finite(point) || !finite(direction)) return false;
    return breakNow(game, prop, *d, point, direction);
}

void DestructibleWorld::begin(GameContext& game) {
    m_cursor = game.network().gameEventCursor();
    m_hidden.clear();
    hideBroken(game.world);
    game.physics().synchronize();
}

void DestructibleWorld::afterLoad(GameContext& game) {
    // The physics world was replaced with the save's, so the bodies are gone too.
    std::vector<Entity> pieces;
    game.world.each<const DestructiblePiece>([&](Entity e, const DestructiblePiece&) { pieces.push_back(e); });
    for (Entity e : pieces) game.world.destroy(e);
    m_pieces = 0;
    m_hidden.clear();
    hideBroken(game.world);
}

void DestructibleWorld::hideBroken(World& world) {
    std::vector<Entity> newly;
    world.each<const Destructible>([&](Entity e, const Destructible& d) {
        if (d.broken && std::find(m_hidden.begin(), m_hidden.end(), e) == m_hidden.end()) newly.push_back(e);
    });
    for (Entity e : newly) {
        hideProp(world, e);
        m_hidden.push_back(e);
    }
}

void DestructibleWorld::fixedTick(GameContext& game) {
    net::NetworkWorld& network = game.network();
    net::ReceivedGameEvent e;
    while (network.readGameEvent(m_cursor, e)) {
        if (e.eventId != net::kEventDestructibleBroken) continue;
        const auto& f = e.payload.fields;
        const glm::vec3 point(f[0].f[0], f[0].f[1], f[0].f[2]);
        const glm::vec3 direction(f[1].f[0], f[1].f[1], f[1].f[2]);
        const glm::vec3 position(f[2].f[0], f[2].f[1], f[2].f[2]);
        Entity prop = game.world.alive(e.subjectEntity) && game.world.has<Destructible>(e.subjectEntity)
                          ? e.subjectEntity
                          : kNullEntity;
        if (!prop.valid()) {
            // A prop that isn't a network object: the one standing where the host's stood.
            float best = 0.05f;
            game.world.each<const Destructible>([&](Entity c, const Destructible&) {
                const float d = glm::length(glm::vec3(worldMatrix(game.world, c)[3]) - position);
                if (d < best) {
                    best = d;
                    prop = c;
                }
            });
        }
        if (!prop.valid()) continue;
        if (Destructible* d = game.world.get<Destructible>(prop)) d->broken = true;   // a client's copy
        show(game, prop, point, direction, e.sequence);
    }
    const size_t before = m_hidden.size();
    hideBroken(game.world);   // breaks a snapshot told a client about
    if (m_hidden.size() != before) game.physics().synchronize();
    showStages(game.world);
    movePieces(game);
}

// DS3: an unbroken prop's ModelRenderer shows its stage's model. The intact model is kept
// per prop so a load back to stage 0 shows it again.
void DestructibleWorld::showStages(World& world) {
    world.each<const Destructible, ModelRenderer>([&](Entity e, const Destructible& d, ModelRenderer& r) {
        if (d.broken) return;
        auto intact = std::find_if(m_intact.begin(), m_intact.end(), [&](const auto& p) { return p.first == e; });
        if (d.stage <= 0 && intact == m_intact.end()) return;
        if (intact == m_intact.end()) {
            m_intact.emplace_back(e, r.model);
            intact = m_intact.end() - 1;
        }
        const ModelHandle* stage[3] = {&d.stage1Model, &d.stage2Model, &d.stage3Model};
        const ModelHandle want =
            d.stage >= 1 && d.stage <= 3 && stage[d.stage - 1]->valid() ? *stage[d.stage - 1] : intact->second;
        if (r.model.id != want.id) r.model = want;
    });
}

void DestructibleWorld::show(
    GameContext& game, Entity prop, const glm::vec3& point, const glm::vec3& direction, uint64_t seed) {
    World& world = game.world;
    if (std::find(m_hidden.begin(), m_hidden.end(), prop) == m_hidden.end()) {
        hideProp(world, prop);
        m_hidden.push_back(prop);
        game.physics().synchronize();
    }
    ++m_breaksShown;
    const Destructible d = *world.get<Destructible>(prop);
    const glm::mat4 propMatrix = worldMatrix(world, prop);
    const glm::vec3 centre(propMatrix[3]);
    // The break's effect and sound at the prop's centre; with neither, the surface's impact.
    if (!d.effect.empty()) game.effects().play(d.effect, centre, glm::quat(1, 0, 0, 0), 1.0f);
    if (!d.sound.empty()) game.audio().playAt(d.sound, centre, {.volume = 0.7f, .maxDistance = 40.0f});
    if (!d.surface.empty() && d.effect.empty() && d.sound.empty())
        spawnImpact(
            game, point, direction.x || direction.y || direction.z ? -direction : glm::vec3(0, 1, 0), d.surface);

    const Assets* assets = m_assets;
    CosmeticPhysics* cosmetic = game.physics().cosmetic();
    if (!cosmetic || !assets || !d.pieces.valid()) return;   // cosmetic_bodies 0: no pieces
    const auto model = assets->model(d.pieces);
    if (!model) return;
    uint64_t state = seed * 0x100000001b3ull + 0x5bd1e995ull;   // the event's sequence: the same on every peer
    for (const PieceSource& p : pieceSources(model->data, d.maxPieces)) {
        if (p.meshes.back() >= model->meshes.size()) continue;
        const Transform place = Transform::fromMatrix(propMatrix * p.local);
        const glm::vec3 scale = glm::abs(place.scale);
        const glm::vec3 bodyCentre = place.position + place.rotation * (scale * p.centre);
        glm::vec3 away = bodyCentre - point;
        away = glm::length(away) > 1e-4f ? glm::normalize(away) : glm::vec3(0, 1, 0);
        CosmeticBody body;
        body.shape.shape = Collider::Shape::Box;
        body.shape.halfExtents = glm::max(scale * p.half, glm::vec3(0.005f));
        body.position = bodyCentre;
        body.rotation = place.rotation;
        body.linearVelocity = away * d.impulse + direction * d.impulse * 0.5f;
        body.angularVelocity = glm::vec3(unit(state), unit(state), unit(state)) * 4.0f;
        body.mass = std::max(
            0.05f, 8.0f * body.shape.halfExtents.x * body.shape.halfExtents.y * body.shape.halfExtents.z * 600.0f);
        body.lifetime = d.pieceLifetime;
        const CosmeticId id = cosmetic->add(body);
        if (!id) continue;
        for (uint32_t m : p.meshes) {   // every mesh of the piece follows the one body
            const Entity piece = world.create();
            world.add<Transform>(piece, place);
            MeshRenderer mesh;
            mesh.mesh = model->meshes[m];
            const uint32_t material = model->data.meshes[m].material;
            if (material < model->data.materials.size()) {
                const ModelMaterial& mat = model->data.materials[material];
                mesh.tint = mat.baseColor;
                if (mat.baseColorTexture >= 0 && size_t(mat.baseColorTexture) < model->textures.size())
                    mesh.texture = model->textures[size_t(mat.baseColorTexture)];
            }
            world.add<MeshRenderer>(piece, mesh);
            world.add<DestructiblePiece>(piece, {id, -(scale * p.centre)});
            ++m_pieces;
        }
    }
}

void DestructibleWorld::movePieces(GameContext& game) {
    if (!m_pieces) return;
    const CosmeticPhysics* cosmetic = game.physics().cosmetic();
    std::vector<Entity> gone;
    game.world.each<DestructiblePiece, Transform>([&](Entity e, DestructiblePiece& piece, Transform& t) {
        glm::vec3 p;
        glm::quat q;
        if (!cosmetic || !piece.body || !cosmetic->pose(piece.body, p, q)) {
            gone.push_back(e);
            return;
        }
        t.rotation = q;
        t.position = p + q * piece.offset;
    });
    for (Entity e : gone) game.world.destroy(e);
    m_pieces -= uint32_t(std::min<size_t>(gone.size(), m_pieces));
}

uint32_t destructiblePieceCount(const Assets* assets, const Destructible& d) {
    if (!assets || !d.pieces.valid()) return 0;
    const auto model = assets->model(d.pieces);
    if (!model) return 0;
    return uint32_t(pieceSources(model->data, d.maxPieces).size());
}

void checkDestructible(
    const World& world, const Assets* assets, Entity e, const std::string& file, const std::string& object,
    std::vector<Diagnostic>& problems) {
    const Destructible* d = world.get<Destructible>(e);
    if (!d) return;
    auto add = [&](const char* code, DiagnosticSeverity severity, std::string message) {
        Diagnostic p;
        p.code = code;
        p.severity = severity;
        p.file = file;
        p.object = object;
        p.message = "entity '" + object + "': " + std::move(message);
        problems.push_back(std::move(p));
    };
    if (d->maxPieces < 1 || d->maxPieces > 128)
        add("DestructibleMaxPieces", DiagnosticSeverity::Error, "Destructible.max_pieces must be 1 to 128");
    if (assets) {
        const auto model = d->pieces.valid() ? assets->model(d->pieces) : nullptr;
        if (!model || pieceSources(model->data, 128).size() < 2)
            add("DestructibleNoPieces", DiagnosticSeverity::Warning,
                "Destructible.pieces is empty or has one piece: nothing to break into");
    }
    // DS3: stages in order, each with its model, and a ModelRenderer to show them on.
    const float below[3] = {d->stage1Below, d->stage2Below, d->stage3Below};
    const ModelHandle* stageModel[3] = {&d->stage1Model, &d->stage2Model, &d->stage3Model};
    float previous = std::numeric_limits<float>::max();
    bool anyStage = false;
    for (int i = 0; i < 3; ++i) {
        const std::string n = "stage" + std::to_string(i + 1);
        if (below[i] > 0 && !stageModel[i]->valid())
            add("DestructibleStageModel", DiagnosticSeverity::Error,
                "Destructible." + n + "_below is set but " + n + "_model isn't");
        if (below[i] <= 0 && stageModel[i]->valid())
            add("DestructibleStageModel", DiagnosticSeverity::Warning,
                "Destructible." + n + "_model is set but " + n + "_below is 0, so it never shows");
        if (below[i] <= 0) continue;
        anyStage = true;
        if (below[i] >= previous)
            add("DestructibleStageOrder", DiagnosticSeverity::Error,
                "Destructible stage thresholds must go down from stage 1 to stage 3");
        if (below[i] >= d->health && i == 0 && !d->broken && d->stage == 0)
            add("DestructibleStageOrder", DiagnosticSeverity::Warning,
                "Destructible." + n + "_below is at or above its health: it shows from the first hit");
        previous = below[i];
    }
    if (anyStage && !world.has<ModelRenderer>(e))
        add("DestructibleStageModel", DiagnosticSeverity::Error,
            "a Destructible with damage stages needs a ModelRenderer on the same entity to show them");
    const Collider* collider = world.get<Collider>(e);
    if (!collider)
        add("DestructibleNoCollider", DiagnosticSeverity::Error,
            "a Destructible needs a Collider (shots and damage find it through physics)");
    const RigidBody* body = world.get<RigidBody>(e);
    const bool isStatic = collider && (!body || body->motion == RigidBody::Motion::Static);
    const NavModifier* nav = world.get<NavModifier>(e);
    if (isStatic && (!nav || nav->mode != NavModifier::Mode::Ignore))
        add("DestructibleNavigation", DiagnosticSeverity::Error,
            "a static Destructible needs NavModifier mode Ignore: the navigation mesh can't change when it breaks");
}

}   // namespace shockwave
