#pragma once

// Particle geometry for one frame, in a form any renderer plugin can draw: world-space
// vertices, triangle indices and batches that share a texture and blend state. The
// Effects module builds it from Effekseer's simulation (docs/Effects.md); renderers know
// nothing about Effekseer. Renderer::drawParticles hands it to the backend, which draws
// it into the HDR scene, depth tested against it, after the opaque geometry.

#include <Renderer/RenderTypes.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string_view>

namespace shockwave {

// 84 bytes, tightly packed: renderers may copy it to the GPU as is. PT2 added the last
// four UVs (Effekseer's advanced layout gives each of those textures its own).
struct ParticleVertex {
    glm::vec3 position;   // world space
    uint32_t color;   // RGBA8, sRGB-encoded rgb (r in the low byte)
    glm::vec2 uv;   // color texture
    glm::vec2 alphaUV;   // alpha texture (ParticleBatch::alphaTexture)
    glm::vec2 nextUV;   // the next flipbook frame, blended in by flipbookRate
    uint32_t normal;   // world normal for lit batches: xyz as unorm8 mapping -1..1
    uint32_t params;   // two halves (packHalf2x16): x flipbook rate 0..1, y alpha threshold
    // World tangent (the texture's +u direction), packed like normal: distortion batches
    // displace the scene along it and the binormal (normal x tangent).
    uint32_t tangent;
    glm::vec2 distortionUV;   // kParticleUVDistortion: ParticleBatch::uvDistortionTexture
    glm::vec2 blendUV;   // kParticleBlendTexture: ParticleBatch::blendTexture
    glm::vec2 blendAlphaUV;   // ParticleBatch::blendAlphaTexture
    glm::vec2 blendDistortionUV;   // ParticleBatch::blendDistortionTexture
};
static_assert(sizeof(ParticleVertex) == 84, "ParticleVertex is 84 bytes");

// PT7: one camera-facing sprite, which the vertex shader turns into its quad (6 vertices,
// no index buffer), instead of four ParticleVertex built on the CPU. Only plain sprites
// (Effekseer's unlit basic shader, Billboard or RotatedBillboard, one colour, a
// rectangle) use it; everything else keeps the triangle path. The corners are
//   centre + R * (+-halfSize.x) + U * (+-halfSize.y), R and U from particleSpriteAxes,
// in Effekseer's order: lower left, lower right, upper left, upper right.
struct ParticleSprite {
    glm::vec3 center;   // world space
    uint32_t color;   // as ParticleVertex::color
    glm::vec2 halfSize;   // metres, along R and U
    float rotation;   // radians around the view axis, from Effekseer's billboard right
    uint32_t params;   // as ParticleVertex::params
    glm::vec4 uvRect;   // min u, min v, max u, max v
    glm::vec4 nextUvRect;   // the next flipbook frame, the same way
};
static_assert(sizeof(ParticleSprite) == 64, "ParticleSprite is 64 bytes");

// Effekseer's billboard axes for a camera looking along `front` (Effekseer's camera
// front, as its renderer takes it from the view matrix: (view[0][2], view[1][2], view[2][2]),
// which points back toward the camera), turned by
// `rotation`: right = R0 cos + U0 sin, up = U0 cos - R0 sin, with
// R0 = normalize(cross(+Y, front)), U0 = normalize(cross(front, R0)).
void particleSpriteAxes(const glm::mat4& view, float rotation, glm::vec3& right, glm::vec3& up);
// The four ParticleVertex the triangle path would have made for a sprite (lower left,
// lower right, upper left, upper right), and the six indices per quad it uses. For
// backends that don't draw sprites (RenderBackend::particleSprites).
void expandParticleSprite(const ParticleSprite& sprite, const glm::mat4& view, ParticleVertex out[4]);
inline constexpr uint32_t kParticleQuadIndices[6] = {3, 1, 0, 3, 0, 2};

enum class ParticleBlend : uint8_t {
    Opaque,   // replaces what's behind
    Alpha,   // the usual "over" blend
    Add,   // brightens: fire, sparks, glows
    Subtract,   // darkens by the color
    Multiply,   // tints what's behind
};

enum class ParticleCull : uint8_t { None, Front, Back };

// Flags in ParticleBatch::flags.
inline constexpr uint32_t kParticleLit = 1u << 0;   // shaded by the light in ParticleDrawList
inline constexpr uint32_t kParticleFlipbookBlend = 1u << 1;   // blend uv and nextUV by the flipbook rate
inline constexpr uint32_t kParticleAlphaTexture = 1u << 2;   // alpha multiplied by alphaTexture's red * alpha
inline constexpr uint32_t kParticleClampUV = 1u << 3;   // clamp uv instead of repeating
inline constexpr uint32_t kParticleAlphaCutoff = 1u << 4;   // discard at or below the vertex alpha threshold
// Heat haze (Effekseer's background distortion, A04): instead of its own colour, the
// batch shows the scene behind it, displaced. The texture's red and green, mapped to
// -1..1 and times the vertex colour's red and green, move the scene's look-up point by
// up to ParticleBatch::distortion metres along the tangent and binormal, as projected
// on screen. Drawn only with the particle_distortion setting on.
inline constexpr uint32_t kParticleDistortion = 1u << 5;
// Flipbook motion vectors (Effekseer's "Motion vectors" interpolation, with
// kParticleFlipbookBlend): instead of a plain cross-fade, each frame is pushed along
// ParticleBatch::motionTexture's vectors toward the other before they blend, so smoke
// and fire move smoothly between frames. The texture's red and green, 0.5 for still,
// map to -1..1 and times motionScale give the uv a pixel moves over one frame. Drawn
// as a cross-fade with the particle_motion_vectors setting off.
inline constexpr uint32_t kParticleFlipbookMotion = 1u << 6;
// Normal-mapped lighting (PT1): a lit batch's normal is bent by ParticleBatch::
// normalTexture (red and green -1..1 along the tangent and binormal, blue rebuilt), so
// smoke is lit with volume rather than as a flat card. Follows particle_lighting.
inline constexpr uint32_t kParticleNormalMap = 1u << 7;
// UV distortion (PT2, Effekseer's): before the colour, alpha and normal textures are read,
// their uv moves by ParticleBatch::uvDistortionTexture's red and green, mapped to -1..1
// (green flipped, as Effekseer), times uvDistortionIntensity (particleUVDistortionOffset).
// Drawn with particle_detail full; basic reads them undistorted.
inline constexpr uint32_t kParticleUVDistortion = 1u << 8;
// Blend texture (PT2, Effekseer's): after the colour (and vertex colour), a second texture,
// read at ParticleVertex::blendUV, is combined by ParticleBatch::blendMode, its alpha times
// blendAlphaTexture's red * alpha, its uv moved by blendDistortionTexture as UV distortion
// moves the colour's (particleTextureBlend). Drawn with particle_detail full.
inline constexpr uint32_t kParticleBlendTexture = 1u << 9;
// Falloff (PT2, Effekseer's, model particles only): the colour moves from falloffBegin where
// the surface faces the camera to falloffEnd edge on, combined by falloffMode after
// lighting; alpha is multiplied by it (particleFalloff). Drawn with particle_detail full.
inline constexpr uint32_t kParticleFalloff = 1u << 10;

// How a blend texture combines with the colour under it: Effekseer's TextureBlendType.
enum class ParticleTextureBlend : uint8_t {
    Alpha,   // over it, by the blend texture's alpha
    Add,   // adds its colour times its alpha
    Subtract,   // takes its colour times its alpha away
    Multiply,   // multiplies by its colour times its alpha
};

// How falloff's colour combines with the surface's: Effekseer's FalloffParameter::BlendType.
enum class ParticleFalloffBlend : uint8_t {
    Add,
    Subtract,
    Multiply,
};

struct ParticleBatch {
    uint32_t firstIndex = 0, indexCount = 0;   // a range of ParticleDrawList::indices
    // PT7: or a range of ParticleDrawList::sprites; a batch has indices or sprites, never both.
    uint32_t firstSprite = 0, spriteCount = 0;
    TextureHandle texture;   // color; 0 is white
    TextureHandle alphaTexture;
    TextureHandle motionTexture;   // kParticleFlipbookMotion: laid out like the color flipbook
    TextureHandle normalTexture;   // kParticleNormalMap: tangent-space normals, read at the color uv
    TextureHandle uvDistortionTexture;   // kParticleUVDistortion: read at ParticleVertex::distortionUV
    float uvDistortionIntensity = 0.0f;   // uv a full offset moves the textures by
    TextureHandle blendTexture;   // kParticleBlendTexture: 0 is white
    TextureHandle blendAlphaTexture;   // its alpha times this one's red * alpha; 0: none
    TextureHandle blendDistortionTexture;   // moves the blend textures' uv; 0: none
    float blendDistortionIntensity = 0.0f;
    ParticleTextureBlend blendMode = ParticleTextureBlend::Alpha;
    // kParticleFalloff: linear colours facing the camera and edge on, and the curve between.
    glm::vec4 falloffBegin{1.0f}, falloffEnd{1.0f};
    float falloffPower = 1.0f;
    ParticleFalloffBlend falloffMode = ParticleFalloffBlend::Add;
    glm::vec2 motionScale{0.0f};   // kParticleFlipbookMotion: uv a full vector moves over one frame
    ParticleBlend blend = ParticleBlend::Alpha;
    ParticleCull cull = ParticleCull::None;
    bool depthTest = true;   // against the scene (reverse-Z)
    bool depthWrite = false;
    // PT7b: drawn at half resolution with particle_resolution half. Only Alpha-blended,
    // undistorted batches of effects marked low_res; set by Effects.
    bool lowRes = false;
    uint32_t flags = 0;
    glm::vec4 tint{1.0f};   // linear, multiplies the color; rgb may exceed 1 for HDR glow
    float emissive = 1.0f;   // multiplies rgb
    glm::vec4 edgeColor{0.0f};   // alpha cutoff edge: rgb (linear, scaled), a = edge width
    // Soft particles (A04), in metres, Effekseer's meaning: the batch fades in over
    // softDistance behind it to the scene surface behind it (no hard seam where smoke
    // meets a wall), and over softNear past softNearOffset from the camera. 0 turns that
    // fade off. Drawn only with the soft_particles setting on.
    float softDistance = 0.0f;
    float softNear = 0.0f, softNearOffset = 0.0f;
    float distortion = 0.0f;   // kParticleDistortion: metres of displacement at full strength
    // What it was sorted by: view distance (metres in front of the camera) of the effect,
    // or of this part of it (Effects' sorting). Batches arrive back to front; renderers keep
    // their order.
    float depth = 0.0f;
};

// How lit batches (kParticleLit) are lit: the player's particle_lighting setting.
enum class ParticleLighting : uint8_t {
    Simple,   // ParticleDrawList's one directional light and ambient
    Scene,   // every light in the frame, point and spot lights through clusters (G11)
};
const char* particleLightingName(ParticleLighting lighting);   // "simple", "scene"

// Which lights' shadows fall on lit particles (PT1): the particle_shadows setting.
enum class ParticleShadows : uint8_t {
    Off,   // none: as before PT1
    Sun,   // directional lights' cascades
    All,   // and spot and point lights' shadow maps
};
const char* particleShadowsName(ParticleShadows shadows);   // "off", "sun", "all"
bool parseParticleShadows(std::string_view text, ParticleShadows& out);

// Effekseer's advanced texture features (PT2): the particle_detail setting. Basic draws
// without UV distortion, blend textures and falloff, as before PT2; full draws them.
enum class ParticleDetail : uint8_t { Basic, Full };
// particle_quality (PT6): how readily effects are skipped, by priority and distance
// (Effects); the renderer draws what it's given either way.
enum class ParticleQuality : uint8_t { Low, Medium, High };
const char* particleQualityName(ParticleQuality quality);   // "low", "medium", "high"
bool parseParticleQuality(std::string_view text, ParticleQuality& out);
const char* particleDetailName(ParticleDetail detail);   // "basic", "full"
bool parseParticleDetail(std::string_view text, ParticleDetail& out);

// particle_resolution (PT7b): full draws every particle at the scene's resolution; half
// draws the batches of effects marked low_res (smoke bodies) into a half-size image and
// blends it back. A performance option for weaker GPUs; no preset uses it.
enum class ParticleResolution : uint8_t { Full, Half };
const char* particleResolutionName(ParticleResolution resolution);   // "full", "half"
bool parseParticleResolution(std::string_view text, ParticleResolution& out);

// The half-size depth image's value for a 2x2 block of full depth: the farthest, which in
// reverse-Z is the smallest (so smoke is never hidden by something that only covers part
// of the block; the composite's weights stop it bleeding over that thing).
float particleHalfDepth(float d00, float d10, float d01, float d11);
// The composite's weights for one full-resolution pixel from its four nearest half pixels:
// bilinear weight times 1 / (0.001 + |fullLinear - halfLinear[i]|), normalised to add up to 1.
// Linear depths are view distances in metres.
void particleUpsampleWeights(const float bilinear[4], float fullLinear, const float halfLinear[4], float out[4]);

// The uv offset UV distortion gives (kParticleUVDistortion; particle.frag does the same,
// as Effekseer's UVDistortionOffset): red and green (0..1) mapped to -1..1, green flipped
// for top-left texture origins, times the intensity.
glm::vec2 particleUVDistortionOffset(glm::vec2 redGreen, float intensity);
// A blend texture over a colour (kParticleBlendTexture; particle.frag does the same, as
// Effekseer's ApplyTextureBlending): the colour's rgb after, its alpha unchanged.
glm::vec3 particleTextureBlend(glm::vec3 color, glm::vec4 blend, ParticleTextureBlend mode);
// Falloff over a lit colour (kParticleFalloff; particle.frag does the same, as Effekseer's
// model shaders): f = clamp(dot(toCamera, normal), 0, 1) ^ power picks between end (0) and
// begin (1); rgb is combined by mode, alpha multiplied.
glm::vec4 particleFalloff(
    glm::vec4 color, glm::vec3 toCamera, glm::vec3 normal, glm::vec4 begin, glm::vec4 end, float power,
    ParticleFalloffBlend mode);

// How far a particle's shadow look-up moves toward the light (metres), so a soft card
// doesn't shadow itself: particle.frag looks the point up at particleShadowPoint.
inline constexpr float kParticleShadowLift = 0.15f;
glm::vec3 particleShadowPoint(glm::vec3 worldPosition, glm::vec3 toLight);
// A normal-mapped particle's normal (kParticleNormalMap; particle.frag does the same): the
// map's red and green (0..1) bend the normal along the tangent and binormal (normal x
// tangent), blue is rebuilt so the result is unit length. No tangent (zero, or along the
// normal): the normal unchanged.
glm::vec3 particleMappedNormal(glm::vec3 normal, glm::vec3 tangent, glm::vec2 mapRedGreen);

// The soft particle fade (particle.frag does the same), Effekseer's: 0 hides the
// fragment, 1 leaves it be. gap: metres from the particle to the scene surface behind it
// (infinite over the sky); z: the particle's distance in front of the camera. Each fade
// whose distance is 0 is off. The result multiplies alpha; every blend mode fades to
// leaving the scene as it was (see docs/Effects.md).
float softParticleFade(float gap, float z, float softDistance, float softNear, float softNearOffset);

// The player's particle settings (Renderer::setParticleSettings). Each feature can be
// turned off; off costs nothing.
struct ParticleSettings {
    bool softParticles = true;   // soft_particles
    bool distortion = true;   // particle_distortion; off skips distortion batches
    ParticleLighting lighting = ParticleLighting::Scene;   // particle_lighting
    bool flipbookMotion = true;   // particle_motion_vectors; off blends flipbook frames by cross-fading
    ParticleShadows shadows = ParticleShadows::All;   // particle_shadows (PT1); off: unshadowed, as before
    ParticleDetail detail = ParticleDetail::Full;   // particle_detail (PT2); basic: as before
    ParticleQuality quality = ParticleQuality::High;   // particle_quality (PT6); high: as authored
    bool gpuSprites = true;   // particle_gpu_sprites (PT7); off: every sprite on the triangle path
    ParticleResolution resolution = ParticleResolution::Full;   // particle_resolution (PT7b)
    bool operator==(const ParticleSettings&) const = default;
};

struct ParticleDrawList {
    std::span<const ParticleVertex> vertices;
    std::span<const uint32_t> indices;   // into vertices, three per triangle
    std::span<const ParticleBatch> batches;
    std::span<const ParticleSprite> sprites;   // PT7: for batches with spriteCount
    glm::mat4 view{1.0f};   // the camera the sprites face (particleSpriteAxes)
    // For lit batches: one directional light and an ambient term, both linear.
    glm::vec3 lightDirection{0.0f, -1.0f, 0.0f};   // where the light shines
    glm::vec3 lightColor{1.0f};
    glm::vec3 ambient{0.2f};
};

// What the renderer did with last frame's particles (Renderer::particleStats), for the
// benchmark and the Stats window. The GPU draw itself is the "particles" pass timing.
struct ParticleStats {
    float uploadMs = 0;   // CPU, main thread: gathering the draw lists and copying them to the GPU
    uint64_t uploadBytes = 0;   // vertices, indices and batch data copied to GPU memory
    uint32_t vertices = 0;
    uint32_t sprites = 0;   // PT7: drawn from one record each by the vertex shader
    uint32_t halfDraws = 0;   // PT7b: batches drawn at half resolution (particle_resolution half)
    uint32_t draws = 0;
    uint32_t softDraws = 0;   // batches faded against the scene's depth
    uint32_t distortionDraws = 0;   // distortion batches drawn
    uint32_t skippedDistortion = 0;   // distortion batches not drawn: particle_distortion off
    uint32_t sceneLitDraws = 0;   // lit batches lit by every light (particle_lighting scene)
    uint32_t motionDraws = 0;   // flipbooks blended along motion vectors (particle_motion_vectors)
    uint32_t shadowedDraws = 0;   // lit batches that take shadows (particle_shadows sun or all)
    uint32_t normalMappedDraws = 0;   // lit batches with a normal map (kParticleNormalMap)
    // PT2 (particle_detail full): draws with UV distortion, a blend texture, falloff.
    uint32_t uvDistortionDraws = 0, blendTextureDraws = 0, falloffDraws = 0;
    bool depthPass = false;   // the frame drew depth-writing batches in a pass of their own first
};

}   // namespace shockwave
