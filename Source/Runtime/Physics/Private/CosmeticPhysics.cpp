// Presentation physics (PX1): a second, single-threaded Jolt system for bodies that only look
// physical. See CosmeticPhysics.h. The static mirror is fed by PhysicsWorld through
// CosmeticPhysicsMirror.h.
#include <Physics/CosmeticPhysics.h>

#include "CosmeticPhysicsMirror.h"
#include "JoltRuntime.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace shockwave {
namespace {

JPH::Vec3 vec(const glm::vec3& v) { return {v.x, v.y, v.z}; }
glm::vec3 vec(JPH::Vec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
JPH::Quat quat(const glm::quat& q) { return {q.x, q.y, q.z, q.w}; }
glm::quat quat(JPH::QuatArg q) { return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}; }
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(const glm::quat& q) {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w) &&
           glm::dot(q, q) > 1e-12f;
}
glm::vec3 perpendicular(const glm::vec3& axis) {
    const glm::vec3 other = std::abs(axis.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    return glm::normalize(glm::cross(axis, other));
}

constexpr JPH::ObjectLayer kStatic = 0, kMoving = 1;
class Layers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(JPH::uint8(layer));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer.GetValue() == 0 ? "CosmeticStatic" : "CosmeticMoving";
    }
#endif
};
class BroadFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer object, JPH::BroadPhaseLayer broad) const override {
        return object != kStatic || broad.GetValue() != kStatic;
    }
};
class PairFilter final : public JPH::ObjectLayerPairFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return a != kStatic || b != kStatic; }
};

// Ids: the slot index in the low 12 bits (budget <= 4096), a generation above, so an id of a
// removed body never names the body that later takes its slot.
constexpr uint32_t kIndexBits = 12, kIndexMask = (1u << kIndexBits) - 1;
constexpr uint32_t kMaxBudget = 4096;
constexpr uint32_t kMaxStatics = 16384;   // the gameplay system's default body capacity

}   // namespace

struct CosmeticPhysics::Impl {
    struct Slot {
        JPH::BodyID body;
        uint32_t generation = 0;
        float lifetime = 0;   // seconds left; <= 0 until removed
        bool used = false;
        std::vector<CosmeticJointId> joints;
    };
    struct Joint {
        JPH::Ref<JPH::TwoBodyConstraint> constraint;
        CosmeticId parent = 0, child = 0;
        bool hinge = false;
    };
    struct Mirror {
        JPH::BodyID body;
        const JPH::Shape* shape = nullptr;
        JPH::Vec3 position;
        JPH::Quat rotation;
        float friction = 0, restitution = 0;
        bool seen = false;
    };

