#include <Engine/Components.h>
#include <Engine/AssetReferences.h>
#include <Engine/CameraRig.h>
#include <Engine/Destructible.h>
#include <Engine/Levels.h>

#include <Engine/PostProcess.h>
#include <Engine/Prefab.h>
#include <Engine/Foliage.h>
#include <Engine/Terrain.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace shockwave {

uint32_t reflectionProbeSize(ReflectionProbe::Resolution resolution) {
    return 64u << std::clamp(static_cast<int>(resolution), 0, 3);
}

const MaterialOverride* findMaterialOverride(const MaterialOverrides& overrides, std::string_view part) {
    for (const MaterialOverride& o : overrides)
        if (o.part == part) return &o;
    return nullptr;
}

glm::mat4 Transform::matrix() const {
    glm::mat4 m = glm::mat4_cast(rotation);
    m[0] *= scale.x;
    m[1] *= scale.y;
    m[2] *= scale.z;
    m[3] = glm::vec4(position, 1.0f);
    return m;
}

Transform Transform::fromMatrix(const glm::mat4& m) {
    Transform t;
    t.position = glm::vec3(m[3]);
    t.scale = {glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))};
    glm::mat3 r(1.0f);
    for (int i = 0; i < 3; ++i) {
        if (t.scale[i] > 1e-8f) r[i] = glm::vec3(m[i]) / t.scale[i];
    }
    t.rotation = glm::normalize(glm::quat_cast(r));
    return t;
}

Transform Transform::blend(const Transform& a, const Transform& b, float t) {
    return Transform{
        glm::mix(a.position, b.position, t), glm::slerp(a.rotation, b.rotation, t), glm::mix(a.scale, b.scale, t)};
}

// glm's Euler convention: q = qz * qy * qx, so X is applied first, then Y, then Z.
glm::vec3 eulerDegrees(const glm::quat& q) {
    glm::vec3 d = glm::degrees(glm::eulerAngles(q));
    // Every rotation has two angle sets: (x, y, z) and (x+180, 180-y, z+180). glm keeps Y
    // within +-90, which turns a plain 120 degree turn about Y into (180, 60, 180). Pick
    // whichever set is smaller, which is the one people would type.
    auto wrap = [](float a) { return a > 180.0f ? a - 360.0f : (a <= -180.0f ? a + 360.0f : a); };
    const glm::vec3 alt(wrap(d.x + 180.0f), wrap(180.0f - d.y), wrap(d.z + 180.0f));
    if (std::abs(alt.x) + std::abs(alt.y) + std::abs(alt.z) + 1e-3f < std::abs(d.x) + std::abs(d.y) + std::abs(d.z)) {
        d = alt;
    }
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-4f) d[i] = 0.0f;   // no "-0" or 1e-7 noise in files
    }
    return d;
}

glm::quat fromEulerDegrees(const glm::vec3& degrees) { return glm::quat(glm::radians(degrees)); }

