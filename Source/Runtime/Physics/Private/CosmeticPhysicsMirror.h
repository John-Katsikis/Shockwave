#pragma once
// PhysicsWorld's side of the cosmetic system (CosmeticPhysics.h): after each synchronize it
// offers every static gameplay body, then ends the pass, which drops mirrors not offered.
#include <Physics/CosmeticPhysics.h>

#include <Jolt/Jolt.h>

#include <Jolt/Physics/Collision/Shape/Shape.h>

#include <cstdint>

namespace shockwave {
void cosmeticMirrorStatic(
    CosmeticPhysics& cosmetic, uint64_t key, const JPH::Shape* shape, JPH::Vec3 position, JPH::Quat rotation,
    float friction, float restitution);
void cosmeticEndMirror(CosmeticPhysics& cosmetic);
}   // namespace shockwave