    uint32_t budget;
    Layers layers;
    BroadFilter broadFilter;
    PairFilter pairFilter;
    JPH::TempAllocatorImplWithMallocFallback temporary{4 * 1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;
    JPH::Ref<JPH::GroupFilterTable> groups = new JPH::GroupFilterTable(1);
    std::vector<Slot> slots;
    std::vector<uint32_t> freeSlots;
    uint32_t live = 0;
    std::unordered_map<CosmeticJointId, Joint> joints;
    CosmeticJointId nextJoint = 1;
    std::unordered_map<uint64_t, Mirror> mirrors;

    explicit Impl(uint32_t b) : budget(b) {
        ensureJoltRuntime();
        system.Init(budget + kMaxStatics, 0, 4 * budget + 1024, 4 * budget + 1024, layers, broadFilter, pairFilter);
        slots.resize(budget);
        for (uint32_t i = budget; i > 0; --i) freeSlots.push_back(i - 1);
    }
    ~Impl() {
        for (auto& [id, joint] : joints) system.RemoveConstraint(joint.constraint);
        joints.clear();
        auto& bi = system.GetBodyInterface();
        for (Slot& s : slots)
            if (s.used) {
                bi.RemoveBody(s.body);
                bi.DestroyBody(s.body);
            }
        for (auto& [key, mirror] : mirrors) {
            bi.RemoveBody(mirror.body);
            bi.DestroyBody(mirror.body);
        }
    }

    static CosmeticId idOf(uint32_t index, uint32_t generation) { return generation << kIndexBits | index; }
    Slot* find(CosmeticId id) {
        if (!id) return nullptr;
        const uint32_t index = id & kIndexMask;
        if (index >= slots.size()) return nullptr;
        Slot& s = slots[index];
        return s.used && idOf(index, s.generation) == id ? &s : nullptr;
    }
    const Slot* find(CosmeticId id) const { return const_cast<Impl*>(this)->find(id); }
    Joint* findJoint(CosmeticJointId id) {
        auto it = joints.find(id);
        return it == joints.end() ? nullptr : &it->second;
    }

    void removeJoint(CosmeticJointId id) {
        auto it = joints.find(id);
        if (it == joints.end()) return;
        system.RemoveConstraint(it->second.constraint);
        for (CosmeticId body : {it->second.parent, it->second.child})
            if (Slot* s = find(body)) std::erase(s->joints, id);
        joints.erase(it);
    }
    void remove(CosmeticId id) {
        Slot* s = find(id);
        if (!s) return;
        const std::vector<CosmeticJointId> attached = s->joints;
        for (CosmeticJointId j : attached) removeJoint(j);
        auto& bi = system.GetBodyInterface();
        bi.RemoveBody(s->body);
        bi.DestroyBody(s->body);
        s->body = JPH::BodyID();
        s->used = false;
        s->joints.clear();
        freeSlots.push_back(id & kIndexMask);
        --live;
    }
    // The body with the least lifetime left, among those that expire; 0 when every body lives
    // until removed.
    CosmeticId evictable() const {
        CosmeticId best = 0;
        float least = std::numeric_limits<float>::max();
        for (uint32_t i = 0; i < slots.size(); ++i) {
            const Slot& s = slots[i];
            if (s.used && s.lifetime > 0 && s.lifetime < least) {
                least = s.lifetime;
                best = idOf(i, s.generation);
            }
        }
        return best;
    }

    JPH::RefConst<JPH::Shape> shape(const CosmeticShape& c) {
        switch (c.shape) {
        case Collider::Shape::Sphere:
            if (!(c.radius > 0) || !std::isfinite(c.radius)) return nullptr;
            return new JPH::SphereShape(c.radius);
        case Collider::Shape::Capsule:
            if (!(c.radius > 0) || !(c.halfHeight > 0) || !std::isfinite(c.radius) || !std::isfinite(c.halfHeight))
                return nullptr;
            return new JPH::CapsuleShape(c.halfHeight, c.radius);
        case Collider::Shape::Box: {
            if (!finite(c.halfExtents) || c.halfExtents.x <= 0 || c.halfExtents.y <= 0 || c.halfExtents.z <= 0)
                return nullptr;
            const float smallest = std::min({c.halfExtents.x, c.halfExtents.y, c.halfExtents.z});
            return new JPH::BoxShape(vec(c.halfExtents), std::min(JPH::cDefaultConvexRadius, smallest * 0.5f));
        }
        default: return nullptr;
        }
    }

    CosmeticId add(const CosmeticBody& b) {
        if (!finite(b.position) || !finite(b.rotation) || !finite(b.linearVelocity) || !finite(b.angularVelocity) ||
            !std::isfinite(b.mass) || b.mass <= 0 || !std::isfinite(b.friction) || b.friction < 0 ||
            !std::isfinite(b.restitution) || b.restitution < 0 || b.restitution > 1 ||
            !std::isfinite(b.linearDamping) || b.linearDamping < 0 || !std::isfinite(b.angularDamping) ||
            b.angularDamping < 0 || !std::isfinite(b.lifetime))
            return 0;
        JPH::RefConst<JPH::Shape> s = shape(b.shape);
        if (!s) return 0;
        if (freeSlots.empty()) {
            const CosmeticId victim = evictable();
            if (!victim) return 0;
            remove(victim);
        }
        JPH::BodyCreationSettings settings(
            s, vec(b.position), quat(glm::normalize(b.rotation)), JPH::EMotionType::Dynamic, kMoving);
        settings.mFriction = b.friction;
        settings.mRestitution = b.restitution;
        settings.mLinearDamping = b.linearDamping;
        settings.mAngularDamping = b.angularDamping;
        settings.mLinearVelocity = vec(b.linearVelocity);
        settings.mAngularVelocity = vec(b.angularVelocity);
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = b.mass;
        if (b.group) settings.mCollisionGroup = JPH::CollisionGroup(groups, b.group, 0);
        const JPH::BodyID body = system.GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::Activate);
        if (body.IsInvalid()) return 0;
        const uint32_t index = freeSlots.back();
        freeSlots.pop_back();
        Slot& slot = slots[index];
        slot.body = body;
        slot.generation = (slot.generation + 1) & ((1u << (32 - kIndexBits)) - 1);
        if (!slot.generation) slot.generation = 1;
        slot.lifetime = b.lifetime;
        slot.used = true;
        slot.joints.clear();
        ++live;
        return idOf(index, slot.generation);
    }