namespace {

std::vector<ComponentInfo>& registry() {
    static std::vector<ComponentInfo> components;
    return components;
}

// Startup-time, main thread (see registerComponent), so a plain flag will do. It's set
// before registering because registering calls back in here.
void registerBuiltins() {
    static bool started = false;
    if (started) return;
    started = true;
    registerEngineAssetProviders();   // Engine/AssetReferences.h
    registerComponent<Name>("Name", {field("value", &Name::value)}, "Core");
    registerComponent<PrefabInstance>(
        "Prefab", {field("path", &PrefabInstance::path), field("bake_id", &PrefabInstance::bakeId)},
        "Core");   // Prefab.h
    registerComponent<Transform>(
        "Transform",
        {
            field("position", &Transform::position, 0.05f),
            field("rotation", &Transform::rotation, 0.5f),
            field("scale", &Transform::scale, 0.02f, 0.001f, 1000.0f),
        },
        "Core");
    registerComponent<Parent>("Parent", {field("entity", &Parent::entity)}, "Core");
    registerComponent<MeshRenderer>(
        "MeshRenderer",
        {
            field("mesh", &MeshRenderer::mesh),
            field("material", &MeshRenderer::material),
            field("texture", &MeshRenderer::texture),
            field("tint", &MeshRenderer::tint),
            field("tiling", &MeshRenderer::tiling, 0.05f, 0.001f, 10000.0f),
            field("visible", &MeshRenderer::visible),
            field("roughness", &MeshRenderer::roughness, 0.01f, 0.0f, 1.0f),
            field("metallic", &MeshRenderer::metallic, 0.01f, 0.0f, 1.0f),
            field("emissive", &MeshRenderer::emissive),
            field("emissive_intensity", &MeshRenderer::emissiveIntensity, 0.05f, 0.0f, 1000.0f),
            field("cast_shadows", &MeshRenderer::castShadows),
        },
        "Rendering");
    registerComponent<ModelRenderer>(
        "ModelRenderer",
        {
            field("model", &ModelRenderer::model),
            field("tint", &ModelRenderer::tint),
            field("visible", &ModelRenderer::visible),
            field("cast_shadows", &ModelRenderer::castShadows),
            field("materials", &ModelRenderer::materials),
        },
        "Rendering");
    registerComponent<Camera>(
        "Camera",
        {
            field("fov", &Camera::fov, 0.5f, 1.0f, 170.0f),
            field("near_plane", &Camera::nearPlane, 0.005f, 0.001f, 100.0f),
            field("primary", &Camera::primary),
        },
        "Rendering");
    registerComponent<PhysicsSurface>("PhysicsSurface", {field("surface", &PhysicsSurface::surface)}, "Physics");
    // Destructible props (DS2, docs/Destruction.md).
    registerComponent<Destructible>(
        "Destructible",
        {
            field("health", &Destructible::health, 1.0f, 0.0f, 100000.0f),
            field("pieces", &Destructible::pieces),
            field("impulse", &Destructible::impulse, 0.1f, 0.0f, 100.0f),
            field("piece_lifetime", &Destructible::pieceLifetime, 0.1f, 0.0f, 3600.0f),
            field("max_pieces", &Destructible::maxPieces, 1.0f, 1.0f, 128.0f),
            field("surface", &Destructible::surface),
            field("effect", &Destructible::effect),
            field("sound", &Destructible::sound),
            field("broken", &Destructible::broken),
            field("stage1_below", &Destructible::stage1Below, 1.0f, 0.0f, 100000.0f),
            field("stage1_model", &Destructible::stage1Model),
            field("stage2_below", &Destructible::stage2Below, 1.0f, 0.0f, 100000.0f),
            field("stage2_model", &Destructible::stage2Model),
            field("stage3_below", &Destructible::stage3Below, 1.0f, 0.0f, 100000.0f),
            field("stage3_model", &Destructible::stage3Model),
            field("stage", &Destructible::stage, 1.0f, 0.0f, 3.0f),
            field("enabled", &Destructible::enabled),
        },
        "Physics");
    registerComponent<DestructiblePiece>("DestructiblePiece", {}, "Physics");
    registerComponent<Collider>(
        "Collider",
        {
            enumField(
                "shape", &Collider::shape, {"Box", "Sphere", "Capsule", "Convex model", "Triangle model", "Terrain"}),
            field("half_extents", &Collider::halfExtents, 0.02f, 0.001f, 10000.0f),
            field("radius", &Collider::radius, 0.02f, 0.001f, 10000.0f),
            field("half_height", &Collider::halfHeight, 0.02f, 0.001f, 10000.0f),
            field("offset", &Collider::offset, 0.02f),
            field("enabled", &Collider::enabled),
        },
        "Physics");
    registerComponent<RigidBody>(
        "RigidBody",
        {
            enumField("motion", &RigidBody::motion, {"Static", "Dynamic", "Kinematic"}),
            field("mass", &RigidBody::mass, 0.1f, 0.001f, 100000.0f),
            field("friction", &RigidBody::friction, 0.01f, 0.0f, 10.0f),
            field("restitution", &RigidBody::restitution, 0.01f, 0.0f, 1.0f),
            field("linear_damping", &RigidBody::linearDamping, 0.01f, 0.0f, 1.0f),
            field("angular_damping", &RigidBody::angularDamping, 0.01f, 0.0f, 1.0f),
            field("gravity_factor", &RigidBody::gravityFactor, 0.01f, 0.0f, 10.0f),
            field("linear_velocity", &RigidBody::linearVelocity, 0.1f),
            field("angular_velocity", &RigidBody::angularVelocity, 0.1f),
            field("collision_layer", &RigidBody::collisionLayer, 1.0f, 0.0f, 15.0f),
            field("collision_mask", &RigidBody::collisionMask, 1.0f, 0.0f, 65535.0f),
            field("sensor", &RigidBody::sensor),
            field("continuous", &RigidBody::continuous),
            field("enabled", &RigidBody::enabled),
        },
        "Physics");
    registerComponent<PhysicsSettings>(
        "PhysicsSettings",
        {
            field("gravity", &PhysicsSettings::gravity, 0.1f),
            field("collision_steps", &PhysicsSettings::collisionSteps, 1.0f, 1.0f, 8.0f),
        },
        "Physics");
    registerComponent<CharacterController>(
        "CharacterController",
        {
            field("radius", &CharacterController::radius, 0.02f, 0.01f, 10.0f),
            field("half_height", &CharacterController::halfHeight, 0.02f, 0.01f, 10.0f),
            field("mass", &CharacterController::mass, 0.1f, 0.01f, 10000.0f),
            field("max_slope", &CharacterController::maxSlope, 0.5f, 0.0f, 89.0f),
            field("step_height", &CharacterController::stepHeight, 0.02f, 0.0f, 2.0f),
            field("jump_speed", &CharacterController::jumpSpeed, 0.1f, 0.0f, 100.0f),
            field("max_push_force", &CharacterController::maxPushForce, 1.0f, 0.0f, 100000.0f),
            field("collision_layer", &CharacterController::collisionLayer, 1.0f, 0.0f, 15.0f),
            field("collision_mask", &CharacterController::collisionMask, 1.0f, 0.0f, 65535.0f),
            field("enabled", &CharacterController::enabled),
        },
        "Physics");
    registerComponent<Environment>(
        "Environment",
        {
            field("sky_color", &Environment::skyColor),
            field("ground_color", &Environment::groundColor),
            field("ambient_intensity", &Environment::ambientIntensity, 0.01f, 0.0f, 100.0f),
            field("environment_map", &Environment::environmentMap),
            field("environment_intensity", &Environment::environmentIntensity, 0.01f, 0.0f, 1000.0f),
            field("environment_rotation", &Environment::environmentRotation, 0.5f, -360.0f, 360.0f),
            field("show_environment", &Environment::showEnvironment),
            field("exposure", &Environment::exposure, 0.05f, -16.0f, 16.0f),
            enumField("tonemapper", &Environment::tonemapper, {"ACES", "AgX", "Reinhard", "None", "Neutral"}),
            field("bloom_intensity", &Environment::bloomIntensity, 0.005f, 0.0f, 1.0f),
            field("shadow_distance", &Environment::shadowDistance, 1.0f, 1.0f, 10000.0f),
            field("shadow_cascades", &Environment::shadowCascades, 1.0f, 1.0f, 4.0f),
            field("ao_radius", &Environment::aoRadius, 0.01f, 0.01f, 10.0f),
            field("ao_intensity", &Environment::aoIntensity, 0.01f, 0.0f, 4.0f),
            field("cluster_far", &Environment::clusterFar, 1.0f, 1.0f, 100000.0f),
            enumField("sky_mode", &Environment::skyMode, {"Classic", "Atmosphere"}),
            field("sky_intensity", &Environment::skyIntensity, 0.01f, 0.0f, 100.0f),
            field("atmosphere_density", &Environment::atmosphereDensity, 0.01f, 0.0f, 10.0f),
            field("atmosphere_haze", &Environment::atmosphereHaze, 0.01f, 0.0f, 20.0f),
            field("cloud_coverage", &Environment::cloudCoverage, 0.01f, 0.0f, 1.0f),
            field("cloud_density", &Environment::cloudDensity, 0.01f, 0.0f, 10.0f),
            field("cloud_height", &Environment::cloudHeight, 10.0f, 100.0f, 10000.0f),
            field("cloud_thickness", &Environment::cloudThickness, 10.0f, 100.0f, 5000.0f),
            field("cloud_speed", &Environment::cloudSpeed, 0.1f, 0.0f, 200.0f),
            field("cloud_direction", &Environment::cloudDirection, 1.0f, -360.0f, 360.0f),
        },
        "Rendering");
    registerComponent<Light>(
        "Light",
        {
            enumField("type", &Light::type, {"Directional", "Point", "Spot"}),
            field("color", &Light::color),
            field("intensity", &Light::intensity, 0.05f, 0.0f, 100000.0f),
            field("range", &Light::range, 0.1f, 0.01f, 100000.0f),
            field("spot_angle", &Light::spotAngle, 0.5f, 1.0f, 89.0f),
            field("spot_softness", &Light::spotSoftness, 0.01f, 0.0f, 1.0f),
            field("enabled", &Light::enabled),
            field("cast_shadows", &Light::castShadows),
            field("shadow_strength", &Light::shadowStrength, 0.01f, 0.0f, 1.0f),
            field("shadow_softness", &Light::shadowSoftness, 0.01f, 0.0f, 1.0f),
            field("shadow_bias", &Light::shadowBias, 0.05f, 0.0f, 10.0f),
            field("source_size", &Light::sourceSize, 0.01f, 0.0f, 20.0f),
        },
        "Rendering");
    registerComponent<GiVolume>(
        "GiVolume",
        {
            field("half_extents", &GiVolume::halfExtents, 0.1f, 0.5f, 10000.0f),
            field("probe_spacing", &GiVolume::probeSpacing, 0.05f, 0.25f, 100.0f),
            field("voxel_size", &GiVolume::voxelSize, 0.01f, 0.05f, 10.0f),
            field("intensity", &GiVolume::intensity, 0.01f, 0.0f, 10.0f),
            field("sky_intensity", &GiVolume::skyIntensity, 0.01f, 0.0f, 10.0f),
            field("hysteresis", &GiVolume::hysteresis, 0.005f, 0.5f, 0.995f),
            field("enabled", &GiVolume::enabled),
        },
        "Lighting");
    registerComponent<BakeGeometry>(
        "BakeGeometry",
        {
            field("binding_id", &BakeGeometry::bindingId),
            enumField("mobility", &BakeGeometry::mobility, {"static", "dynamic"}),
            field("cast_indirect", &BakeGeometry::castIndirect),
            field("receive_lightmap", &BakeGeometry::receiveLightmap),
            field("texels_per_meter", &BakeGeometry::texelsPerMeter, 0.5f, 0.25f, 256.0f),
        },
        "Lighting");
    registerComponent<BakeLight>("BakeLight", {field("include_indirect", &BakeLight::includeIndirect)}, "Lighting");
    registerComponent<BakedLighting>(
        "BakedLighting",
        {
            field("asset", &BakedLighting::asset),
            field("enabled", &BakedLighting::enabled),
            field("reflections", &BakedLighting::reflections),
        },
        "Lighting");
    registerComponent<DiffuseProbeVolume>(
        "DiffuseProbeVolume",
        {
            field("half_extents", &DiffuseProbeVolume::halfExtents, 0.05f, 0.05f, 10000.0f),
            field("spacing", &DiffuseProbeVolume::spacing, 0.05f, 0.1f, 100.0f),
            field("blend_distance", &DiffuseProbeVolume::blendDistance, 0.05f, 0.0f, 100.0f),
            field("priority", &DiffuseProbeVolume::priority, 1.0f, -1000.0f, 1000.0f),
            field("enabled", &DiffuseProbeVolume::enabled),
            field("binding_id", &DiffuseProbeVolume::bindingId),
        },
        "Lighting");
    registerComponent<ReflectionProbe>(
        "ReflectionProbe",
        {
            field("half_extents", &ReflectionProbe::halfExtents, 0.05f, 0.05f, 10000.0f),
            field("capture_offset", &ReflectionProbe::captureOffset, 0.05f, -10000.0f, 10000.0f),
            field("blend_distance", &ReflectionProbe::blendDistance, 0.05f, 0.0f, 100.0f),
            field("priority", &ReflectionProbe::priority, 1.0f, -1000.0f, 1000.0f),
            enumField("resolution", &ReflectionProbe::resolution, {"64px", "128px", "256px", "512px"}),
            field("near", &ReflectionProbe::nearPlane, 0.01f, 0.01f, 100.0f),
            field("far", &ReflectionProbe::farPlane, 1.0f, 1.0f, 100000.0f),
            field("enabled", &ReflectionProbe::enabled),
            field("binding_id", &ReflectionProbe::bindingId),
        },
        "Lighting");
    registerComponent<Decal>(
        "Decal",
        {
            field("material", &Decal::material),
            field("texture", &Decal::texture),
            field("size", &Decal::size, 0.01f, 0.001f, 1000.0f),
            field("opacity", &Decal::opacity, 0.01f, 0.0f, 1.0f),
            field("tint", &Decal::tint),
            field("albedo", &Decal::albedo),
            field("roughness_metallic", &Decal::roughnessMetallic),
            field("roughness", &Decal::roughness, 0.01f, 0.0f, 1.0f),
            field("metallic", &Decal::metallic, 0.01f, 0.0f, 1.0f),
            field("normal", &Decal::normal),
            field("normal_strength", &Decal::normalStrength, 0.01f, 0.0f, 2.0f),
            field("emissive", &Decal::emissive),
            field("emissive_color", &Decal::emissiveColor, 0.05f, 0.0f, 1000.0f),
            field("emissive_strength", &Decal::emissiveStrength, 0.05f, 0.0f, 1000.0f),
            field("sort_order", &Decal::sortOrder, 1.0f, -1000.0f, 1000.0f),
            field("receiver_mask", &Decal::receiverMask, 1.0f, 0.0f, 255.0f),
            field("angle_fade", &Decal::angleFade, 0.5f, 0.0f, 89.0f),
            field("essential", &Decal::essential),
            field("joint", &Decal::joint),
            field("enabled", &Decal::enabled),
        },
        "Rendering");
    registerComponent<FogVolume>(
        "FogVolume",
        {
            enumField("shape", &FogVolume::shape, {"Box", "Sphere"}),
            field("size", &FogVolume::size, 0.05f, 0.01f, 10000.0f),
            field("density", &FogVolume::density, 0.005f, 0.0f, 100.0f),
            field("albedo", &FogVolume::albedo, 0.01f, 0.0f, 1.0f),
            field("emissive_color", &FogVolume::emissiveColor, 0.05f, 0.0f, 1000.0f),
            field("emissive_strength", &FogVolume::emissiveStrength, 0.05f, 0.0f, 1000.0f),
            field("edge_fade", &FogVolume::edgeFade, 0.01f, 0.0f, 1.0f),
            field("enabled", &FogVolume::enabled),
        },
        "Rendering");
    registerComponent<DecalReceiver>(
        "DecalReceiver", {field("layers", &DecalReceiver::layers, 1.0f, 0.0f, 255.0f)}, "Rendering");
    registerComponent<DecalLifetime>(
        "DecalLifetime",
        {
            field("seconds", &DecalLifetime::seconds, 0.1f, 0.0f, 100000.0f),
            field("fade", &DecalLifetime::fade, 0.05f, 0.0f, 1000.0f),
        },
        "Rendering");
    // Levels (S02, docs/Levels.md).
    registerComponent<Spline>(
        "Spline",
        {field("points", &Spline::points), field("closed", &Spline::closed),
         field("width", &Spline::width, 0.05f, 0.0f, 1000.0f)},
        "World");
    registerComponent<LevelSpawn>(
        "LevelSpawn", {field("id", &LevelSpawn::id), field("team", &LevelSpawn::team, 1.0f, -1.0f, 255.0f)}, "Levels");
    registerComponent<LevelExit>(
        "LevelExit",
        {
            field("destination", &LevelExit::destination),
            field("spawn", &LevelExit::spawn),
            field("enabled", &LevelExit::enabled),
            field("one_shot", &LevelExit::oneShot),
        },
        "Levels");
    registerComponent<Checkpoint>(
        "Checkpoint",
        {field("id", &Checkpoint::id), field("spawn", &Checkpoint::spawn), field("enabled", &Checkpoint::enabled)},
        "Levels");
    registerComponent<PersistentIdentity>("PersistentIdentity", {field("id", &PersistentIdentity::id)}, "Levels");
    registerComponent<Spin>(
        "Spin",
        {
            field("axis", &Spin::axis, 0.01f),
            field("speed", &Spin::speed, 1.0f),
        },
        "Motion");
    registerComponent<Bob>(
        "Bob",
        {
            field("amplitude", &Bob::amplitude, 0.01f, 0.0f, 100.0f),
            field("frequency", &Bob::frequency, 0.01f, 0.0f, 100.0f),
            field("phase", &Bob::phase, 0.01f),
        },
        "Motion");
    registerCameraRigComponents();
    registerPostProcessComponents();
    registerTerrainComponents();
    registerFoliageComponents();
}

}   // namespace

namespace detail {
void addComponentInfo(ComponentInfo info) {
    registerBuiltins();   // built-ins always come first
    static uint64_t nextRegistration = 0;
    info.registration = ++nextRegistration;
    for (ComponentInfo& existing : registry()) {
        if (existing.name == info.name) {
            existing = std::move(info);
            return;
        }
    }
    registry().push_back(std::move(info));
}

void removeComponentInfo(std::string_view name, uint64_t registration) {
    std::erase_if(
        registry(), [&](const ComponentInfo& info) { return info.name == name && info.registration == registration; });
}
}   // namespace detail

const std::vector<ComponentInfo>& registeredComponents() {
    registerBuiltins();
    return registry();
}

const ComponentInfo* findComponent(std::string_view name) {
    for (const ComponentInfo& info : registeredComponents()) {
        if (info.name == name) return &info;
    }
    return nullptr;
}

}   // namespace shockwave
