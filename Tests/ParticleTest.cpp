// Particles (A04; docs/Effects.md): the soft particle fade, worked out by hand against
// Effekseer's formula, and the three particle settings with their presets. No GPU.
#include <Engine/GraphicsSettings.h>
#include <Renderer/Particles.h>

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

using namespace shockwave;

namespace {
int failures = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}
bool near(float a, float b) { return std::abs(a - b) <= 1e-5f; }

void testFade() {
    const float inf = std::numeric_limits<float>::infinity();
    // Effekseer: min((zs - zp) / far, (zp - nearOffset) / near), clamped to 0..1.
    check(near(softParticleFade(0.0f, 5.0f, 1.0f, 0.0f, 0.0f), 0.0f), "touching the scene: gone");
    check(near(softParticleFade(0.25f, 5.0f, 1.0f, 0.0f, 0.0f), 0.25f), "a quarter of the distance: a quarter");
    check(near(softParticleFade(2.0f, 5.0f, 1.0f, 0.0f, 0.0f), 1.0f), "past the distance: whole");
    check(near(softParticleFade(inf, 5.0f, 1.0f, 0.0f, 0.0f), 1.0f), "over the sky: whole");
    check(near(softParticleFade(-0.5f, 5.0f, 1.0f, 0.0f, 0.0f), 0.0f), "behind the scene: gone");
    // The near fade: over 2 m from 0.5 m.
    check(near(softParticleFade(inf, 0.5f, 0.0f, 2.0f, 0.5f), 0.0f), "at the near offset: gone");
    check(near(softParticleFade(inf, 1.5f, 0.0f, 2.0f, 0.5f), 0.5f), "halfway in: half");
    check(near(softParticleFade(inf, 0.2f, 0.0f, 2.0f, 0.5f), 0.0f), "nearer than the offset: gone");
    // Both: the smaller wins.
    check(near(softParticleFade(0.3f, 1.5f, 1.0f, 2.0f, 0.5f), 0.3f), "both fades: the smaller");
    // Distance 0 is off, whatever the gap.
    check(near(softParticleFade(0.0f, 0.1f, 0.0f, 0.0f, 0.0f), 1.0f), "both off: whole");
    check(near(softParticleFade(0.0f, 5.0f, 0.0f, 2.0f, 0.5f), 1.0f), "intersection fade off: near fade only");
    // Metres, not pixels: nothing here depends on resolution, so neither does the shader's.
}

void testSettings() {
    GraphicsSettings s;
    check(s.softParticles && s.particleDistortion && s.particleLighting == ParticleLighting::Scene, "defaults");
    check(
        std::string(particleLightingName(ParticleLighting::Simple)) == "simple" &&
            std::string(particleLightingName(ParticleLighting::Scene)) == "scene",
        "particle_lighting names");
    std::string error;
    for (const char* key : {"soft_particles", "particle_distortion", "particle_lighting", "particle_motion_vectors"}) {
        const GraphicsSettingInfo* info = findGraphicsSetting(key);
        check(info && info->preset, std::string(key) + " is a preset setting");
    }
    const GraphicsSettingInfo* soft = findGraphicsSetting("soft_particles");
    const GraphicsSettingInfo* distortion = findGraphicsSetting("particle_distortion");
    const GraphicsSettingInfo* lighting = findGraphicsSetting("particle_lighting");
    if (!soft || !distortion || !lighting) return;
    check(soft->set(s, "false", error) && !s.softParticles && soft->get(s) == "false", "soft_particles false");
    check(distortion->set(s, "false", error) && !s.particleDistortion, "particle_distortion false");
    check(
        lighting->set(s, "simple", error) && s.particleLighting == ParticleLighting::Simple,
        "particle_lighting simple");
    check(
        !lighting->set(s, "full", error) && error.find("particle_lighting") != std::string::npos, "bad values refused");
    check(!soft->set(s, "maybe", error), "soft_particles takes true or false");
    const GraphicsSettingInfo* motion = findGraphicsSetting("particle_motion_vectors");
    check(
        motion && motion->set(s, "false", error) && !s.particleMotionVectors && motion->get(s) == "false",
        "particle_motion_vectors false");
    // particle_shadows (PT1): off, sun, all; anything else is refused.
    const GraphicsSettingInfo* shadows = findGraphicsSetting("particle_shadows");
    check(
        shadows && shadows->set(s, "sun", error) && s.particleShadows == ParticleShadows::Sun &&
            shadows->get(s) == "sun",
        "particle_shadows sun");
    check(
        shadows && !shadows->set(s, "some", error) && error.find("particle_shadows") != std::string::npos,
        "particle_shadows refuses other values");
    // Low turns all four down; the others turn them up.
    const GraphicsSettings low = graphicsPreset(GraphicsPreset::Low, s);
    check(
        !low.softParticles && !low.particleDistortion && low.particleLighting == ParticleLighting::Simple &&
            !low.particleMotionVectors && low.particleShadows == ParticleShadows::Off,
        "Low");
    check(graphicsPreset(GraphicsPreset::Medium, low).particleShadows == ParticleShadows::Sun, "Medium: sun shadows");
    check(graphicsPreset(GraphicsPreset::High, low).particleShadows == ParticleShadows::All, "High: every shadow");
    check(graphicsPreset(GraphicsPreset::Ultra, low).particleShadows == ParticleShadows::All, "Ultra: every shadow");
    for (GraphicsPreset p : {GraphicsPreset::Medium, GraphicsPreset::High, GraphicsPreset::Ultra}) {
        const GraphicsSettings g = graphicsPreset(p, low);
        check(
            g.softParticles && g.particleDistortion && g.particleLighting == ParticleLighting::Scene &&
                g.particleMotionVectors,
            std::string(graphicsPresetName(p)));
    }
}
}   // namespace