    CosmeticJointId
    addJoint(CosmeticId parent, CosmeticId child, JPH::TwoBodyConstraintSettings& settings, bool hinge) {
        Slot* a = find(parent);
        Slot* b = find(child);
        if (!a || !b || a == b) return 0;
        const std::array<JPH::BodyID, 2> ids{a->body, b->body};
        JPH::BodyLockMultiWrite lock(system.GetBodyLockInterface(), ids.data(), 2);
        JPH::Body* bodyA = lock.GetBody(0);
        JPH::Body* bodyB = lock.GetBody(1);
        if (!bodyA || !bodyB) return 0;
        JPH::Ref<JPH::TwoBodyConstraint> constraint = settings.Create(*bodyA, *bodyB);
        if (!constraint) return 0;
        system.AddConstraint(constraint);
        const CosmeticJointId id = nextJoint++;
        if (!nextJoint) nextJoint = 1;
        joints[id] = Joint{constraint, parent, child, hinge};
        a->joints.push_back(id);
        b->joints.push_back(id);
        return id;
    }

    void mirror(
        uint64_t key, const JPH::Shape* s, JPH::Vec3 position, JPH::Quat rotation, float friction, float restitution) {
        auto& bi = system.GetBodyInterface();
        auto it = mirrors.find(key);
        if (it != mirrors.end() && it->second.shape != s) {
            bi.RemoveBody(it->second.body);
            bi.DestroyBody(it->second.body);
            mirrors.erase(it);
            it = mirrors.end();
        }
        if (it == mirrors.end()) {
            if (mirrors.size() >= kMaxStatics) return;
            JPH::BodyCreationSettings settings(s, position, rotation, JPH::EMotionType::Static, kStatic);
            settings.mFriction = friction;
            settings.mRestitution = restitution;
            const JPH::BodyID body = bi.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
            if (body.IsInvalid()) return;
            it = mirrors.emplace(key, Mirror{body, s, position, rotation, friction, restitution}).first;
        } else if (!(it->second.position == position) || !(it->second.rotation == rotation)) {
            bi.SetPositionAndRotation(it->second.body, position, rotation, JPH::EActivation::Activate);
            it->second.position = position;
            it->second.rotation = rotation;
        }
        if (it->second.friction != friction || it->second.restitution != restitution) {
            bi.SetFriction(it->second.body, friction);
            bi.SetRestitution(it->second.body, restitution);
            it->second.friction = friction;
            it->second.restitution = restitution;
        }
        it->second.seen = true;
    }
    void endMirror() {
        auto& bi = system.GetBodyInterface();
        bool removed = false;
        for (auto it = mirrors.begin(); it != mirrors.end();) {
            if (!it->second.seen) {
                bi.RemoveBody(it->second.body);
                bi.DestroyBody(it->second.body);
                it = mirrors.erase(it);
                removed = true;
            } else {
                it->second.seen = false;
                ++it;
            }
        }
        // Bodies resting on a removed static fall: wake them.
        if (removed)
            for (const Slot& s : slots)
                if (s.used) bi.ActivateBody(s.body);
    }
};

struct CosmeticMirrorAccess {
    static CosmeticPhysics::Impl& of(CosmeticPhysics& cosmetic) { return *cosmetic.m; }
};

void cosmeticMirrorStatic(
    CosmeticPhysics& cosmetic, uint64_t key, const JPH::Shape* shape, JPH::Vec3 position, JPH::Quat rotation,
    float friction, float restitution) {
    CosmeticMirrorAccess::of(cosmetic).mirror(key, shape, position, rotation, friction, restitution);
}
void cosmeticEndMirror(CosmeticPhysics& cosmetic) { CosmeticMirrorAccess::of(cosmetic).endMirror(); }

CosmeticPhysics::CosmeticPhysics(uint32_t budget) {
    if (budget == 0 || budget > kMaxBudget) throw std::invalid_argument("Cosmetic body budget must be 1..4096");
    m = std::make_unique<Impl>(budget);
}
CosmeticPhysics::~CosmeticPhysics() = default;

CosmeticId CosmeticPhysics::add(const CosmeticBody& body) { return m->add(body); }
void CosmeticPhysics::remove(CosmeticId id) { m->remove(id); }
bool CosmeticPhysics::alive(CosmeticId id) const { return m->find(id) != nullptr; }

bool CosmeticPhysics::pose(CosmeticId id, glm::vec3& position, glm::quat& rotation) const {
    const Impl::Slot* s = m->find(id);
    if (!s) return false;
    JPH::RVec3 p;
    JPH::Quat q;
    m->system.GetBodyInterface().GetPositionAndRotation(s->body, p, q);
    position = vec(JPH::Vec3(p));
    rotation = quat(q);
    return true;
}

