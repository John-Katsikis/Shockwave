// CameraTarget and CameraShake. See CameraRig.h.
#include <Engine/CameraRig.h>

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Schedule.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace shockwave {

namespace {

std::atomic<float> g_shakeScale{1.0f};

glm::vec3 worldPosition(const World& world, Entity e) { return glm::vec3(worldMatrix(world, e)[3]); }

// Three sines per axis at fixed, unrelated frequencies: smooth, repeatable noise in -1..1.
float noise(double t, float frequency, int axis) {
    static const float ratios[3][3] = {{1.0f, 2.31f, 0.57f}, {1.13f, 1.79f, 0.43f}, {0.91f, 2.07f, 0.71f}};
    static const float phases[3] = {0.0f, 1.7f, 4.1f};
    const double w = glm::two_pi<double>() * frequency;
    double sum = 0;
    for (int k = 0; k < 3; ++k) sum += std::sin(w * ratios[axis][k] * t + phases[axis] * (k + 1));
    return float(sum / 3.0);
}

}   // namespace

void setCameraShakeScale(float scale) { g_shakeScale = std::clamp(std::isfinite(scale) ? scale : 1.0f, 0.0f, 1.0f); }
float cameraShakeScale() { return g_shakeScale; }

void registerCameraRigComponents() {
    registerComponent<CameraTarget>(
        "CameraTarget",
        {field("look_at", &CameraTarget::lookAt), field("follow", &CameraTarget::follow),
         field("offset", &CameraTarget::offset, 0.05f), field("damping", &CameraTarget::damping, 0.1f, 0.0f, 100.0f),
         field("enabled", &CameraTarget::enabled)},
        "Rendering");
    registerComponent<CameraShake>(
        "CameraShake",
        {field("trauma", &CameraShake::trauma, 0.01f, 0.0f, 1.0f),
         field("decay", &CameraShake::decay, 0.01f, 0.0f, 100.0f),
         field("max_angle", &CameraShake::maxAngle, 0.1f, 0.0f, 45.0f),
         field("max_offset", &CameraShake::maxOffset, 0.005f, 0.0f, 10.0f),
         field("frequency", &CameraShake::frequency, 0.1f, 0.0f, 100.0f)},
        "Rendering");
}

void updateCameraTargets(World& world, float dt) {
    std::vector<Entity> rigs;
    world.each<const CameraTarget>([&](Entity e, const CameraTarget& t) {
        if (t.enabled) rigs.push_back(e);
    });
    for (const Entity e : rigs) {
        const CameraTarget& rig = *world.get<CameraTarget>(e);
        Transform* transform = world.get<Transform>(e);
        if (!transform) continue;
        const float blend = rig.damping <= 0 ? 1.0f : 1.0f - std::exp(-rig.damping * dt);
        if (rig.follow.valid() && world.alive(rig.follow) && rig.follow != e) {
            const glm::vec3 want = worldPosition(world, rig.follow) + rig.offset;
            transform->position += (want - transform->position) * blend;
        }
        if (rig.lookAt.valid() && world.alive(rig.lookAt) && rig.lookAt != e) {
            const glm::vec3 to = worldPosition(world, rig.lookAt) - transform->position;
            if (glm::length(to) > 1e-4f) {
                const glm::vec3 forward = glm::normalize(to);
                const glm::vec3 up = std::abs(forward.y) > 0.999f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
                const glm::quat want = glm::quatLookAt(forward, up);
                transform->rotation = glm::normalize(glm::slerp(transform->rotation, want, blend));
            }
        }
    }
}

void updateCameraShake(World& world, float dt) {
    const float scale = cameraShakeScale();
    world.each<CameraShake>([&](Entity, CameraShake& s) {
        s.trauma = std::clamp(s.trauma, 0.0f, 1.0f);
        const float amount = s.trauma * s.trauma * scale;
        if (amount <= 0) {
            s.offsetNow = glm::vec3(0.0f);
            s.anglesNow = glm::vec3(0.0f);
        } else {
            s.time += dt;
            for (int axis = 0; axis < 3; ++axis) {
                s.anglesNow[axis] = s.maxAngle * amount * noise(s.time, s.frequency, axis);
                s.offsetNow[axis] = s.maxOffset * amount * noise(s.time + 17.0, s.frequency, axis);
            }
        }
        s.trauma = std::max(0.0f, s.trauma - s.decay * dt);
    });
}

void addCameraRigSystems(Schedule& schedule) {
    Schedule::Access alone;
    alone.exclusive = true;
    schedule.add(
        "CameraTarget", alone, [](const SystemContext& ctx) { updateCameraTargets(ctx.world, float(ctx.dt)); });
    schedule.add("CameraShake", alone, [](const SystemContext& ctx) { updateCameraShake(ctx.world, float(ctx.dt)); });
}

}   // namespace shockwave
