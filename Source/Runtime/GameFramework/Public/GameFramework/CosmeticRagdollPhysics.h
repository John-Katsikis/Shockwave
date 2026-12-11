#pragma once

// Ragdolls (AN5) on the cosmetic physics (PX1): the RagdollPhysics a Play session gives its
// AnimationWorld. Looks the cosmetic system up on every call, since loading a save replaces
// the physics world; with cosmetic physics off every call does nothing.

#include <Animation/Ragdoll.h>
#include <Physics/CosmeticPhysics.h>

#include <functional>

namespace shockwave {

class CosmeticRagdollPhysics final : public RagdollPhysics {
public:
    explicit CosmeticRagdollPhysics(std::function<CosmeticPhysics*()> cosmetic) : m_cosmetic(std::move(cosmetic)) {}

    uint32_t addBody(const RagdollBodyDesc& body) override;
    void removeBody(uint32_t body) override;
    bool pose(uint32_t body, glm::vec3& position, glm::quat& rotation) const override;
    bool addImpulse(uint32_t body, const glm::vec3& impulse, const glm::vec3& worldPoint) override;
    uint32_t addSwingTwist(
        uint32_t parent, uint32_t child, const glm::vec3& anchor, const glm::vec3& twistAxis, float swingDegrees,
        float twistDegrees) override;
    uint32_t addHinge(
        uint32_t parent, uint32_t child, const glm::vec3& anchor, const glm::vec3& axis, float minDegrees,
        float maxDegrees) override;

private:
    std::function<CosmeticPhysics*()> m_cosmetic;
};

}   // namespace shockwave