bool CosmeticPhysics::state(CosmeticId id, CosmeticBodyState& out) const {
    const Impl::Slot* s = m->find(id);
    if (!s) return false;
    const auto& bi = m->system.GetBodyInterface();
    JPH::RVec3 p;
    JPH::Quat q;
    bi.GetPositionAndRotation(s->body, p, q);
    out.position = vec(JPH::Vec3(p));
    out.rotation = quat(q);
    out.linearVelocity = vec(bi.GetLinearVelocity(s->body));
    out.angularVelocity = vec(bi.GetAngularVelocity(s->body));
    out.awake = bi.IsActive(s->body);
    out.lifetime = s->lifetime;
    return true;
}

bool CosmeticPhysics::addImpulse(CosmeticId id, const glm::vec3& impulse) {
    const Impl::Slot* s = m->find(id);
    if (!s || !finite(impulse)) return false;
    m->system.GetBodyInterface().AddImpulse(s->body, vec(impulse));
    return true;
}

bool CosmeticPhysics::addImpulse(CosmeticId id, const glm::vec3& impulse, const glm::vec3& worldPoint) {
    const Impl::Slot* s = m->find(id);
    if (!s || !finite(impulse) || !finite(worldPoint)) return false;
    m->system.GetBodyInterface().AddImpulse(s->body, vec(impulse), JPH::RVec3(vec(worldPoint)));
    return true;
}

bool CosmeticPhysics::addAngularImpulse(CosmeticId id, const glm::vec3& impulse) {
    const Impl::Slot* s = m->find(id);
    if (!s || !finite(impulse)) return false;
    m->system.GetBodyInterface().AddAngularImpulse(s->body, vec(impulse));
    return true;
}

bool CosmeticPhysics::setState(CosmeticId id, const CosmeticBodyState& state) {
    Impl::Slot* s = m->find(id);
    if (!s || !finite(state.position) || !finite(state.rotation) || !finite(state.linearVelocity) ||
        !finite(state.angularVelocity))
        return false;
    auto& bi = m->system.GetBodyInterface();
    bi.SetPositionRotationAndVelocity(
        s->body, JPH::RVec3(vec(state.position)), quat(glm::normalize(state.rotation)), vec(state.linearVelocity),
        vec(state.angularVelocity));
    bi.ActivateBody(s->body);
    return true;
}

CosmeticJointId CosmeticPhysics::addSwingTwist(
    CosmeticId parent, CosmeticId child, const glm::vec3& worldAnchor, const glm::vec3& twistAxis, float swingDegrees,
    float twistDegrees) {
    if (!finite(worldAnchor) || !finite(twistAxis) || glm::length(twistAxis) < 1e-6f || !std::isfinite(swingDegrees) ||
        !std::isfinite(twistDegrees) || swingDegrees < 0 || twistDegrees < 0)
        return 0;
    const glm::vec3 axis = glm::normalize(twistAxis), plane = perpendicular(axis);
    JPH::SwingTwistConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    settings.mPosition1 = settings.mPosition2 = JPH::RVec3(vec(worldAnchor));
    settings.mTwistAxis1 = settings.mTwistAxis2 = vec(axis);
    settings.mPlaneAxis1 = settings.mPlaneAxis2 = vec(plane);
    settings.mNormalHalfConeAngle = settings.mPlaneHalfConeAngle = glm::radians(std::min(swingDegrees, 179.0f));
    settings.mTwistMinAngle = -glm::radians(std::min(twistDegrees, 179.0f));
    settings.mTwistMaxAngle = glm::radians(std::min(twistDegrees, 179.0f));
    return m->addJoint(parent, child, settings, false);
}

CosmeticJointId CosmeticPhysics::addHinge(
    CosmeticId parent, CosmeticId child, const glm::vec3& worldAnchor, const glm::vec3& axis, float minDegrees,
    float maxDegrees) {
    if (!finite(worldAnchor) || !finite(axis) || glm::length(axis) < 1e-6f || !std::isfinite(minDegrees) ||
        !std::isfinite(maxDegrees) || minDegrees > maxDegrees)
        return 0;
    const glm::vec3 hinge = glm::normalize(axis), normal = perpendicular(hinge);
    JPH::HingeConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    settings.mPoint1 = settings.mPoint2 = JPH::RVec3(vec(worldAnchor));
    settings.mHingeAxis1 = settings.mHingeAxis2 = vec(hinge);
    settings.mNormalAxis1 = settings.mNormalAxis2 = vec(normal);
    settings.mLimitsMin = glm::radians(std::clamp(minDegrees, -179.0f, 179.0f));
    settings.mLimitsMax = glm::radians(std::clamp(maxDegrees, -179.0f, 179.0f));
    return m->addJoint(parent, child, settings, true);
}

