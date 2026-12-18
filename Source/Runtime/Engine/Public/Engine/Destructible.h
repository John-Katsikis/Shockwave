#pragma once

// Destructible props (DS2, docs/Destruction.md): a crate, a window or a barrel that breaks
// into pieces when damaged. Gameplay sees one fact, broken; the pieces are cosmetic (PX1).
// The work is in GameFramework/Destructibles.h; these are the saved components.

#include <Assets/Model.h>

#include <cstdint>
#include <string>

namespace shockwave {

struct Destructible {
    float health = 50.0f;   // damage it takes before breaking
    ModelHandle pieces{};   // the fractured model: each node with meshes is one piece
    float impulse = 3.0f;   // metres per second given to pieces, away from the hit
    float pieceLifetime = 10.0f;   // seconds
    int maxPieces = 24;   // the largest pieces are kept; the rest aren't spawned (1..128)
    std::string surface;   // its surface's impact at the break (DS1); empty: the hit's
    std::string effect, sound;   // played once at its centre when it breaks (Content paths)
    bool broken = false;   // saved and replicated: a broken prop stays gone
    // Damage stages (DS3): when health drops below a stage's threshold, the prop's
    // ModelRenderer shows that stage's model (cracked glass, a dented barrel). A stage with
    // no model or a threshold of 0 is unused; thresholds go down from stage 1 to 3.
    float stage1Below = 0.0f, stage2Below = 0.0f, stage3Below = 0.0f;
    ModelHandle stage1Model{}, stage2Model{}, stage3Model{};
    int stage = 0;   // saved and replicated: the stage shown, 0 (intact) to 3
    bool enabled = true;   // false: damage does nothing
};

// A piece of a broken Destructible: a runtime entity that follows a cosmetic body. Saved
// only so a loaded game can find and remove pieces (a load shows no pieces).
struct DestructiblePiece {
    uint32_t body = 0;   // runtime: the CosmeticId it follows; 0 once it's gone
    glm::vec3 offset{0.0f};   // runtime: from the body's centre to the entity's origin, body space
};

}   // namespace shockwave
