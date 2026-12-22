// Particles (A04; docs/Effects.md): the soft particle fade, worked out by hand against
// Effekseer's formula, and the three particle settings with their presets. No GPU.
#include <Engine/GraphicsSettings.h>
#include <Renderer/Particles.h>

#include <glm/gtc/matrix_transform.hpp>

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
    // particle_detail (PT2): basic or full.
    const GraphicsSettingInfo* detail = findGraphicsSetting("particle_detail");
    check(
        detail && detail->set(s, "basic", error) && s.particleDetail == ParticleDetail::Basic &&
            detail->get(s) == "basic",
        "particle_detail basic");
    check(
        detail && !detail->set(s, "high", error) && error.find("particle_detail") != std::string::npos,
        "particle_detail refuses other values");
    check(GraphicsSettings{}.particleDetail == ParticleDetail::Full, "particle_detail defaults to full");
    // particle_quality (PT6): low, medium or high; high by default.
    const GraphicsSettingInfo* quality = findGraphicsSetting("particle_quality");
    check(
        quality && quality->set(s, "medium", error) && s.particleQuality == ParticleQuality::Medium &&
            quality->get(s) == "medium" && !quality->set(s, "ultra", error),
        "particle_quality");
    check(GraphicsSettings{}.particleQuality == ParticleQuality::High, "particle_quality defaults to high");
    // particle_gpu_sprites (PT7): on by default, in every preset.
    const GraphicsSettingInfo* sprites = findGraphicsSetting("particle_gpu_sprites");
    check(
        sprites && sprites->set(s, "false", error) && !s.particleGpuSprites && sprites->get(s) == "false" &&
            !sprites->set(s, "some", error),
        "particle_gpu_sprites");
    check(GraphicsSettings{}.particleGpuSprites, "particle_gpu_sprites defaults to true");
    for (GraphicsPreset p : {GraphicsPreset::Low, GraphicsPreset::Medium, GraphicsPreset::High, GraphicsPreset::Ultra})
        check(graphicsPreset(p, GraphicsSettings{}).particleGpuSprites, "every preset keeps GPU sprites on");
    // PT7b: particle_resolution full in every preset; half is opt-in.
    const GraphicsSettingInfo* resolution = findGraphicsSetting("particle_resolution");
    check(
        resolution && resolution->set(s, "half", error) && s.particleResolution == ParticleResolution::Half &&
            resolution->get(s) == "half" && !resolution->set(s, "quarter", error),
        "particle_resolution");
    s.particleResolution = ParticleResolution::Full;
    check(GraphicsSettings{}.particleResolution == ParticleResolution::Full, "particle_resolution defaults to full");
    for (GraphicsPreset p : {GraphicsPreset::Low, GraphicsPreset::Medium, GraphicsPreset::High, GraphicsPreset::Ultra})
        check(
            graphicsPreset(p, GraphicsSettings{}).particleResolution == ParticleResolution::Full,
            "every preset keeps particles at full resolution");
    // Low turns all four down; the others turn them up.
    const GraphicsSettings low = graphicsPreset(GraphicsPreset::Low, s);
    check(
        !low.softParticles && !low.particleDistortion && low.particleLighting == ParticleLighting::Simple &&
            !low.particleMotionVectors && low.particleShadows == ParticleShadows::Off,
        "Low");
    check(low.particleDetail == ParticleDetail::Basic, "Low: basic particle detail");
    check(low.particleQuality == ParticleQuality::Low, "Low: low particle quality");
    check(graphicsPreset(GraphicsPreset::Medium, low).particleQuality == ParticleQuality::Medium, "Medium quality");
    check(graphicsPreset(GraphicsPreset::Ultra, low).particleQuality == ParticleQuality::High, "Ultra: high quality");
    check(graphicsPreset(GraphicsPreset::Medium, low).particleShadows == ParticleShadows::Sun, "Medium: sun shadows");
    check(graphicsPreset(GraphicsPreset::High, low).particleShadows == ParticleShadows::All, "High: every shadow");
    check(graphicsPreset(GraphicsPreset::Ultra, low).particleShadows == ParticleShadows::All, "Ultra: every shadow");
    for (GraphicsPreset p : {GraphicsPreset::Medium, GraphicsPreset::High, GraphicsPreset::Ultra}) {
        const GraphicsSettings g = graphicsPreset(p, low);
        check(
            g.softParticles && g.particleDistortion && g.particleLighting == ParticleLighting::Scene &&
                g.particleMotionVectors && g.particleDetail == ParticleDetail::Full,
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

// PT2: Effekseer's advanced texture maths, as particle.frag does it.
void testDetail() {
    auto near2 = [](glm::vec2 a, glm::vec2 b) { return glm::length(a - b) < 1e-5f; };
    // UV distortion: 0.5 grey moves nothing; full red moves +u, full green -v (Effekseer flips
    // green for top-left texture origins); the intensity scales it.
    check(near2(particleUVDistortionOffset({0.5f, 0.5f}, 0.3f), {0, 0}), "grey distortion moves nothing");
    check(near2(particleUVDistortionOffset({1.0f, 0.5f}, 0.1f), {0.1f, 0}), "red moves along u");
    check(near2(particleUVDistortionOffset({0.5f, 1.0f}, 0.1f), {0, -0.1f}), "green moves up v");
    check(near2(particleUVDistortionOffset({0.0f, 0.0f}, 0.2f), {-0.2f, 0.2f}), "black moves the other way");
    check(near2(particleUVDistortionOffset({1.0f, 1.0f}, 0.0f), {0, 0}), "intensity 0 moves nothing");
    // Blend textures, Effekseer's four modes, with the blend's alpha.
    auto near3 = [](glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 1e-5f; };
    const glm::vec3 grey(0.5f);
    const glm::vec4 orange(1.0f, 0.5f, 0.0f, 0.5f);
    check(near3(particleTextureBlend(grey, orange, ParticleTextureBlend::Alpha), {0.75f, 0.5f, 0.25f}), "alpha blend");
    check(near3(particleTextureBlend(grey, orange, ParticleTextureBlend::Add), {1.0f, 0.75f, 0.5f}), "add blend");
    check(near3(particleTextureBlend(grey, orange, ParticleTextureBlend::Subtract), {0.0f, 0.25f, 0.5f}), "subtract");
    check(near3(particleTextureBlend(grey, orange, ParticleTextureBlend::Multiply), {0.25f, 0.125f, 0.0f}), "multiply");
    check(near3(particleTextureBlend(grey, {1, 1, 1, 0}, ParticleTextureBlend::Alpha), grey), "clear blend: unchanged");
    // Falloff: begin facing the camera, end edge on, the curve between; alpha multiplied.
    const glm::vec4 begin(0.0f, 0.0f, 0.0f, 1.0f), end(0.0f, 0.5f, 1.0f, 0.5f), surface(0.5f, 0.5f, 0.5f, 1.0f);
    auto near4 = [](glm::vec4 a, glm::vec4 b) { return glm::length(a - b) < 1e-5f; };
    const glm::vec3 toCamera(0, 0, 1);
    check(
        near4(particleFalloff(surface, toCamera, {0, 0, 2}, begin, end, 2.0f, ParticleFalloffBlend::Add), surface),
        "falloff facing the camera adds begin");
    check(
        near4(
            particleFalloff(surface, toCamera, {1, 0, 0}, begin, end, 2.0f, ParticleFalloffBlend::Add),
            {0.5f, 1.0f, 1.5f, 0.5f}),
        "falloff edge on adds end, alpha times end's");
    check(
        near4(
            particleFalloff(surface, toCamera, {0, 0, -1}, begin, end, 1.0f, ParticleFalloffBlend::Subtract),
            {0.5f, 0.0f, -0.5f, 0.5f}),
        "falloff facing away is edge on (subtract)");
    const glm::vec3 halfway = glm::normalize(glm::vec3(1, 0, 1));   // facing = cos 45 degrees
    const float f = std::pow(std::sqrt(0.5f), 2.0f);   // 0.5
    check(
        near4(
            particleFalloff(surface, toCamera, halfway, begin, end, 2.0f, ParticleFalloffBlend::Multiply),
            {0.0f, 0.5f * 0.5f * (1 - f), 0.5f * (1 - f), 1.0f - 0.5f * (1 - f)}),
        "falloff at 45 degrees, power 2, multiply");
    for (ParticleDetail d : {ParticleDetail::Basic, ParticleDetail::Full}) {
        ParticleDetail parsed = d == ParticleDetail::Basic ? ParticleDetail::Full : ParticleDetail::Basic;
        check(parseParticleDetail(particleDetailName(d), parsed) && parsed == d, particleDetailName(d));
    }
    ParticleDetail parsed = ParticleDetail::Full;
    check(!parseParticleDetail("medium", parsed) && parsed == ParticleDetail::Full, "unknown detail name refused");
    for (ParticleQuality q : {ParticleQuality::Low, ParticleQuality::Medium, ParticleQuality::High}) {
        ParticleQuality back = q == ParticleQuality::High ? ParticleQuality::Low : ParticleQuality::High;
        check(parseParticleQuality(particleQualityName(q), back) && back == q, particleQualityName(q));
    }
    ParticleQuality quality = ParticleQuality::High;
    check(!parseParticleQuality("ultra", quality) && quality == ParticleQuality::High, "unknown quality refused");
    for (ParticleResolution r : {ParticleResolution::Full, ParticleResolution::Half}) {
        ParticleResolution back = r == ParticleResolution::Full ? ParticleResolution::Half : ParticleResolution::Full;
        check(parseParticleResolution(particleResolutionName(r), back) && back == r, particleResolutionName(r));
    }
    {
        ParticleResolution r = ParticleResolution::Full;
        check(!parseParticleResolution("quarter", r) && r == ParticleResolution::Full, "unknown resolution refused");
        // The half depth keeps the farthest of its 2x2 block: the smallest, in reverse-Z (sky 0).
        check(particleHalfDepth(0.3f, 0.5f, 0.2f, 0.9f) == 0.2f, "half depth: the farthest of four");
        check(particleHalfDepth(0.3f, 0.0f, 0.2f, 0.9f) == 0.0f, "half depth: sky wins");
        // Upsample: equal depths keep the bilinear weights; a half pixel on another surface
        // (a pillar 5 m nearer) gets almost none.
        const float bilinear[4] = {0.25f, 0.25f, 0.25f, 0.25f};
        const float same[4] = {10.0f, 10.0f, 10.0f, 10.0f};
        float w[4];
        particleUpsampleWeights(bilinear, 10.0f, same, w);
        check(std::abs(w[0] - 0.25f) < 1e-5f && std::abs(w[3] - 0.25f) < 1e-5f, "upsample: flat keeps bilinear");
        const float edge[4] = {10.0f, 10.0f, 5.0f, 5.0f};
        particleUpsampleWeights(bilinear, 10.0f, edge, w);
        check(w[2] < 1e-3f && w[3] < 1e-3f && std::abs(w[0] + w[1] - 1.0f) < 1e-3f, "upsample: edges kept apart");
        const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        particleUpsampleWeights(zero, 10.0f, same, w);
        check(std::abs(w[0] + w[1] + w[2] + w[3] - 1.0f) < 1e-5f, "upsample: no bilinear weight still adds to 1");
    }
    check(sizeof(ParticleVertex) == 84, "ParticleVertex is 84 bytes");
    // A sprite's quad (PT7): corners along the billboard axes, Effekseer's uv corners.
    {
        const glm::mat4 view = glm::lookAt(glm::vec3(0, 0, 5), glm::vec3(0), glm::vec3(0, 1, 0));
        ParticleSprite sprite{};
        sprite.center = {1, 2, 0};
        sprite.halfSize = {0.5f, 0.25f};
        sprite.uvRect = {0.0f, 0.0f, 0.5f, 1.0f};
        sprite.nextUvRect = {0.5f, 0.0f, 1.0f, 1.0f};
        ParticleVertex quad[4];
        expandParticleSprite(sprite, view, quad);
        glm::vec3 right, up;
        particleSpriteAxes(view, 0.0f, right, up);
        check(
            glm::length(glm::cross(right, up) - glm::vec3(0, 0, 1)) < 1e-5f ||
                glm::length(glm::cross(right, up) + glm::vec3(0, 0, 1)) < 1e-5f,
            "sprite axes face the camera");
        check(
            glm::length(quad[3].position - (sprite.center + right * 0.5f + up * 0.25f)) < 1e-5f, "upper right corner");
        check(
            quad[0].uv == glm::vec2(0.0f, 1.0f) && quad[3].uv == glm::vec2(0.5f, 0.0f) &&
                quad[1].nextUV == glm::vec2(1.0f, 1.0f),
            "sprite uvs in Effekseer's corner order");
    }
}

int main() {
    testFade();
    testSettings();
    testShadowsAndNormals();
    testDetail();
    if (failures) {
        std::fprintf(stderr, "%d particle check(s) failed\n", failures);
        return 1;
    }
    std::printf("particles: all checks passed\n");
    return 0;
}
