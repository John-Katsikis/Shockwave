#include <GameFramework/CosmeticRagdollPhysics.h>

namespace shockwave {

uint32_t CosmeticRagdollPhysics::addBody(const RagdollBodyDesc& body) {
    CosmeticPhysics* cosmetic = m_cosmetic();
    if (!cosmetic) return 0;
    CosmeticBody b;
    b.shape.shape = body.shape;
    b.shape.radius = body.radius;
    b.shape.halfHeight = body.halfHeight;
    b.shape.halfExtents = body.halfExtents;
    b.mass = body.mass;
    b.position = body.position;
    b.rotation = body.rotation;
    b.linearVelocity = body.linearVelocity;
    b.angularVelocity = body.angularVelocity;
    b.group = body.group;
    b.lifetime = 0;   // until the ragdoll ends
    b.friction = 0.8f;
    b.restitution = 0.0f;
    b.linearDamping = 0.1f;
    b.angularDamping = 0.3f;
    return cosmetic->add(b);
}

void CosmeticRagdollPhysics::removeBody(uint32_t body) {
    if (CosmeticPhysics* cosmetic = m_cosmetic()) cosmetic->remove(body);
}

bool CosmeticRagdollPhysics::pose(uint32_t body, glm::vec3& position, glm::quat& rotation) const {
    const CosmeticPhysics* cosmetic = m_cosmetic();
    return cosmetic && cosmetic->pose(body, position, rotation);
}

bool CosmeticRagdollPhysics::addImpulse(uint32_t body, const glm::vec3& impulse, const glm::vec3& worldPoint) {
    CosmeticPhysics* cosmetic = m_cosmetic();
    return cosmetic && cosmetic->addImpulse(body, impulse, worldPoint);
}

uint32_t CosmeticRagdollPhysics::addSwingTwist(
    uint32_t parent, uint32_t child, const glm::vec3& anchor, const glm::vec3& twistAxis, float swingDegrees,
    float twistDegrees) {
    CosmeticPhysics* cosmetic = m_cosmetic();
    return cosmetic ? cosmetic->addSwingTwist(parent, child, anchor, twistAxis, swingDegrees, twistDegrees) : 0;
}

uint32_t CosmeticRagdollPhysics::addHinge(
    uint32_t parent, uint32_t child, const glm::vec3& anchor, const glm::vec3& axis, float minDegrees,
    float maxDegrees) {
    CosmeticPhysics* cosmetic = m_cosmetic();
    return cosmetic ? cosmetic->addHinge(parent, child, anchor, axis, minDegrees, maxDegrees) : 0;
}

}   // namespace shockwave