void CosmeticPhysics::removeJoint(CosmeticJointId joint) { m->removeJoint(joint); }
bool CosmeticPhysics::jointAlive(CosmeticJointId joint) const { return m->joints.contains(joint); }

bool CosmeticPhysics::setJointTarget(CosmeticJointId id, const glm::quat& relativeRotation, float strength) {
    Impl::Joint* joint = m->findJoint(id);
    if (!joint || !finite(relativeRotation) || !std::isfinite(strength) || strength < 0) return false;
    glm::quat target = glm::normalize(relativeRotation);
    if (target.w < 0) target = -target;   // q and -q are one rotation: keep the angle within +-pi
    if (joint->hinge) {
        auto* hinge = static_cast<JPH::HingeConstraint*>(joint->constraint.GetPtr());
        hinge->GetMotorSettings().mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, 10, 1);
        hinge->GetMotorSettings().SetTorqueLimit(strength);
        hinge->SetMotorState(JPH::EMotorState::Position);
        hinge->SetTargetAngle(2.0f * std::atan2(target.x, target.w));
    } else {
        auto* swing = static_cast<JPH::SwingTwistConstraint*>(joint->constraint.GetPtr());
        for (JPH::MotorSettings* settings : {&swing->GetSwingMotorSettings(), &swing->GetTwistMotorSettings()}) {
            settings->mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, 10, 1);
            settings->SetTorqueLimit(strength);
        }
        swing->SetSwingMotorState(JPH::EMotorState::Position);
        swing->SetTwistMotorState(JPH::EMotorState::Position);
        swing->SetTargetOrientationCS(quat(target));
    }
    for (CosmeticId body : {joint->parent, joint->child})
        if (const Impl::Slot* s = m->find(body)) m->system.GetBodyInterface().ActivateBody(s->body);
    return true;
}

bool CosmeticPhysics::setJointMotorOff(CosmeticJointId id) {
    Impl::Joint* joint = m->findJoint(id);
    if (!joint) return false;
    if (joint->hinge)
        static_cast<JPH::HingeConstraint*>(joint->constraint.GetPtr())->SetMotorState(JPH::EMotorState::Off);
    else {
        auto* swing = static_cast<JPH::SwingTwistConstraint*>(joint->constraint.GetPtr());
        swing->SetSwingMotorState(JPH::EMotorState::Off);
        swing->SetTwistMotorState(JPH::EMotorState::Off);
    }
    return true;
}

bool CosmeticPhysics::jointRotation(CosmeticJointId id, glm::quat& relativeRotation) const {
    auto it = m->joints.find(id);
    if (it == m->joints.end()) return false;
    const Impl::Joint& joint = it->second;
    if (joint.hinge) {
        const float angle = static_cast<const JPH::HingeConstraint*>(joint.constraint.GetPtr())->GetCurrentAngle();
        relativeRotation = glm::angleAxis(angle, glm::vec3(1, 0, 0));
    } else {
        relativeRotation = quat(
            static_cast<const JPH::SwingTwistConstraint*>(joint.constraint.GetPtr())->GetRotationInConstraintSpace());
    }
    return true;
}

void CosmeticPhysics::step(float seconds, const glm::vec3& gravity, int collisionSteps) {
    if (!std::isfinite(seconds) || seconds <= 0) return;
    for (uint32_t i = 0; i < m->slots.size(); ++i) {
        Impl::Slot& s = m->slots[i];
        if (!s.used || s.lifetime <= 0) continue;
        s.lifetime -= seconds;
        if (s.lifetime <= 0) m->remove(Impl::idOf(i, s.generation));
    }
    if (!m->live) return;
    m->system.SetGravity(vec(gravity));
    m->system.Update(seconds, std::clamp(collisionSteps, 1, 8), &m->temporary, &m->jobs);
}

CosmeticStats CosmeticPhysics::stats() const {
    CosmeticStats out;
    out.bodies = m->live;
    out.budget = m->budget;
    out.joints = uint32_t(m->joints.size());
    out.statics = uint32_t(m->mirrors.size());
    out.awake = m->system.GetNumActiveBodies(JPH::EBodyType::RigidBody);
    return out;
}
uint32_t CosmeticPhysics::count() const { return m->live; }
uint32_t CosmeticPhysics::budget() const { return m->budget; }

}   // namespace shockwave
