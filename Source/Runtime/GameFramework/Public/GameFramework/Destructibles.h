#pragma once

// Destructible props (DS2, docs/Destruction.md). Damage is the game's call and only counts
// where the game has authority; a prop that breaks turns its collider off, hides, and sends
// engine.destructible_broken. Every machine shows the break from that event: the fractured
// model's largest pieces fly off as cosmetic bodies (PX1), with the prop's effect and sound.
// Gameplay only ever sees Destructible::broken.
//
//     if (damageDestructible(game, hit->entity, 25.0f, hit->point, direction)) ...   // it broke
//
// Off switches: Destructible::enabled per prop; cosmetic_bodies 0 still breaks props, with
// no pieces.

#include <Assets/Model.h>
#include <Engine/Subsystem.h>
#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <glm/vec3.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace shockwave {

class Assets;
struct GameContext;

// Lowers the prop's health by amount; at 0 it breaks. Only where the game has authority
// (offline and the host); a client's call does nothing. True when this call broke it.
bool damageDestructible(
    GameContext& game, Entity prop, float amount, const glm::vec3& point, const glm::vec3& direction);
// Breaks it now, whatever its health (the editor's "Break (preview)", a scripted collapse).
// Authority only. True when it broke.
bool breakDestructible(GameContext& game, Entity prop, const glm::vec3& point, const glm::vec3& direction);

// What a Play session keeps for destructibles: it shows breaks from the events, keeps
// broken props hidden (a load, a snapshot) and moves pieces with their bodies. PlaySession
// owns one and ticks it after the game's fixed update.
class DestructibleWorld final : public Subsystem {
public:
    explicit DestructibleWorld(const Assets* assets) : m_assets(assets) {}   // pieces' models; null: none
    void begin(GameContext& game);   // from now on: hides props already broken
    void fixedTick(GameContext& game);
    void afterLoad(GameContext& game);   // a load shows no pieces
    uint32_t pieces() const { return m_pieces; }   // piece entities alive
    uint32_t breaksShown() const { return m_breaksShown; }

private:
    void show(GameContext& game, Entity prop, const glm::vec3& point, const glm::vec3& direction, uint64_t seed);
    void hideBroken(World& world);
    void showStages(World& world);
    void movePieces(GameContext& game);

    const Assets* m_assets = nullptr;
    uint64_t m_cursor = 0;
    uint32_t m_pieces = 0, m_breaksShown = 0;
    std::vector<Entity> m_hidden;   // broken props already hidden here
    std::vector<std::pair<Entity, ModelHandle>> m_intact;   // DS3: each staged prop's own model
};

// --check's rules for one entity with a Destructible: pieces (none or one piece: a warning),
// max_pieces 1..128, a Collider, and NavModifier Ignore on a static collider (an error: the
// navigation mesh can't change at run time). object names the entity in problems.
void checkDestructible(
    const World& world, const Assets* assets, Entity e, const std::string& file, const std::string& object,
    std::vector<Diagnostic>& problems);

// The damage stage (DS3) its health reaches now: the last stage with a model whose
// threshold health is below, else 0.
int destructibleStage(const struct Destructible& d);

// How many pieces a model gives (its nodes with meshes, capped at maxPieces); 0 without one.
uint32_t destructiblePieceCount(const Assets* assets, const struct Destructible& d);

}   // namespace shockwave