// PT1: where a particle looks its shadow up, and its normal-mapped normal.
void testShadowsAndNormals() {
    auto near = [](glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 1e-4f; };
    // Lifted kParticleShadowLift toward the light, so a card doesn't shadow itself.
    check(near(particleShadowPoint({1, 2, 3}, {0, 1, 0}), {1, 2.15f, 3}), "shadow point lifts toward the light");
    check(kParticleShadowLift > 0.1f && kParticleShadowLift < 0.5f, "shadow lift is a few centimetres");
    const glm::vec3 n(0, 0, 1), t(1, 0, 0);
    // A flat texel (0.5, 0.5) leaves the normal alone.
    check(near(particleMappedNormal(n, t, {0.5f, 0.5f}), n), "flat normal map texel");
    // Full red: along the tangent; full green: along the binormal (normal x tangent).
    check(near(particleMappedNormal(n, t, {1.0f, 0.5f}), {1, 0, 0}), "red bends along the tangent");
    check(near(particleMappedNormal(n, t, {0.5f, 1.0f}), glm::cross(n, t)), "green bends along the binormal");
    // Halfway: 30 degrees over, unit length.
    const glm::vec3 half = particleMappedNormal(n, t, {0.75f, 0.5f});
    check(std::abs(glm::length(half) - 1.0f) < 1e-4f && std::abs(half.x - 0.5f) < 1e-4f, "half red: 30 degrees");
    // A tangent not perpendicular to the normal is straightened; with none, the map is ignored.
    check(near(particleMappedNormal(n, {1, 0, 1}, {1.0f, 0.5f}), {1, 0, 0}), "tangent straightened");
    check(near(particleMappedNormal(n, {0, 0, 0}, {1.0f, 0.5f}), n), "no tangent: no bend");
    // Names round-trip.
    for (ParticleShadows s : {ParticleShadows::Off, ParticleShadows::Sun, ParticleShadows::All}) {
        ParticleShadows parsed = ParticleShadows::Off;
        check(parseParticleShadows(particleShadowsName(s), parsed) && parsed == s, particleShadowsName(s));
    }
    ParticleShadows parsed = ParticleShadows::Sun;
    check(!parseParticleShadows("both", parsed) && parsed == ParticleShadows::Sun, "unknown shadow name refused");
}

int main() {
    testFade();
    testSettings();
    testShadowsAndNormals();
    if (failures) {
        std::fprintf(stderr, "%d particle check(s) failed\n", failures);
        return 1;
    }
    std::printf("particles: all checks passed\n");
    return 0;
}
