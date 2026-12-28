#pragma once

// Renderer's private state, shared by the Renderer*.cpp files. Not part of the module API.

#include "VulkanRenderer.h"

#include <Core/Jobs.h>
#include <Platform/Window.h>
#include <RHI/Context.h>
#include <RHI/Pipeline.h>
#include <RHI/RenderGraph.h>
#include <RHI/Swapchain.h>
#include <Renderer/Culling.h>

#include <imgui.h>
#include <imgui_impl_vulkan.h>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace shockwave {

namespace detail {

constexpr uint32_t kFramesInFlight = 2;
constexpr uint32_t kMaxMeshes = 65536;
// Scene color, BRDF table, two for bloom: a new bloom chain takes the
// slot the old one isn't using, so it can be made while frames still read the old one.
// Shadow atlases likewise have two pairs of slots, and ambient occlusion two slots.
// A07-A09: two for the transmission pass's copy of the scene, six for the skin targets.
constexpr uint32_t kInternalTextureSlots =
    47;   // the polish pass: decal normal and emissive pairs, -44 to -47   // M2, M3: ten more (GI -34 to -37, sky -38 to -41, SSGI -42, -43)
// Spare bindless slots for textures being replaced (reloads, texture_quality): the new image
// goes into a spare while frames in flight still read the old slot, which becomes a spare
// once they finish. Below the internal slots.
constexpr uint32_t kSpareTextureSlots = 256;
// Material samplers (G02): two banks of kMaxSamplers, so changing anisotropy writes the
// bank no frame in flight is reading.
constexpr uint32_t kSamplerBanks = 2;
// Image-based lighting's cube maps (environment, specular, irradiance) sit beside the
// bindless table in the same set, so they come out of the same descriptor budget.
constexpr uint32_t kEnvironmentCubes = 3;
// The scene renders in HDR; tonemapping to the display happens at the end of the frame.
constexpr VkFormat kSceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr uint32_t kNoGraphImage = UINT32_MAX;   // a render graph image not imported this frame
constexpr VkFormat kMotionFormat = VK_FORMAT_R16G16B16A16_SFLOAT;   // G09's motion vectors
// The tonemapped result at output resolution: what the window or editor viewport shows.
constexpr VkFormat kDisplayFormat = VK_FORMAT_R8G8B8A8_SRGB;

// How one material slot reads its texture. Must match SlotBinding in shaders/draw.glsl.
struct SlotBinding {
    glm::vec2 offset{0.0f};
    glm::vec2 scale{1.0f};
    float rotation = 0.0f;
    uint32_t samplerAndSet = 0;   // bits 0..15: the sampler's bindless slot, bit 16: UV set 1
};
static_assert(sizeof(SlotBinding) == 24, "SlotBinding must match the shader's scalar layout");
constexpr uint32_t kSlotUvSet1 = 0x10000u;
constexpr uint32_t kDrawDerivativeTangents = 1u;   // DrawData::flags; see shaders/mesh.frag

// One entry per draw in the frame's draw table. Must match DrawData in shaders/draw.glsl.
struct DrawData {
    glm::mat4 mvp;
    glm::mat4 model;
    glm::mat4 normalMatrix;
    glm::vec4 tint;
    glm::vec2 uvScale;
    VkDeviceAddress vertexBuffer;
    uint32_t textureIndex;
    float alphaCutoff;
    float roughness;
    float metallic;
    glm::vec3 emissive;
    uint32_t normalTexture;   // 0: none
    uint32_t metallicRoughnessTexture;
    uint32_t emissiveTexture;
    uint32_t occlusionTexture;
    float normalScale;
    float occlusionStrength;
    uint32_t flags;
    VkDeviceAddress uv1Buffer;   // the mesh's second UV set; 0: none
    SlotBinding slots[kMaterialSlots];
    VkDeviceAddress layers;   // this draw's LayerData; 0: no detail or second layer
    // Baked lighting (G05, G06): where the draw's diffuse light from its surroundings comes from.
    VkDeviceAddress lightmapUvBuffer;   // the mesh's lightmap UVs; 0: none
    uint32_t lightmapTexture;   // bindless slot, with kIndirectLightmap
    uint32_t indirectSource;   // kIndirectEnvironment, kIndirectLightmap or kIndirectProbes
    VkDeviceAddress probes;   // this draw's ProbeData, with kIndirectProbes
    // Local reflection probes (G07): index + 1 in the frame's table of the first (low 16
    // bits) and second (high 16); 0: the global environment only.
    uint32_t reflections;
    uint32_t decalLayers;   // G08: receiver layer bits; 0 for blended draws
    // G09: last frame's unjittered view projection times its model matrix, and its vertices
    // then (0: the same as vertexBuffer). history 0: no previous pose, no motion.
    glm::mat4 previousMvp;
    VkDeviceAddress previousVertexBuffer;
    uint32_t history;
    float wind;   // W2a: DrawMaterial::wind; 0: still
    VkDeviceAddress shading;   // A07-A09: this draw's ShadingData; 0: standard without a coat
    float windPhase, previousWindPhase;   // W2a: wind time * rate, this frame and last
    float parallaxScale;   // M5: 0 flat, or the parallax setting is off
    uint32_t pad2;
};
static_assert(
    offsetof(DrawData, vertexBuffer) == 216 && offsetof(DrawData, emissive) == 240 &&
        offsetof(DrawData, normalTexture) == 252 && offsetof(DrawData, occlusionStrength) == 272 &&
        offsetof(DrawData, uv1Buffer) == 280 && offsetof(DrawData, slots) == 288 && offsetof(DrawData, layers) == 408 &&
        offsetof(DrawData, lightmapUvBuffer) == 416 && offsetof(DrawData, indirectSource) == 428 &&
        offsetof(DrawData, probes) == 432 && offsetof(DrawData, reflections) == 440 &&
        offsetof(DrawData, previousMvp) == 448 && offsetof(DrawData, previousVertexBuffer) == 512 &&
        offsetof(DrawData, history) == 520 && offsetof(DrawData, wind) == 524 && offsetof(DrawData, shading) == 528 &&
        offsetof(DrawData, windPhase) == 536 && sizeof(DrawData) == 552,
    "DrawData must match the shader's scalar layout");
constexpr uint32_t kIndirectEnvironment = 0u, kIndirectLightmap = 1u,
                   kIndirectProbes = 2u;   // DrawData::indirectSource
// A draw's probe sample: irradiance / pi spherical harmonics (Assets/LightingData.h order),
// in a table of its own like LayerData. Must match ProbeData in shaders/draw.glsl.
struct ProbeData {
    glm::vec4 sh[9];   // rgb; w unused
};
static_assert(sizeof(ProbeData) == 144, "ProbeData must match the shader's scalar layout");

// A draw's detail layer and second layer (A02), in a table of their own so draws without
// them don't carry the weight. Must match LayerData in shaders/draw.glsl.
constexpr uint32_t kLayerDetail = 1u, kLayerSecond = 2u;   // LayerData::flags
constexpr uint32_t kLayerDetailDerivativeTangents = 4u, kLayerSecondDerivativeTangents = 8u;
struct LayerData {
    uint32_t detailColor, detailNormal, detailMask;   // bindless slots; 0: white (detailNormal: none)
    uint32_t detailMaskChannel;
    float detailStrength, detailNormalScale, detailRoughness, detailRoughnessStrength;
    glm::vec2 detailFade;
    uint32_t layerMask, layerBaseColor, layerNormal, layerMetallicRoughness;
    uint32_t layerMaskSource;   // 0..3 the mask texture's channel, 4..6 the vertex colour's
    uint32_t flags;
    glm::vec4 layerBaseColorFactor;
    float layerMetallic, layerRoughness, layerNormalScale, pad;
    SlotBinding slots[kLayerSlots];
};
static_assert(
    offsetof(LayerData, detailFade) == 32 && offsetof(LayerData, layerBaseColorFactor) == 64 &&
        offsetof(LayerData, slots) == 96 && sizeof(LayerData) == 264,
    "LayerData must match the shader's scalar layout");
constexpr uint32_t kNoLayers = 0xFFFFFFFFu;

// A draw's shading family (A07-A09), in a table of its own like LayerData. Must match
// ShadingData in shaders/draw.glsl.
constexpr uint32_t kShadingCoat = 1u, kShadingCoatDerivativeTangents = 2u, kShadingThin = 4u, kShadingAnisotropic = 8u,
                   kShadingSkinDiffusion = 16u, kShadingRefract = 32u, kShadingRoughTaps = 64u,
                   kShadingSimplifiedGlass = 128u, kShadingWaterLow = 256u;
struct ShadingData {
    uint32_t family;   // ShadingFamily
    uint32_t flags;
    float clearcoat, clearcoatRoughness, clearcoatNormalScale;
    uint32_t clearcoatTexture, clearcoatNormalTexture, transmissionTexture;   // bindless slots
    float transmission, ior, thickness, hairAnisotropy;
    glm::vec3 absorption;
    uint32_t hairDirection;
    glm::vec3 skinRadius;   // metres, times the strength
    float skinMaxPixels;
    uint32_t skinReceiver;
    float pad;
    VkDeviceAddress terrain;   // family terrain: its TerrainShadingData (W1b); 0: none
    glm::vec3 waterShallow;   // family water (W3)
    float waterDepthFade;
    glm::vec3 waterDeep;
    float waterClarity;
    float waterInverseRippleScale, waterRippleSpeed, waterFoamDistance;
    uint32_t waterNormalTexture;   // bindless slot; 0: flat
    VkDeviceAddress graph;   // a material graph's GraphShadingData (W4); 0: none
    SlotBinding slots[kShadingSlots];
};
static_assert(
    offsetof(ShadingData, absorption) == 48 && offsetof(ShadingData, skinRadius) == 64 &&
        offsetof(ShadingData, skinReceiver) == 80 && offsetof(ShadingData, terrain) == 88 &&
        offsetof(ShadingData, waterShallow) == 96 && offsetof(ShadingData, waterNormalTexture) == 140 &&
        offsetof(ShadingData, graph) == 144 && offsetof(ShadingData, slots) == 152 && sizeof(ShadingData) == 248,
    "ShadingData must match the shader's scalar layout");

// A material graph's values (W4), in a table of its own pointed at by ShadingData::graph.
// Must match GraphShadingData in shaders/draw.glsl.
struct GraphShadingData {
    glm::vec4 params[16];
    uint32_t textures[16];
    uint32_t samplers[16];
};
static_assert(
    sizeof(GraphShadingData) == 384 && kGraphSlots == 16, "GraphShadingData must match the shader's scalar layout");

// A painted terrain draw's layers (W1b, Renderer/Shading.h TerrainShading), in a table of its
// own, pointed at by ShadingData::terrain. Must match TerrainShadingData in shaders/draw.glsl.
constexpr uint32_t kTerrainLow = 1u;   // terrain_quality low: two heaviest layers, no normal maps
constexpr uint32_t kTerrainTriplanar = 2u;   // the triplanar setting: steep slopes projected from the side
struct TerrainLayerData {
    uint32_t baseColor, normal, metallicRoughness;   // bindless slots; 0: white (normal: none)
    uint32_t sampler;
    glm::vec4 baseColorFactor;
    float roughness, metallic, normalScale;
    float inverseUvMetres;
};
struct TerrainShadingData {
    uint32_t weights;   // bindless slot of the RGBA8 weights
    uint32_t layers;   // bit i: layer i is sampled
    uint32_t flags;   // kTerrain*
    uint32_t weightsSampler;
    glm::vec2 weightScale, weightOffset;   // weights uv = world XZ * scale + offset
    glm::vec2 corner;   // world XZ of the terrain's corner, where layer UVs start
    glm::vec2 pad2;
    TerrainLayerData layer[kTerrainLayerCount];
};
static_assert(
    sizeof(TerrainLayerData) == 48 && offsetof(TerrainShadingData, layer) == 48 && sizeof(TerrainShadingData) == 240,
    "TerrainShadingData must match the shader's scalar layout");
// The skin blur's per-receiver spread (shaders/skin.frag), receiver ids 1..255.
struct SkinProfile {
    glm::vec3 radius;   // metres per channel
    float maxPixels;
};
static_assert(sizeof(SkinProfile) == 16, "SkinProfile must match shaders/skin.frag");
constexpr uint32_t kMaxSkinReceivers = 255;

// Shadow maps hold reverse-Z depth, like the scene: cleared to 0, closer is greater.
constexpr VkFormat kShadowFormat = VK_FORMAT_D32_SFLOAT;
constexpr uint32_t kMaxCascades = 4;
constexpr uint32_t kMaxLocalShadowViews = 64;   // tiles in the spot/point light atlas
constexpr uint32_t kMaxShadowViews = kMaxCascades + kMaxLocalShadowViews;
constexpr uint32_t kNoShadow = 0xFFFFFFFFu;
constexpr uint32_t kNoSkin = 0xFFFFFFFFu;

// Must match LightData and FrameBuffer in shaders/frame.glsl.
struct LightData {
    glm::vec3 position;
    uint32_t type;
    glm::vec3 direction;
    float range;
    glm::vec3 color;
    float cosOuter;
    float cosInner;
    uint32_t shadowView;   // first ShadowView (point lights: six, one per cube face); kNoShadow: none
    float shadowStrength;
    float shadowSoftness;   // filter radius in shadow map texels
    float shadowBias;   // normal offset, in shadow map texels
    float sourceSize;   // M4: the sun's angular diameter (radians) for soft shadows; 0: fixed softness
    float pad[2];
};
static_assert(sizeof(LightData) == 80, "LightData must match the shader's scalar layout");
// One shadow map: a sun cascade, a spot light, or one face of a point light.
struct ShadowView {
    glm::mat4 viewProjection;
    glm::vec4 rect;   // where it is in its atlas: uv offset (xy) and scale (zw)
    float texelSize;   // world size of a texel: at distance 1 for perspective views
    uint32_t perspective;
    float pad[2];
};
static_assert(sizeof(ShadowView) == 96, "ShadowView must match the shader's scalar layout");
struct FrameData {
    glm::vec3 cameraPosition;
    uint32_t lightCount;
    glm::vec3 skyAmbient;
    uint32_t debugView;
    glm::vec3 groundAmbient;
    uint32_t cascadeCount;
    glm::vec3 cameraForward;
    float shadowDistance;
    glm::vec4 cascadeEnds;   // view depth where each cascade ends
    uint32_t cascadeAtlas;   // bindless slots of the two shadow atlases
    uint32_t localAtlas;
    uint32_t shadowTaps;   // filter samples per lookup
    uint32_t brdfTable;   // bindless slot of image-based lighting's BRDF table
    VkDeviceAddress shadowViews;
    float specularLevels;   // mip levels of the prefiltered specular cube
    uint32_t aoTexture;   // bindless slot of the final ambient occlusion; 0: none this frame
    // The screen-space contract's (G03, Renderer/ScreenSpace.h): the camera's as rasterized
    // (with TAA, projection is jittered: Renderer/Temporal.h).
    glm::mat4 view;
    glm::mat4 projection;
    glm::mat4 inverseProjection;
    glm::vec2 renderSize;   // the scene targets' size in pixels
    float aoRadius;   // metres
    float aoIntensity;
    VkDeviceAddress reflectionProbes;   // the frame's ReflectionProbeData table (G07)
    uint32_t reflectionProbeCount;
    uint32_t decalAlbedo;   // G08: bindless slots of the decal buffers; 0: no decals this frame
    uint32_t decalMaterial;
    glm::vec2 jitter;   // G09: this frame's camera jitter in pixels; 0 without TAA
    // G11: the light table starts with its directional lights; local lights follow.
    uint32_t directionalCount;
    // G11: the cluster lists (Renderer/Clusters.h), 0: every pixel loops over every light.
    VkDeviceAddress clusters;
    uint32_t clusterTile;   // pixels
    uint32_t clusterTilesX, clusterTilesY, clusterSlices;
    float clusterNear, clusterFar;   // positive view distances
    // A06: fog (Shaders/fog.glsl, RendererPostProcess.cpp). fogMode: kFogNone, ...
    uint32_t fogMode;
    float fogDensity, fogHeightFalloff, fogBaseHeight, fogMaxDensity;
    glm::vec3 fogColor;
    float fogAlbedo, fogAnisotropy, fogStart, fogSkyDistance;
    float fogVolumetricDistance;
    uint32_t froxelTile, froxelTilesX, froxelTilesY, froxelSlices;
    float froxelNear;
    VkDeviceAddress froxels;
    // A07b: the transmission pass's copy of the scene and the scene's depth; 0: no pass.
    uint32_t transmissionBackground;
    uint32_t sceneDepth;
    float transmissionLevels;
    // V4: bindless slot of the contact shadows and the light they belong to; 0: none.
    uint32_t contactShadowTexture;
    uint32_t contactShadowLight;
    // V1: bindless slot of the screen-space reflections (premultiplied, with mips); 0: none.
    uint32_t ssrTexture;
    float ssrLevels;
    uint32_t screenPad;
    // M2b: global illumination's probes (shaders/gi.glsl); giMode 0: none this frame.
    uint32_t giMode;
    glm::uvec3 giProbes;
    glm::vec3 giOrigin;
    float giIntensity;
    glm::vec3 giSpacing;
    uint32_t giIrradiance;
    uint32_t giDepth;
    uint32_t giTilesX;
    float giNormalBias, giViewBias;
    glm::uvec2 giOffsets;   // a VkDeviceAddress, split (frame.glsl reads it as uvec2)
    uint32_t ssgiTexture;   // M2a
    float specularOcclusion;
    // M3: the physical sky.
    glm::vec3 sunDirection;
    uint32_t skyMode;
    glm::vec3 sunIlluminance;
    uint32_t skyTransmittance;
    uint32_t skyMultiScatter;
    uint32_t skyView;
    uint32_t cloudTexture;
    float skyIntensity;
    float atmosphereDensity;
    float atmosphereHaze;
    float sunAngularRadius;
    float cameraAltitude;
    // M4, M5.
    uint32_t softShadows;
    uint32_t parallaxSteps;
    // The polish pass: bindless slots of the decal normal and emissive buffers; 0: none.
    uint32_t decalNormal, decalEmissive;
};
static_assert(
    sizeof(FrameData) == 656 && offsetof(FrameData, giMode) == 496 && offsetof(FrameData, giOffsets) == 560 &&
        offsetof(FrameData, sunDirection) == 576 && offsetof(FrameData, softShadows) == 640 &&
        offsetof(FrameData, contactShadowTexture) == 476 && offsetof(FrameData, ssrLevels) == 488 &&
        offsetof(FrameData, transmissionBackground) == 464 && offsetof(FrameData, fogMode) == 384 &&
        offsetof(FrameData, froxels) == 456 && offsetof(FrameData, fogColor) == 404 &&
        offsetof(FrameData, decalAlbedo) == 332 && offsetof(FrameData, shadowViews) == 96 &&
        offsetof(FrameData, view) == 112 && offsetof(FrameData, renderSize) == 304 &&
        offsetof(FrameData, reflectionProbes) == 320 && offsetof(FrameData, jitter) == 340 &&
        offsetof(FrameData, clusters) == 352 && offsetof(FrameData, clusterFar) == 380,
    "FrameData must match the shader's scalar layout (Shaders/frame.glsl)");
// A local reflection probe as the shaders read it (G07). Must match ReflectionProbeData in
// shaders/reflection.glsl.
struct ReflectionProbeData {
    glm::mat4 worldToBox;   // rigid
    glm::vec3 halfExtents;   // metres
    float blendDistance;
    glm::vec3 capturePosition;
    uint32_t cube;   // slot in the cube table (binding 7); kNoCube: not loaded
    int32_t priority;
    uint32_t pad[3];
};
static_assert(sizeof(ReflectionProbeData) == 112, "ReflectionProbeData must match the shader's scalar layout");
constexpr uint32_t kNoCube = 0xFFFFFFFFu;
// Cube texture slots: room for every probe twice, so a new capture loads completely beside
// the one it replaces.
constexpr uint32_t kReflectionCubeSlots = 2 * kMaxReflectionProbes;
constexpr VkDeviceSize kShadowViewsOffset = sizeof(FrameData) + sizeof(LightData) * kMaxLights;
constexpr VkDeviceSize kReflectionProbesOffset = kShadowViewsOffset + sizeof(ShadowView) * kMaxShadowViews;
// A decal as the decal pass reads it (G08). Must match DecalData in shaders/decal.glsl.
struct DecalData {
    glm::mat4 boxToWorld;
    glm::mat4 worldToBox;
    glm::vec4 color;
    glm::vec3 facing;
    float fadeStartCos;
    uint32_t texture;
    uint32_t channels;
    uint32_t receiverMask;
    float roughness;
    float metallic;
    uint32_t normalTexture;   // bindless slot; with kDecalNormal
    uint32_t emissiveTexture;   // bindless slot; with kDecalEmissive
    float normalScale;
    glm::vec3 emissive;   // linear HDR
    float pad;
};
static_assert(sizeof(DecalData) == 208, "DecalData must match the shader's scalar layout");
// The most decals a frame draws: decals_quality high's budget.
constexpr uint32_t kMaxDrawnDecals = 1024;
constexpr VkDeviceSize kDecalsOffset = kReflectionProbesOffset + sizeof(ReflectionProbeData) * kMaxReflectionProbes;
constexpr VkDeviceSize kSkinProfilesOffset = kDecalsOffset + sizeof(DecalData) * kMaxDrawnDecals;
// Local fog volumes (the polish pass, fog_volumes): Shaders/fog.comp's FogVolume, scalar layout.
struct FogVolumeData {
    glm::mat4 worldToLocal;   // to the unit box [-0.5, 0.5]^3
    glm::vec3 center;   // a bounding sphere, for the cheap test first
    float radius;
    glm::vec3 albedo;
    float density;
    glm::vec3 emissive;   // per unit density
    float edgeFade;
    uint32_t shape;   // 0 box, 1 sphere
    uint32_t pad[3];
};
static_assert(sizeof(FogVolumeData) == 128, "FogVolumeData must match the shader's scalar layout");
constexpr VkDeviceSize kFogVolumesOffset = kSkinProfilesOffset + sizeof(SkinProfile) * (kMaxSkinReceivers + 1);
constexpr VkDeviceSize kFrameDataSize = kFogVolumesOffset + sizeof(FogVolumeData) * kMaxFogVolumes;

// Must match the push constants in shaders/shadow.vert and shadow.frag.
struct ShadowPushConstants {
    VkDeviceAddress drawBuffer;
    uint64_t pad;
    glm::mat4 viewProjection;
};
static_assert(sizeof(ShadowPushConstants) == 80, "ShadowPushConstants must match the shadow shaders");

struct DrawPushConstants {
    VkDeviceAddress drawBuffer;
    VkDeviceAddress frameBuffer;
};

// Must match the push constants in shaders/tonemap.frag.
struct TonemapPushConstants {
    glm::vec2 outputSize;
    uint32_t sceneTexture;
    float exposureScale;
    uint32_t tonemapper;
    uint32_t bloomTexture;   // the bloom chain's top level
    float bloomIntensity;   // 0: none
    float autoExposure;   // A05: 0 manual .. 1 metered
    glm::mat3 whiteBalance;   // A05: identity for none
    uint32_t lutTexture[2];   // A05: LUT atlases; 0 none
    uint32_t lutSize[2];   // entries a side; kLutLinear: on linear values
    float lutWeight[2];
    uint32_t grainSeed;   // M1: changes every frame so film grain moves
    VkDeviceAddress exposure;   // A05: ExposureState; 0 without metering
    float manualEv;
    // M1, each two halves (glm::packHalf2x16): contrast and saturation (1, 1: none), the
    // vignette's intensity and smoothness, film grain and chromatic aberration (0: none).
    uint32_t grade;
    uint32_t vignette;
    uint32_t lens;
};
static_assert(
    sizeof(TonemapPushConstants) == 120 && offsetof(TonemapPushConstants, grade) == 108 &&
        offsetof(TonemapPushConstants, exposure) == 96 && offsetof(TonemapPushConstants, whiteBalance) == 32 &&
        offsetof(TonemapPushConstants, lutWeight) == 84,
    "TonemapPushConstants must match shaders/tonemap.frag");
constexpr uint32_t kLutLinear = 0x80000000u;
// Must match ExposureReadback in shaders/exposure.glsl.
struct ExposureReadback {
    float ev, target, meanLog2;
    uint32_t valid, clamped, total, resets, pad;
};
// ExposureState in shaders/exposure.glsl: the histogram, then the state.
constexpr VkDeviceSize kExposureStateBytes = kExposureBins * 4 + 9 * 4;

// Must match the push constants in shaders/grid.vert and grid.frag.
struct GridPushConstants {
    glm::mat4 viewProjection;
    glm::vec4 cameraPosition;   // xyz; w: half the quad's size (the fade distance)
    glm::vec4 params;   // x: cell size, y: cells per major line, z: opacity
};
static_assert(sizeof(GridPushConstants) == 96, "GridPushConstants must match the grid shaders");

// Must match the push constants in shaders/ui.vert and ui.frag.
struct UiPushConstants {
    glm::mat4 transform;   // output pixels to clip space, after any CSS transform
    VkDeviceAddress vertices;
    uint32_t texture;
    uint32_t pad;
};
static_assert(sizeof(UiPushConstants) == 80, "UiPushConstants must match the UI shaders");
// The game UI is blended in sRGB like a browser, so it draws through a UNORM view of the
// sRGB display image.
constexpr VkFormat kUiTargetFormat = VK_FORMAT_R8G8B8A8_UNORM;
// The Vulkan format a portable texture format uploads as (RendererOptimisation.cpp).
VkFormat vulkanFormat(TextureFormat format, bool srgb);

inline constexpr uint32_t kNoCull = ~0u;
// One draw occlusion culling tests (G12). Must match CullDraw in shaders/cull.comp.
struct CullDraw {
    glm::vec4 sphere;   // world space
    uint32_t drawIndex, indexCount, firstIndex, pad;
};
static_assert(sizeof(CullDraw) == 32, "CullDraw must match shaders/cull.comp");
struct DrawCommand {
    DrawData data;
    glm::vec4 bounds;   // world-space bounding sphere: center, radius
    VkBuffer indexBuffer;
    uint32_t firstIndex = 0;   // in indexBuffer: the level of detail picked (pickLod)...
    uint32_t fullIndexCount = 0;   // ...and the full mesh's count when it's a simpler one
    uint32_t indexCount;
    uint32_t drawIndex = 0;   // its entry in the frame's draw table, once gathered
    // Skinned draws (RendererSkinning.cpp): which DrawList, and which SkinJob in it.
    uint32_t skinList = 0, skin = kNoSkin;
    // Draws with a detail or second layer: which LayerData in the same DrawList.
    uint32_t layers = kNoLayers;
    // Draws lit by probes: which ProbeData in the same DrawList.
    uint32_t probes = kNoLayers;
    // Draws with a shading family or a coat (A07-A09): which ShadingData in the same DrawList.
    uint32_t shading = kNoLayers;
    // Painted terrain draws (W1b): which TerrainShadingData in the same DrawList.
    uint32_t terrain = kNoLayers;
    // Material graph draws (W4): which GraphShadingData in the same DrawList, and the
    // graph's shader (0: the engine's own), whose pipelines it's drawn with.
    uint32_t graph = kNoLayers;
    uint32_t surfaceShader = 0;
    bool doubleSided = false, blend = false, mirrored = false, castShadows = true;
    // Glass (drawn see-through: blend is set too), and skin that may diffuse (A07b, A08).
    bool transmission = false, skinDiffusion = false;
    // In the camera's view. Draws outside it stay in the draw table: they may still cast
    // shadows into the view.
    bool visible = true;
    float depth = 0.0f;
    // Its indirect command in this frame's occlusion culling (G12); kNoCull: drawn directly.
    uint32_t cullSlot = kNoCull;
    // Which object this is across frames (RenderTypes.h). drawIndex is only its place in
    // this frame's sorted table: per-object history must be found by key, never by index.
    RenderInstanceKey key;
};

// Records a pass's draws (G12). Consecutive draws that are neighbours in the frame's draw
// table and draw the same index range with the same pipeline go out as one instanced call:
// the shaders find each instance's DrawData by gl_InstanceIndex, which counts from
// firstInstance, so every merged draw keeps its own transform, material and vertices.
// merge false issues one call per draw, as before G12.
class DrawBatcher {
public:
    // bound: the pipeline already bound, if any; add() with VK_NULL_HANDLE keeps it.
    DrawBatcher(VkCommandBuffer cmd, bool merge, DrawStats& stats, VkPipeline bound = VK_NULL_HANDLE)
        : m_cmd(cmd), m_merge(merge), m_stats(stats), m_boundPipeline(bound) {}
    ~DrawBatcher() { flush(); }
    DrawBatcher(const DrawBatcher&) = delete;
    DrawBatcher& operator=(const DrawBatcher&) = delete;
    void add(VkPipeline pipeline, const DrawCommand& draw);
    void flush();
    // Someone else bound a pipeline and index buffer since: forget what's bound.
    void rebind(VkPipeline bound) {
        flush();
        m_boundPipeline = bound;
        m_boundIndices = VK_NULL_HANDLE;
    }

private:
    VkCommandBuffer m_cmd;
    bool m_merge;
    DrawStats& m_stats;
    VkPipeline m_boundPipeline;
    VkBuffer m_boundIndices = VK_NULL_HANDLE;
    // The call being gathered.
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkBuffer m_indices = VK_NULL_HANDLE;
    uint32_t m_firstIndex = 0, m_indexCount = 0, m_firstInstance = 0, m_count = 0;
};

// One shadow map to draw this frame: where in which atlas, from where, and which draws.
struct ShadowPass {
    glm::mat4 viewProjection;
    VkRect2D rect;
    float depthBias = 0;   // reverse-Z: negative pushes surfaces away from the light
    float slopeBias = 0;
    std::vector<uint32_t> draws;   // indices into gatheredDraws
};

// Shadow map settings for a ShadowQuality.
struct ShadowConfig {
    uint32_t cascadeSize = 0;   // one cascade's tile; the atlas holds 2 x 2
    uint32_t tileSize = 0;   // one spot light or point light face
    uint32_t localAtlasSize = 0;
    uint32_t taps = 0;
};
ShadowConfig shadowConfig(ShadowQuality quality);

// A skinned draw's vertices, skinned on the GPU before anything draws them.
struct SkinJob {
    uint32_t mesh;
    uint32_t firstJoint;   // in its DrawList's joints
    uint32_t jointCount;
};

// Frustum (Renderer/Culling.h): the camera's culls the scene's draws (drawMesh); each
// shadow map's culls its casters.

// One per thread so drawMesh never takes a lock on the hot path.
struct alignas(64) DrawList {
    std::vector<DrawCommand> commands;
    std::vector<SkinJob> skins;
    std::vector<glm::mat4> joints;
    std::vector<LayerData> layers;
    std::vector<ProbeData> probes;
    std::vector<ShadingData> shading;
    std::vector<TerrainShadingData> terrain;
    std::vector<GraphShadingData> graphs;
};

// Must match the push constants in shaders/skinning.comp.
struct SkinningPushConstants {
    VkDeviceAddress source;   // the mesh's vertices
    VkDeviceAddress skin;   // its VertexSkins
    VkDeviceAddress joints;   // this draw's joint matrices
    VkDeviceAddress target;   // where the skinned vertices go
    uint32_t vertexCount;
    uint32_t jointCount;
};
static_assert(sizeof(SkinningPushConstants) == 40, "SkinningPushConstants must match skinning.comp");

struct Mesh {
    vk::Buffer vertices;
    vk::Buffer indices;
    VkDeviceAddress vertexAddress = 0;
    // Simpler levels of detail (setMeshLods): ranges of their own index buffer.
    vk::Buffer lodIndices;
    std::array<MeshLod, kMaxMeshLods> lods{};
    uint32_t lodCount = 0;
    uint32_t indexCount = 0;
    glm::vec4 bounds{0.0f};   // bounding sphere in mesh space: center, radius
    // Skinned meshes only: one VertexSkin per vertex (setMeshSkin).
    vk::Buffer skin;
    VkDeviceAddress skinAddress = 0;
    uint32_t vertexCount = 0;
    // A second UV set (setMeshUv1), one vec2 per vertex.
    vk::Buffer uv1;
    VkDeviceAddress uv1Address = 0;
    // Baked receivers' lightmap UVs (setMeshLightmapUv), one vec2 per vertex.
    vk::Buffer lightmapUv;
    VkDeviceAddress lightmapUvAddress = 0;
};

// Records a layout transition with synchronization2.
inline void transitionImage(
    VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
    VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
    uint32_t baseMip = 0, uint32_t mipCount = VK_REMAINING_MIP_LEVELS, uint32_t layerCount = 1) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, baseMip, mipCount, 0, layerCount};

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

inline std::string shaderPath(const char* name) {
    // Shaders are compiled next to the executable (build/bin/shaders), so lookup
    // doesn't depend on the working directory.
    return std::string(SDL_GetBasePath()) + "shaders/" + name + ".spv";
}

}   // namespace detail

using namespace detail;

struct VulkanRenderer::Impl {
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore imageAcquired = VK_NULL_HANDLE;   // binary: swapchain acquire requires it
        vk::Buffer drawBuffer;   // this frame's draw table, persistently mapped
        DrawData* drawData = nullptr;
        VkDeviceAddress drawAddress = 0;
        uint32_t drawCapacity = 0;
        vk::Buffer layerBuffer;   // this frame's LayerData, persistently mapped
        LayerData* layerData = nullptr;
        VkDeviceAddress layerAddress = 0;
        uint32_t layerCapacity = 0;
        vk::Buffer shadingBuffer;   // this frame's ShadingData (A07-A09), persistently mapped
        ShadingData* shadingData = nullptr;
        VkDeviceAddress shadingAddress = 0;
        uint32_t shadingCapacity = 0;
        vk::Buffer terrainBuffer;   // this frame's TerrainShadingData (W1b), persistently mapped
        TerrainShadingData* terrainData = nullptr;
        VkDeviceAddress terrainAddress = 0;
        uint32_t terrainCapacity = 0;
        vk::Buffer graphBuffer;   // this frame's GraphShadingData (W4), persistently mapped
        GraphShadingData* graphData = nullptr;
        VkDeviceAddress graphAddress = 0;
        uint32_t graphCapacity = 0;
        vk::Buffer probeBuffer;   // this frame's ProbeData, persistently mapped
        ProbeData* probeData = nullptr;
        VkDeviceAddress probeAddress = 0;
        uint32_t probeCapacity = 0;
        vk::Buffer frameBuffer;   // lights and camera, persistently mapped
        uint8_t* frameData = nullptr;
        VkDeviceAddress frameAddress = 0;
        VkQueryPool timestamps = VK_NULL_HANDLE;   // GPU timers for this frame's passes
        std::vector<std::string> timedPasses;   // what they timed, in order; empty: nothing to read
        // Game UI geometry, written by drawUi while the GPU is done with this slot.
        vk::Buffer uiVertexBuffer, uiIndexBuffer;
        UiVertex* uiVertices = nullptr;
        uint32_t* uiIndices = nullptr;
        VkDeviceAddress uiVertexAddress = 0;
        size_t uiVertexCapacity = 0, uiIndexCapacity = 0;
        // Skinning (RendererSkinning.cpp): this frame's joint matrices, written by the CPU,
        // and the skinned vertices the compute pass writes for the scene and shadows.
        vk::Buffer jointBuffer, skinnedBuffer;
        vk::BufferState skinnedState;   // the render graph's, reset when the buffer is replaced
        glm::mat4* joints = nullptr;
        VkDeviceAddress jointAddress = 0, skinnedAddress = 0;
        size_t jointCapacity = 0, skinnedCapacity = 0;   // matrices; vertices
        // Clustered lighting (RendererClusters.cpp): the lists the cluster pass writes and the
        // scene reads, and the GPU's counts of them, read once this slot's frame finished.
        vk::Buffer clusterBuffer, clusterCounters;
        vk::BufferState clusterState;
        VkDeviceAddress clusterAddress = 0, countersAddress = 0;
        uint64_t clusterCapacity = 0;   // bytes
        uint32_t* counters = nullptr;   // ClusterCounters in clusters.comp
        bool countersPending = false;   // this slot's last frame built lists
        // Auto exposure (RendererPostProcess.cpp): the adapt pass's copy of its state, read
        // back once this slot's frame is done.
        vk::Buffer exposureReadback;
        const ExposureReadback* exposureData = nullptr;
        VkDeviceAddress exposureReadbackAddress = 0;
        bool exposurePending = false;
        // Occlusion culling (RendererCulling.cpp): the draws to test (written here), their
        // indirect commands (written by cull.comp, read by the scene pass) and the GPU's
        // counts, read once this slot's frame finished.
        vk::Buffer cullInput, cullCommands, cullCounters;
        CullDraw* cullData = nullptr;
        uint32_t* cullCounterData = nullptr;
        VkDeviceAddress cullInputAddress = 0, cullCommandsAddress = 0, cullCountersAddress = 0;
        uint32_t cullCapacity = 0;   // draws
        vk::BufferState cullCommandsState;
        bool cullCountersPending = false;
    };

    Window& window;
    JobSystem& jobs;
    std::unique_ptr<vk::Context> context;
    std::unique_ptr<vk::Swapchain> swapchain;
    std::array<Frame, kFramesInFlight> frames{};
    // One per swapchain image: presentation may still be reading a semaphore
    // after its frame finishes on the GPU, so these can't be per frame-in-flight.
    std::vector<VkSemaphore> renderFinished;

    // Timeline semaphore pacing: frame N signals value N when the GPU finishes it.
    // Before reusing a frame slot the CPU waits for value N - kFramesInFlight.
    VkSemaphore frameTimeline = VK_NULL_HANDLE;
    uint64_t frameNumber = 0;

    // Frame pacing: frame N is presented with present id N, so present wait can tell when
    // it reached the screen.
    VkSwapchainKHR presentedSwapchain = VK_NULL_HANDLE;   // the swapchain frameNumber went to
    uint64_t lastPresentTicks = 0;   // SDL performance counter when the last wait returned
    std::vector<PassTiming> passTimings;
    float gpuFrameMs = 0;

    // Bindless texture table: one descriptor set, bound once per frame.
    VkDescriptorSetLayout bindlessLayout = VK_NULL_HANDLE;
    VkDescriptorPool bindlessPool = VK_NULL_HANDLE;
    VkDescriptorSet bindlessSet = VK_NULL_HANDLE;
    VkSampler linearSampler = VK_NULL_HANDLE;
    std::mutex descriptorMutex;   // descriptor writes need host synchronization

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline meshPipeline = VK_NULL_HANDLE;
    VkPipeline meshDoubleSidedPipeline = VK_NULL_HANDLE;
    VkPipeline meshBlendPipeline = VK_NULL_HANDLE;
    VkPipeline meshBlendDoubleSidedPipeline = VK_NULL_HANDLE;
    std::array<VkPipeline, 4> mirroredPipelines{};
    // Opaque without alpha test, so with early depth testing: + 1 double-sided, + 2 mirrored.
    std::array<VkPipeline, 4> solidPipelines{};
    // With the surface prepass (G03): the prepass itself, and the opaque shading over it
    // (depth EQUAL, no writes, reading ambient occlusion). Indexed by prepassIndex.
    // [decal layers (G08) + 2 * motion (G09)][prepassIndex]: which targets it writes besides normals.
    std::array<std::array<VkPipeline, 8>, 4> prepassPipelines{};
    std::array<VkPipeline, 8> depthEqualPipelines{};
    static uint32_t prepassIndex(const DrawCommand& draw) {
        return (draw.data.alphaCutoff >= 0.0f ? 4 : 0) + (draw.mirrored ? 2 : 0) + (draw.doubleSided ? 1 : 0);
    }
    VkPipeline meshPipelineFor(const DrawCommand& draw) const;
    VkPipelineLayout gridLayout = VK_NULL_HANDLE;
    VkPipeline gridPipeline = VK_NULL_HANDLE;
    GridSettings grid;
    VkPipelineLayout tonemapLayout = VK_NULL_HANDLE;
    VkPipeline tonemapPipeline = VK_NULL_HANDLE;

    // Shadows: one atlas for the sun's cascades, one for spot and point lights, both
    // sampled through the bindless table with a comparison sampler.
    ShadowQuality shadowQuality = ShadowQuality::High;
    ShadowConfig shadowSettings;
    ShadowQuality builtShadowQuality = ShadowQuality::Off;   // what the atlases in use were made for
    bool needsShadowRebuild = false;
    vk::Image cascadeAtlas, localAtlas;
    vk::ImageState cascadeState, localState;
    uint32_t cascadeSlot = 0, localSlot = 0;   // the pair in use
    // Two pairs of slots: new atlases take the pair the old ones (still read by frames in
    // flight) aren't using, and the old ones are retired, so a quality change never waits
    // for the GPU.
    uint32_t shadowSlots[2][2] = {};
    int shadowPair = 0;
    bool shadowPairBusy[2] = {false, false};
    // At a frame boundary: atlases for shadowQuality, the old ones retired. False while
    // both pairs are still in flight (the next frame tries again).
    bool rebuildShadowMaps();
    VkSampler shadowSampler = VK_NULL_HANDLE;
    VkPipelineLayout shadowLayout = VK_NULL_HANDLE;
    VkPipeline shadowPipeline = VK_NULL_HANDLE;   // alpha-tested casters
    VkPipeline shadowDepthOnlyPipeline = VK_NULL_HANDLE;   // every other caster
    std::vector<ShadowPass> cascadePasses, localPasses;   // this frame's
    ShadowStats shadowStats;

    // Lighting for the frame being recorded.
    std::mutex lightMutex;
    std::vector<LightDesc> lights;
    LightingDesc lighting;
    DebugView debugView = DebugView::Lit;
    uint32_t lastLightCount = 0, lastDroppedLights = 0;
    // Levels of detail (RendererOptimisation.cpp): set on the main thread before drawing.
    LodSettings lodSettings;
    LodStats lastLodStats;

    // The frame's passes, rebuilt every frame; image states carry over between frames.
    vk::RenderGraph graph;
    vk::ImageState sceneColorState, sceneDepthState, displayState;
    std::string frameGraphText;
    uint32_t untimedPasses = 0;   // passes past the GPU timer's capacity last frame

    // A screenshot asked for by requestScreenshot, taken at the end of the next frame.
    std::string screenshotPath;
    bool screenshotRequested = false;
    std::string screenshotMessage;

    // Fixed-capacity resource slots. A slot is fully written before its ready flag is
    // set (release), so readers on any thread need no lock.
    std::unique_ptr<Mesh[]> meshes = std::make_unique<Mesh[]>(kMaxMeshes);
    std::unique_ptr<std::atomic<bool>[]> meshReady = std::make_unique<std::atomic<bool>[]>(kMaxMeshes);
    // Indexed by the ids Renderer hands out (RenderBackend.h). Texture 0 is white; the
    // renderer's own bindless slots (scene, shadow atlases) sit at the top of the table.
    std::unique_ptr<vk::Image[]> textures;
    // Slots in the bindless texture array: the renderer's own are the last kInternalTextureSlots,
    // with kSpareTextureSlots below them.
    uint32_t bindlessSlots() const { return context->maxBindlessTextures() - kEnvironmentCubes - kReflectionCubeSlots; }
    uint32_t spareTextureSlots() const { return std::min(kSpareTextureSlots, bindlessSlots() / 8); }
    uint32_t textureCapacity() const { return bindlessSlots() - kInternalTextureSlots - spareTextureSlots(); }
    // Which bindless slot each texture id's current image is in: its own id until it's
    // replaced, then a spare. Shaders get slots, never ids (textureSlot()).
    static constexpr uint32_t kNoSlot = UINT32_MAX;
    std::unique_ptr<std::atomic<uint32_t>[]> textureSlots;
    std::mutex textureSlotMutex;
    std::vector<uint32_t> freeTextureSlots;   // spares, and slots whose old image has been freed
    uint32_t textureSlot(uint32_t id) const {
        const uint32_t slot = id < textureCapacity() ? textureSlots[id].load(std::memory_order_acquire) : kNoSlot;
        return slot == kNoSlot ? 0 : slot;   // 0: white
    }
    uint32_t takeTextureSlot();   // kNoSlot when none is free
    void publishTexture(uint32_t id, vk::Image& image);

    // ---- Local reflection probes (G07, RendererReflections.cpp) ----
    // Cube textures (TextureShape::Cube) live in a table of their own, binding 7: the slot of
    // each texture id that is one, kNoSlot for the rest. textures[id] holds the image.
    std::unique_ptr<std::atomic<uint32_t>[]> cubeSlots;
    std::vector<uint32_t> freeCubeSlots;   // under textureSlotMutex
    uint32_t cubeSlot(uint32_t id) const {
        return id < textureCapacity() ? cubeSlots[id].load(std::memory_order_acquire) : kNoSlot;
    }
    vk::Image uploadCube(const TextureData& data);
    void publishCube(uint32_t id, vk::Image& image);
    void writeCubeDescriptor(uint32_t slot, VkImageView view);
    // The scene's probes (setReflectionProbes): replaced whole on the main thread, read by
    // drawMesh on any thread.
    std::shared_ptr<const std::vector<ReflectionProbeDesc>> reflectionProbes =
        std::make_shared<const std::vector<ReflectionProbeDesc>>();
    std::atomic<bool> localReflections{true};   // the reflection_probes setting
    void setReflectionProbes(std::span<const ReflectionProbeDesc> probes);
    // The probes a draw with these bounds reads, packed for DrawData::reflections.
    uint32_t pickReflections(const glm::vec4& bounds) const;
    uint32_t writeReflectionProbes(Frame& f);   // into the frame buffer; how many
    // Reflection capture (Renderer::requestSceneCapture): the next frame's HDR scene colour,
    // copied after the scene pass and read back once the frame is done.
    std::atomic<bool> captureRequested{false};
    SceneCapture capture;
    vk::Buffer captureBuffer;
    VkExtent2D captureExtent{};
    void recordCaptureCopy(VkCommandBuffer cmd);
    void finishCapture();

    // ---- Material samplers (G02) ----
    // Indexed by SamplerHandle; slot id + bank * kMaxSamplers in binding 6.
    std::mutex samplerMutex;
    std::vector<SamplerDesc> samplerDescs{SamplerDesc{}};
    std::array<std::array<VkSampler, kMaxSamplers>, kSamplerBanks> samplerObjects{};
    uint32_t samplerBank = 0;
    bool samplerBankBusy[kSamplerBanks] = {false, false};
    uint32_t anisotropy = 16;   // the setting
    std::atomic<bool> materialDetail{true};   // material_quality high (A02)
    bool needsSamplerRebuild = false;
    float effectiveAnisotropy(const SamplerDesc& desc) const;
    VkSampler makeSampler(const SamplerDesc& desc);
    void writeSamplerDescriptor(uint32_t slot, VkSampler sampler);
    void createSampler(SamplerHandle handle, const SamplerDesc& desc);
    void setAnisotropy(uint32_t value);
    void rebuildSamplers();   // at a frame boundary, after setAnisotropy
    void destroySamplers();
    uint32_t samplerSlot(SamplerHandle handle) const {
        return (handle.id < kMaxSamplers ? handle.id : 0) + samplerBank * kMaxSamplers;
    }
    void setMeshUv1(MeshHandle handle, std::span<const glm::vec2> uv1);
    void setMeshLightmapUv(MeshHandle handle, std::span<const glm::vec2> uv);

    std::mutex queueMutex;   // VkQueue access must be externally synchronized
    VkCommandPool uploadPool = VK_NULL_HANDLE;

    std::vector<DrawList> drawLists;   // indexed by JobSystem::threadIndex()
    std::mutex foreignDrawMutex;
    DrawList foreignDraws;   // threads the job system doesn't own
    uint32_t lastDrawCount = 0;
    uint32_t lastCulledDraws = 0;   // of those, outside the camera's view
    uint32_t lastUnkeyedDraws = 0;   // of those, without a RenderInstanceKey
    std::vector<DrawCommand> gatheredDraws;

    vk::Image sceneColor;
    vk::Image sceneDepth;
    vk::Image displayColor;
    uint32_t sceneSlot = 0;   // sceneColor's place in the bindless table, for the tonemap pass
    float renderScale = 1.0f;
    // Editor viewport size; when set, the scene is sized from it instead of the window
    // and handed to the GUI as a texture.
    VkExtent2D viewportSize{0, 0};
    bool needsSceneResize = false;

    // Dear ImGui, drawn on top of everything into the swapchain image.
    bool guiEnabled = false;
    VkFormat guiColorFormat = VK_FORMAT_UNDEFINED;
    VkDescriptorSet guiSceneTexture = VK_NULL_HANDLE;
    std::unordered_map<uint32_t, VkDescriptorSet> guiTextures;   // texture id -> ImTextureID, main thread

    // Reloaded textures, uploaded by any thread and swapped in at the start of a frame.
    struct TextureSwap {
        uint32_t id;
        vk::Image image;
    };
    std::mutex textureSwapMutex;
    std::vector<TextureSwap> textureSwaps;

    uint32_t frameIndex = 0;
    uint32_t imageIndex = 0;
    bool needsResize = false;
    Color clearColor{0.02f, 0.02f, 0.03f, 1.0f};
    glm::mat4 viewProjection{1.0f};
    Frustum viewFrustum{glm::mat4(1.0f)};   // viewProjection's, set with it
    // projection and viewProjection are what's rasterized: jittered while TAA runs (G10).
    glm::mat4 view{1.0f}, projection{1.0f};
    glm::mat4 unjitteredProjection{1.0f}, unjitteredViewProjection{1.0f};
    glm::vec3 cameraPosition{0.0f};

    Impl(Window& w, JobSystem& j, bool vsync, const std::string& pipelineCacheFolder);

    ~Impl();

    // ---- Setup ------------------------------------------------------------------------

    void checkBlitSupport();

    vk::Image createImage(
        VkExtent2D extent, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, uint32_t mipLevels = 1,
        bool dedicated = false, VkImageCreateFlags flags = 0);

    void destroyImage(vk::Image& image);

    // Where the scene ends up: the editor viewport if there is one, otherwise the window.
    bool viewportMode() const { return guiEnabled && viewportSize.width && viewportSize.height; }
    VkExtent2D outputExtent() const { return viewportMode() ? viewportSize : swapchain->extent(); }

    void createRenderTargets();

    // Only called with the GPU idle, so the old descriptor set is no longer in use.
    void registerGuiSceneTexture();

    void recreateSceneTargets();

    // ---- GUI --------------------------------------------------------------------------

    void initGui();

    void shutdownGui();

    // Draws this frame's ImGui output into the swapchain image, which must be in
    // COLOR_ATTACHMENT_OPTIMAL. clear: start from a blank image instead of the scene.
    void renderGuiWindows();
    void recordGui(VkCommandBuffer cmd, VkImageView target, bool clear);

    // ---- Frames, descriptors and pipelines ---------------------------------------------

    void createFrames();

    // Grows a frame's draw table. Only called when the GPU is done with that frame.
    void ensureDrawCapacity(Frame& f, uint32_t count);
    void ensureLayerCapacity(Frame& f, uint32_t count);
    void ensureProbeCapacity(Frame& f, uint32_t count);

    void createRenderFinishedSemaphores();

    void destroyRenderFinishedSemaphores();

    void createBindless();

    void createPipelines();

    // ---- Resources --------------------------------------------------------------------

    vk::Buffer createBuffer(
        VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags flags,
        VmaAllocationInfo* outInfo = nullptr);

    VkDeviceAddress bufferAddress(VkBuffer buffer);

    vk::Buffer createStaging(const void* data, VkDeviceSize size);

    // Records commands with `record`, submits them and waits. Safe from any thread.
    // A dedicated transfer queue with async uploads comes with asset streaming.
    void immediateSubmit(const std::function<void(VkCommandBuffer)>& record);

    vk::Buffer uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);

    void createMesh(MeshHandle id, std::span<const Vertex> vertices, std::span<const uint32_t> indices);
    void destroyMesh(MeshHandle handle);
    void destroyTexture(TextureHandle handle);
    void createTexture(TextureHandle id, uint32_t width, uint32_t height, std::span<const uint8_t> rgba, bool srgb);
    bool isTexture(uint32_t id) const { return id < textureCapacity() && textures[id].image; }

    void
    updateTexture(TextureHandle texture, uint32_t width, uint32_t height, std::span<const uint8_t> rgba, bool srgb);

    // At a frame boundary: each new image goes into a spare slot and the draws from this frame
    // on use it; the old image and slot are retired, freed once the frames reading them
    // finish. Nothing waits for the GPU unless every spare is still in flight.
    void applyTextureSwaps();

    uint64_t guiTexture(TextureHandle texture);

    void writeTextureDescriptor(uint32_t slot, VkImageView view);

    // Uploads RGBA8 pixels into a new sampled image with a full mip chain.
    vk::Image uploadTexture(uint32_t width, uint32_t height, std::span<const uint8_t> rgba, bool srgb);
    // The same for any uncompressed format the GPU can blit (RGBA16F, say).
    vk::Image uploadTexture(uint32_t width, uint32_t height, std::span<const uint8_t> pixels, VkFormat format);

    // ---- Optimised assets (RendererOptimisation.cpp) -----------------------------------
    void setMeshLods(MeshHandle handle, std::span<const MeshLod> lods, std::span<const uint32_t> lodIndices);
    bool supportsTextureFormat(TextureFormat format) const;
    void createTextureData(TextureHandle handle, const TextureData& data);
    void updateTextureData(TextureHandle handle, const TextureData& data);
    // Uploads every level as given; a lone uncompressed level gets its mipmaps from uploadTexture.
    vk::Image uploadTextureData(const TextureData& data);
    // The level of detail to draw a mesh with: its first index and count. scale: the
    // draw's largest axis scale; center: its bounding sphere's centre in the world.
    void pickLod(const Mesh& mesh, float scale, const glm::vec4& bounds, DrawCommand& command) const;
    // Draws level (0: the full mesh; clamped to the simplest there is).
    void useLod(const Mesh& mesh, uint32_t level, DrawCommand& command) const;
    bool formatSampleable(VkFormat format) const;

    // ---- Per-frame --------------------------------------------------------------------

    // joints: a skinned draw's joint matrices (drawSkinnedMesh); empty for a plain one.
    void drawMesh(
        MeshHandle handle, const glm::mat4& transform, TextureHandle texture, const glm::vec4& tint,
        const DrawMaterial& material, const RenderInstanceKey& key, std::span<const glm::mat4> joints = {});
    // W2a: many copies of one mesh and material; the material is worked out once.
    void drawMeshInstances(
        MeshHandle handle, std::span<const glm::mat4> transforms, TextureHandle texture, const glm::vec4& tint,
        const DrawMaterial& material, const RenderInstanceKey& first, int lodLevel, std::span<const uint32_t> parts);
    void setWindTime(float seconds);
    // A draw worked out but not yet in a draw list, with the table entries it points at.
    struct PreparedDraw {
        DrawCommand command;
        LayerData layer{};
        ProbeData probe{};
        ShadingData shade{};
        TerrainShadingData terrain{};
        GraphShadingData graph{};
        bool shaded = false, terrainLayers = false, graphed = false;
    };
    // False when the mesh isn't ready or the transform is degenerate. A skinned draw's
    // joints are cleared when the mesh has no skin.
    bool prepareDraw(
        MeshHandle handle, const glm::mat4& transform, TextureHandle texture, const glm::vec4& tint,
        const DrawMaterial& material, const RenderInstanceKey& key, std::span<const glm::mat4>& joints,
        PreparedDraw& prepared);
    // Puts commands in this thread's draw list, all pointing at prepared's table entries.
    void submitDraws(
        const PreparedDraw& prepared, std::span<DrawCommand> commands, uint32_t mesh,
        std::span<const glm::mat4> joints);
    std::atomic<float> windTime{0.0f}, previousWindTime{0.0f};
    static constexpr float kWindRate = 1.7f;   // radians a second (shaders: mesh.vert, shadow.vert)

    void clearDrawLists();

    void recreateSwapchain();

    bool beginFrame();
    void readTimestamps(Frame& f);
    float waitForPresent();

    void setSceneViewport(VkCommandBuffer cmd);

    // One quad on y = 0 following the camera; the fragment shader draws the lines and
    // fades them out with distance.
    void recordGrid(VkCommandBuffer cmd);

    // Gathers every thread's draws into this frame's GPU draw table, sorted for drawing.
    void prepareDraws(Frame& f);
    // Records the gathered draws into the scene: all of them, or (when glass or skin split the
    // scene, A07-A09) the opaque ones or the see-through ones.
    enum class DrawFilter { All, Opaque, SeeThrough };
    void recordDraws(VkCommandBuffer cmd, Frame& f, DrawFilter filter = DrawFilter::All);

    // ---- Skinning (RendererSkinning.cpp) -----------------------------------------------
    // Skinned draws are skinned by a compute pass at the start of the frame into a
    // per-frame vertex buffer; the scene and shadow passes then draw those vertices like
    // any mesh's.

    struct SkinDispatch {
        SkinningPushConstants push;
    };
    VkPipelineLayout skinningLayout = VK_NULL_HANDLE;
    VkPipeline skinningPipeline = VK_NULL_HANDLE;
    std::vector<SkinDispatch> skinDispatches;   // this frame's
    uint32_t skinnedVertexCount = 0;   // last frame's

    void createSkinningPipeline();
    void destroySkinning();
    void setMeshSkin(MeshHandle handle, std::span<const VertexSkin> skin);
    void drawSkinnedMesh(
        MeshHandle handle, const glm::mat4& transform, std::span<const glm::mat4> joints, TextureHandle texture,
        const glm::vec4& tint, const DrawMaterial& material, const RenderInstanceKey& key);
    // A sphere around every place the joints can move the mesh's vertices to.
    static glm::vec4 skinnedBounds(const Mesh& mesh, std::span<const glm::mat4> joints);
    // Adds a draw to a thread's list, with its joints when it's skinned.
    static void
    addDraw(DrawList& list, uint32_t listIndex, DrawCommand& command, uint32_t mesh, std::span<const glm::mat4> joints);
    // After gathering: uploads the joints, plans the dispatches and points each skinned
    // draw at its skinned vertices.
    void prepareSkinning(Frame& f);
    void recordSkinning(VkCommandBuffer cmd);

    // ---- Shadows (RendererShadows.cpp) -------------------------------------------------

    void createShadowMaps();
    void destroyShadowMaps();
    // Picks the shadow casters among this frame's lights, fits their shadow maps, culls
    // the draws for each, and fills the lights' shadow fields and the ShadowViews.
    void planShadows(
        const std::vector<LightDesc>& descs, LightData* lightData, uint32_t lightCount, ShadowView* views,
        FrameData& header);
    // Draws one atlas's shadow maps.
    void recordShadows(VkCommandBuffer cmd, Frame& f, const std::vector<ShadowPass>& passes, const vk::Image& atlas);

    // ---- Particles (RendererParticles.cpp) --------------------------------------------

    // Must match ParticleBatchData in shaders/particle.frag.
    struct ParticleBatchData {
        glm::vec4 tint;
        glm::vec4 edgeColor;
        glm::vec3 lightDirection;
        uint32_t texture;
        glm::vec3 lightColor;
        uint32_t alphaTexture;
        glm::vec3 ambient;
        uint32_t flags;
        float emissive;
        uint32_t blend;
        float softDistance;   // metres; 0: no fade against the scene
        float softNear;   // metres; 0: no fade near the camera
        float softNearOffset;
        float distortion;   // metres at full strength (kParticleDistortion)
        glm::vec2 motionScale;   // uv a full flipbook motion vector moves over one frame
        uint32_t motionTexture;   // kParticleFlipbookMotion
        uint32_t normalTexture;   // kParticleNormalMap (PT1)
        // PT2, Effekseer's advanced texture features (particle_detail full).
        uint32_t uvDistortionTexture;   // kParticleUVDistortion
        float uvDistortionIntensity;
        uint32_t blendTexture;   // kParticleBlendTexture
        uint32_t blendAlphaTexture;   // 0: none
        uint32_t blendDistortionTexture;   // 0: none
        float blendDistortionIntensity;
        uint32_t blendMode;   // ParticleTextureBlend
        uint32_t falloffMode;   // kParticleFalloff: ParticleFalloffBlend
        float falloffPower;
        float pad0;
        glm::vec4 falloffBegin;   // facing the camera
        glm::vec4 falloffEnd;   // edge on
    };
    static_assert(sizeof(ParticleBatchData) == 192, "ParticleBatchData must match shaders/particle.frag");
    struct ParticleDraw {
        uint32_t firstIndex, indexCount;
        ParticleBlend blend;
        ParticleCull cull;
        bool depthTest, depthWrite;
        bool soft;   // fades against the scene's depth (softDistance or softNear)
        bool distortion;
        // PT7: a sprite batch: firstIndex and indexCount are its first vertex and vertex
        // count (six per sprite) in this frame's sprite buffer, drawn without indices.
        bool sprites = false;
        bool lowRes = false;   // PT7b: drawn by the half-resolution pass when particle_resolution is half
    };
    // Per frame in flight, persistently mapped, grown (only) when a frame doesn't fit.
    struct ParticleBuffers {
        vk::Buffer vertices, indices, batches, sprites;
        void *vertexData = nullptr, *indexData = nullptr, *batchData = nullptr, *spriteData = nullptr;
        size_t vertexCapacity = 0, indexCapacity = 0, batchCapacity = 0, spriteCapacity = 0;   // bytes
        VkDeviceAddress vertexAddress = 0, batchAddress = 0, spriteAddress = 0;
    };
    std::array<ParticleBuffers, kFramesInFlight> particleBuffers{};
    VkPipelineLayout particleLayout = VK_NULL_HANDLE;
    std::array<VkPipeline, 5> particlePipelines{};   // indexed by ParticleBlend
    std::array<VkPipeline, 5> particleSpritePipelines{};   // PT7: the same, with particle_sprite.vert
    VkPipeline reactiveSpritePipeline = VK_NULL_HANDLE;
    // This frame's particles, gathered by drawParticles; capacity is kept between frames.
    std::vector<ParticleVertex> particleVertices;
    std::vector<ParticleSprite> particleSpriteRecords;   // PT7
    std::vector<uint32_t> particleIndices;
    std::vector<ParticleBatchData> particleBatchData;
    std::vector<ParticleDraw> particleDraws;
    float particleGatherMs = 0;   // this frame's drawParticles calls, added up
    uint32_t particleSkippedDistortion = 0;   // distortion batches left out (particle_distortion off)
    ParticleStats lastParticleStats;   // set by prepareParticles
    // The particle settings (A04), set from any thread, read when the frame is recorded.
    std::atomic<bool> softParticles{true};
    std::atomic<bool> particleDistortion{true};
    std::atomic<ParticleLighting> particleLighting{ParticleLighting::Scene};
    std::atomic<bool> particleFlipbookMotion{true};
    std::atomic<ParticleShadows> particleShadows{ParticleShadows::All};   // PT1
    std::atomic<ParticleDetail> particleDetail{ParticleDetail::Full};   // PT2
    std::atomic<ParticleQuality> particleQuality{ParticleQuality::High};   // PT6, for the report
    std::atomic<bool> particleGpuSprites{true};   // PT7, for the report (Effects makes the sprites)
    // PT7b, particle_resolution half: low_res batches drawn into half-size targets, made the
    // first frame that has one and freed when the setting is full (or no batch asks); two
    // pairs of slots, as the particle background.
    std::atomic<ParticleResolution> particleResolution{ParticleResolution::Full};
    struct ParticleHalfTargets {
        vk::Image color;   // RGBA16F, premultiplied, cleared to transparent each frame
        vk::Image depth;   // the scene's depth, the farthest of each 2x2 block
        int pair = -1;   // which particleHalfSlots
    };
    ParticleHalfTargets particleHalf;
    vk::ImageState particleHalfColorState, particleHalfDepthState;
    uint32_t particleHalfSlots[2][2] = {{0, 0}, {0, 0}};   // [pair][colour, depth]
    bool particleHalfSlotBusy[2] = {false, false};
    std::array<VkPipeline, 2> particleHalfPipelines{};   // triangles, sprites: Alpha into the half colour
    VkPipeline particleHalfDepthPipeline = VK_NULL_HANDLE;   // particle_half_depth.frag
    VkPipeline particleHalfCompositePipeline = VK_NULL_HANDLE;   // particle_half_composite.frag
    bool particleHalfThisFrame = false;
    void updateParticleHalf(bool want);
    void destroyParticleHalf(ParticleHalfTargets& targets);
    void recordParticlesHalf(VkCommandBuffer cmd);
    void recordParticleHalfComposite(VkCommandBuffer cmd);
    // Decided by prepareParticles for this frame.
    bool particleSoftThisFrame = false;   // the main particle pass samples scene depth (read-only)
    bool particleDepthPassThisFrame = false;   // opaque depth-writing batches go first, in a pass of their own
    bool particleBackgroundThisFrame = false;   // distortion: the scene is copied before the particles
    bool particleShadowsThisFrame = false;   // lit batches and particle_shadows on: the pass reads shadow atlases
    VkDeviceAddress particleFrameAddress = 0;
    // Scene depth in the bindless table, for soft particles and distortion; written with
    // the render targets (the GPU is idle then), read in the read-only depth layout.
    uint32_t sceneDepthSlot = 0;
    // Distortion's copy of the scene before particles, made the first frame that needs it
    // and freed when particle_distortion is turned off; two slots, as the occlusion images.
    struct ParticleBackground {
        vk::Image image;
        uint32_t slot = 0;
    };
    ParticleBackground particleBackground;
    vk::ImageState particleBackgroundState;
    uint32_t particleBackgroundSlots[2] = {0, 0};
    bool particleBackgroundSlotBusy[2] = {false, false};

    void createParticlePipelines();
    void destroyParticles();
    void drawParticles(const ParticleDrawList& list);
    void clearParticles();
    void prepareParticles();   // copies the frame's particles to the GPU
    // Which draws the pass records: the depth-writing pass's, or the rest (main).
    void recordParticles(VkCommandBuffer cmd, bool depthPass);
    void recordParticleBackgroundCopy(VkCommandBuffer cmd);
    void updateParticleBackground(bool want);
    void destroyParticleBackground(ParticleBackground& background);
    void writeSceneDepthSlot();

    void endFrame();

    // Camera, ambient light and this frame's lights, where the mesh shader reads them.
    void writeFrameData(Frame& f);

    // The frame as a render graph: scene, tonemap, then to the screen (and the GUI).
    void buildGraph(VkCommandBuffer, Frame& f, VkImage swapchainImage);

    void recordScene(VkCommandBuffer cmd, Frame& f);

    void recordTonemap(VkCommandBuffer cmd);

    void recordCopyToWindow(VkCommandBuffer cmd, VkImage swapchainImage);

    // ---- Game UI overlay (RendererUi.cpp) --------------------------------------------

    VkPipelineLayout uiLayout = VK_NULL_HANDLE;
    VkPipeline uiPipeline = VK_NULL_HANDLE;
    VkImageView displayUiView = VK_NULL_HANDLE;   // displayColor as UNORM, for sRGB blending
    std::vector<UiDrawCommand> uiCommands;   // this frame's; capacity is kept between frames
    std::vector<glm::mat4> uiTransforms;
    glm::uvec2 uiLayoutSize{0};

    void createUiPipeline();
    void destroyUiPipeline();
    void createDisplayUiView();
    void destroyDisplayUiView();
    // Copies the list into this frame's buffers; grows them (only) when it doesn't fit.
    void drawUi(const UiDrawList& list);
    void recordUi(VkCommandBuffer cmd, Frame& f);
    void destroyUiBuffers(Frame& f);

    // ---- Image-based lighting (RendererEnvironment.cpp) -------------------------------
    // The surroundings (an environment map, or the sky and ground colors) are drawn into a
    // cube map, then filtered into the light a surface receives from them: a small
    // irradiance cube for diffuse light and a prefiltered specular cube whose mip levels
    // hold blurrier reflections for rougher surfaces. A BRDF table made at startup finishes
    // the split-sum approximation in mesh.frag. Rebuilt only when the environment changes.

    struct CubeMap {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;   // a cube with every level, for sampling
        std::vector<VkImageView> levelViews;   // one 2D array (six faces) per level, for writing
        std::vector<VkDescriptorSet> levelTargets;   // a storage image set per level view
        uint32_t size = 0, levels = 0;
    };
    // What the cubes were last made from; anything else makes them again.
    struct EnvironmentKey {
        VkImage map = VK_NULL_HANDLE;
        glm::vec3 sky{0.0f}, ground{0.0f};
        float intensity = 0.0f, rotation = 0.0f;
        // M3: the physical sky, baked in with its clouds as they were.
        bool atmosphere = false;
        glm::vec3 sun{0.0f}, sunColor{0.0f};
        float density = 0.0f, haze = 0.0f, skyIntensity = 0.0f, coverage = 0.0f, cloudDensity = 0.0f;
        bool operator==(const EnvironmentKey&) const = default;
    };
    CubeMap environmentCube, specularCube, irradianceCube;
    vk::Image brdfTable;
    VkImageView brdfTableTarget = VK_NULL_HANDLE;   // brdfTable as a one-layer 2D array
    VkDescriptorSet brdfTableSet = VK_NULL_HANDLE;
    uint32_t brdfSlot = 0;
    VkDescriptorSetLayout environmentTargetLayout = VK_NULL_HANDLE;
    VkDescriptorPool environmentPool = VK_NULL_HANDLE;
    VkPipelineLayout environmentLayout = VK_NULL_HANDLE;
    VkPipeline environmentSkyPipeline = VK_NULL_HANDLE, environmentFilterPipeline = VK_NULL_HANDLE;
    VkPipelineLayout skyLayout = VK_NULL_HANDLE;
    VkPipeline skyPipeline = VK_NULL_HANDLE;
    EnvironmentKey environmentKey;
    bool environmentBuilt = false;

    void createEnvironment();
    void destroyEnvironment();
    CubeMap createCubeMap(uint32_t size, uint32_t levels);
    void destroyCubeMap(CubeMap& cube);
    // The environment map to use: its image, or null for the sky and ground colors.
    VkImage environmentMapImage() const;
    // Whether the cubes need making again for this frame's lighting (and remembers it).
    bool environmentChanged();
    void recordEnvironment(VkCommandBuffer cmd);
    // The environment map behind everything, before the scene's draws.
    bool showsSky() const;   // an environment map, or the physical sky (M3)
    void recordSky(VkCommandBuffer cmd, VkDeviceAddress frame);

    // ---- Bloom (RendererBloom.cpp) ----------------------------------------------------
    // Bright light spreads into its surroundings, the way it does in a camera lens. The HDR
    // scene is filtered down a chain of half-size levels and back up again, each level
    // adding a wider blur, and the tonemap pass mixes the result in.

    // One chain of levels, with the descriptors that read and write it. A quality change
    // makes a new chain and retires the old one (retire()), so nothing waits for the GPU.
    struct BloomChain {
        vk::Image image;   // the first level's size, then halving per level
        std::vector<VkImageView> levelViews;
        std::vector<VkExtent2D> extents;
        std::vector<VkDescriptorSet> downSets, upSets;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        uint32_t slot = 0;   // bindless slot the tonemap pass reads the top level from
        BloomQuality quality = BloomQuality::Off;
    };
    BloomChain bloom;   // the one in use; no image when bloom is off
    BloomQuality bloomQuality = BloomQuality::High;   // asked for
    float bloomScale = 1.0f;   // the player's multiplier on the scene's intensity
    uint32_t bloomSlots[2] = {0, 0};
    bool bloomSlotBusy[2] = {false, false};   // a retired chain still owns it
    VkSampler bloomSampler = VK_NULL_HANDLE;   // linear, clamped to the edges
    VkDescriptorSetLayout bloomSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout bloomLayout = VK_NULL_HANDLE;
    VkPipeline bloomPipeline = VK_NULL_HANDLE;

    void createBloomPipeline();
    void destroyBloomPipeline();
    // A chain for bloomQuality at the scene's size, in a free slot; false when both slots
    // are still owned by chains in flight (try again next frame).
    bool createBloomTargets();
    void destroyBloomChain(BloomChain& chain);   // the GPU must be done with it
    void destroyBloomTargets();   // now, with the GPU idle
    // At a frame boundary: a chain matching bloomQuality, the old one retired.
    void updateBloomTargets();
    float bloomIntensity() const;   // this frame's; 0 when off or in a debug view
    void recordBloom(VkCommandBuffer cmd);

    // ---- Anti-aliasing (RendererAntiAliasing.cpp) -------------------------------------
    // FXAA after tone mapping and before game UI: the tonemap pass writes aaInput instead
    // of the display image, and FXAA writes the display image from it.

    struct AaTarget {
        vk::Image image;   // kDisplayFormat at output size; tonemap writes it as sRGB
        VkImageView encodedView = VK_NULL_HANDLE;   // the same bytes as UNORM: FXAA reads encoded values
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    AaTarget aaTarget;   // no image while anti-aliasing is none
    vk::ImageState aaState;
    AntiAliasing antiAliasing = AntiAliasing::None;   // asked for
    VkSampler aaSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout aaSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout fxaaLayout = VK_NULL_HANDLE;
    VkPipeline fxaaPipeline = VK_NULL_HANDLE;

    void createAntiAliasingPipeline();
    void destroyAntiAliasingPipeline();
    void createAaTarget();
    void destroyAaTarget(AaTarget& target);   // the GPU must be done with it
    void updateAaTarget();   // at a frame boundary: retire or make aaTarget to match antiAliasing
    bool fxaaActive() const;   // this frame runs FXAA
    void recordFxaa(VkCommandBuffer cmd);

    // ---- Surface prepass and ambient occlusion (RendererAmbientOcclusion.cpp) ---------
    // With ambient occlusion on, opaque surfaces are drawn twice: first a prepass writing
    // depth and view-space normals, then the shading, which tests depth for EQUAL. Between
    // them a compute pass works out the occlusion at half resolution and blurs it, and the
    // shading upsamples it (shaders/mesh.frag). Off, none of it exists.

    struct AoTargets {
        vk::Image normal;   // full resolution, octahedral view-space normals
        vk::Image ao[2];   // half resolution (occlusion, view distance, normal); ao[0] is the result
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[3] = {};   // occlusion into ao[0], blur ao[0] -> ao[1], ao[1] -> ao[0]
        uint32_t slot = 0;   // bindless slot of ao[0]
    };
    AoTargets aoTargets;   // no images while it's off
    vk::ImageState aoNormalState;
    AmbientOcclusion ambientOcclusion = AmbientOcclusion::Off;   // asked for
    VkFormat aoNormalFormat = VK_FORMAT_R16G16_SFLOAT;
    uint32_t aoSlots[2] = {0, 0};
    bool aoSlotBusy[2] = {false, false};
    VkSampler aoSampler = VK_NULL_HANDLE;   // nearest, clamped
    VkDescriptorSetLayout aoSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout aoLayout = VK_NULL_HANDLE;
    VkPipeline aoPipeline = VK_NULL_HANDLE;

    void createAmbientOcclusionPipeline();
    void destroyAmbientOcclusionPipeline();
    // The quality this frame computes: the setting, or medium for the debug view.
    AmbientOcclusion effectiveAmbientOcclusion() const;
    bool createAoTargets();   // false while both slots are in flight
    void destroyAoTargets(AoTargets& targets);   // the GPU must be done with them
    void updateAoTargets();   // at a frame boundary
    bool prepassActive() const { return aoTargets.normal.image != VK_NULL_HANDLE; }
    void recordPrepass(VkCommandBuffer cmd, Frame& f);
    void recordAmbientOcclusion(VkCommandBuffer cmd, Frame& f);

    // ---- Projected decals (RendererDecals.cpp) ------------------------------------------
    // While decals_quality is on and the scene has decals, the surface prepass also writes
    // each surface's receiver layers, and a decal pass between it and the scene draws every
    // selected decal's box into two buffers (colour; roughness and metallic), which opaque
    // shading reads once (shaders/decal.frag, mesh.frag). Off, none of it exists.
    struct DecalTargets {
        vk::Image layers;   // R8_UINT: each pixel's receiver layer bits, from the prepass
        vk::Image albedo;   // RGBA8: premultiplied linear colour, coverage
        vk::Image material;   // RGBA8: premultiplied roughness, metallic, -, coverage
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;   // depth, normals, layers for decal.frag
        int pair = 0;   // which decalSlots pair holds albedo and material
        // The polish pass (decal_detail): premultiplied world normal and emissive, each with
        // coverage, while a decal uses them. No images otherwise.
        vk::Image normal, emissive;
    };
    DecalTargets decalTargets;   // no images while there are none to draw
    vk::ImageState decalLayerState, decalAlbedoState, decalMaterialState, decalDetailNormalState, decalEmissiveState;
    DecalQuality decalQuality = DecalQuality::High;
    std::mutex decalMutex;
    std::vector<DecalDesc> submittedDecals;   // this frame's, from drawDecals
    std::vector<FogVolumeDesc> submittedFogVolumes;   // this frame's, from drawFogVolumes (under decalMutex)
    uint32_t frameFogVolumes = 0;   // written to the frame's table this frame
    void drawFogVolumes(std::span<const FogVolumeDesc> volumes);
    std::vector<DecalData> frameDecals;   // what this frame draws, in order
    uint32_t lastSubmittedDecals = 0;   // last frame's, for whether the next needs targets
    uint32_t lastSubmittedDetail = 0;   // of those, with normal or emissive channels
    uint32_t droppedDecals = 0;   // this frame's past kMaxSubmittedDecals
    VkImageView decalNormalView = VK_NULL_HANDLE;   // the prepass normals decalTargets.set reads
    DecalStats lastDecalStats;
    uint32_t decalSlots[2][2] = {};   // [pair][albedo, material]
    uint32_t decalDetailSlots[2][2] = {};   // [pair][normal, emissive]
    bool decalSlotBusy[2] = {false, false};
    VkDescriptorSetLayout decalSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout decalLayout = VK_NULL_HANDLE;
    VkPipeline decalPipeline = VK_NULL_HANDLE;
    VkPipeline decalDetailPipeline = VK_NULL_HANDLE;   // four buffers: also normal and emissive
    bool decalDetailWanted() const;   // decal_detail on and some decal used it last frame
    bool decalDetailActive() const { return decalTargets.normal.image != VK_NULL_HANDLE; }

    void createDecalPipeline();
    void destroyDecalPipeline();
    bool decalsWanted() const;   // decals on and some submitted last frame
    bool createDecalTargets();   // false while both slot pairs are in flight
    void destroyDecalTargets(DecalTargets& targets);
    void updateDecalTargets();   // at a frame boundary, after updateAoTargets
    bool decalsActive() const { return decalTargets.albedo.image != VK_NULL_HANDLE; }
    void drawDecals(std::span<const DecalDesc> decals);
    void prepareDecals();   // selects this frame's decals into frameDecals
    void writeDecals(Frame& f);
    void recordDecals(VkCommandBuffer cmd, Frame& f);

    // ---- Motion vectors and temporal anti-aliasing (RendererTemporal.cpp) -------------
    // While TAA or a temporal debug view is on, the camera is jittered, the surface prepass
    // also writes motion vectors, blended draws and particles write a reactive mask after
    // the scene, and Shaders/taa.comp blends the scene with its history before bloom. Off,
    // none of it exists: no jitter, no targets, no passes.
    struct TemporalTargets {
        vk::Image motion;   // RGBA16F: uv motion, previous view distance, validity
        vk::Image reactive;   // R8: how much blended drawing changed each pixel
        vk::Image color[2];   // RGBA16F history, ping-ponged
        vk::Image distance[2];   // R32F: each history's view distance (0 background)
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[2] = {};   // sets[i] writes history i, reads the other
    };
    TemporalTargets temporalTargets;   // no images while it's off
    vk::ImageState motionState, reactiveState, historyColorState[2], historyDistanceState[2];
    uint32_t historyWrite = 0;   // the history this frame writes
    TemporalViewState temporalView;   // last frame's, for historyReset
    uint32_t temporalMode = 0;   // last frame's anti-aliasing and debug view, packed
    bool cameraCut = false;   // Renderer::cutCamera this frame
    bool jittered = false;   // setCamera jittered this frame's camera
    glm::vec2 jitter{0.0f}, previousJitter{0.0f};
    glm::mat4 previousViewProjection{1.0f};   // last frame's, unjittered
    bool temporalThisFrame = false;   // motion, reactive and resolve passes run this frame
    bool historyValid = false;   // this frame blends history
    TemporalStats lastTemporalStats;
    uint32_t temporalResets = 0;
    // Where each keyed draw was last frame (RenderInstanceKey), and this frame's, swapped
    // after each frame. Skinned poses keep their joints in a flat array beside them.
    struct PreviousPose {
        glm::mat4 model;
        uint32_t firstJoint = 0, jointCount = 0;
    };
    struct InstanceKeyHash {
        size_t operator()(const RenderInstanceKey& k) const {
            uint64_t h = k.world * 0x9E3779B97F4A7C15ull;
            h ^= (uint64_t(k.entity) << 32 | k.generation) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            h ^= (uint64_t(k.part) << 32 | k.meshGeneration) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            return static_cast<size_t>(h);
        }
    };
    std::unordered_map<RenderInstanceKey, PreviousPose, InstanceKeyHash> previousPoses, currentPoses;
    std::vector<glm::mat4> previousJoints, currentJoints;
    // Skinned draws with a previous pose: skinned a second time with last frame's joints.
    struct PreviousSkin {
        uint32_t draw;   // in gatheredDraws
        uint32_t firstJoint, jointCount;   // in previousJoints
    };
    std::vector<PreviousSkin> previousSkins;
    VkSampler temporalNearestSampler = VK_NULL_HANDLE, temporalLinearSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout taaSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout taaLayout = VK_NULL_HANDLE;
    VkPipeline taaPipeline = VK_NULL_HANDLE;
    VkPipeline reactiveMeshPipeline = VK_NULL_HANDLE;   // blended draws' coverage, MAX blended
    VkPipeline reactiveParticlePipeline = VK_NULL_HANDLE;

    void createTemporalPipelines();
    void destroyTemporalPipelines();
    // TAA asked for, or a view that shows its targets.
    bool temporalWanted() const;
    bool temporalActive() const { return temporalTargets.motion.image != VK_NULL_HANDLE; }
    // This frame's camera is jittered and resolved: TAA on, a lit view, a view with history.
    bool taaThisFrame() const;
    bool createTemporalTargets();
    void destroyTemporalTargets(TemporalTargets& targets);
    void updateTemporalTargets();   // at a frame boundary
    void jitterCamera();   // from setCamera
    void decideHistory();   // at the end of a frame: whether it keeps history, or why not
    // After sorting the draws: gives each keyed draw its previous pose.
    void prepareHistory();
    void finishHistory();   // after the frame is recorded: this frame becomes the previous one
    void recordReactive(VkCommandBuffer cmd, Frame& f);
    void recordParticleReactive(VkCommandBuffer cmd);   // RendererParticles.cpp
    void recordTaa(VkCommandBuffer cmd, Frame& f);
    void recordTaaCopy(VkCommandBuffer cmd);

    // ---- Clustered local lighting (G11, RendererClusters.cpp, Renderer/Clusters.h) --------
    std::atomic<LightCulling> lightCulling{LightCulling::Auto};
    VkPipelineLayout clusterLayout = VK_NULL_HANDLE;
    VkPipeline clusterPipeline = VK_NULL_HANDLE;
    bool clustersThisFrame = false;   // the cluster pass runs and the scene reads its lists
    ClusterStats lastClusterStats;
    void createClusterPipeline();
    void destroyClusters();
    // In writeFrameData, once the light table is written: decides whether this frame
    // clusters, makes its lists' buffer, and fills the header's cluster fields.
    void prepareClusters(Frame& f, FrameData& header, uint32_t localLights);
    void recordClusters(VkCommandBuffer cmd, Frame& f);

    // ---- Colour, exposure and fog (A05, A06; RendererPostProcess.cpp, Renderer/PostProcess.h)
    // White balance and LUTs are push constants of the tonemap pass. Auto exposure: a
    // histogram pass and a one-thread adapt pass into one persistent state buffer the tonemap
    // reads, none of it without a metered profile. Fog: the frame header's analytic terms,
    // and with fog_quality low..high a froxel volume compute pass before the scene.
    PostProcessDesc postProcess;   // the frame's, from Renderer::setPostProcess
    PostProcessSettings postProcessSettings;
    VkPipelineLayout exposureLayout = VK_NULL_HANDLE;
    VkPipeline exposureHistogramPipeline = VK_NULL_HANDLE, exposureAdaptPipeline = VK_NULL_HANDLE;
    vk::Buffer exposureState;   // ExposureState in Shaders/exposure.glsl, made the first frame that meters
    vk::BufferState exposureBufferState;
    VkDeviceAddress exposureAddress = 0;
    bool exposureThisFrame = false;
    bool exposureReset = true;   // jump to the target on the next metered frame
    bool exposureCut = false;   // Renderer::cutCamera since the last metered frame
    bool needsExposureClear = false;   // a new state buffer, zeroed before its first use
    float meteredEv = 0.0f;   // the GPU's exposure, a frame or two late
    RenderViewId exposureView;
    VkPipelineLayout fogLayout = VK_NULL_HANDLE;
    VkPipeline fogPipeline = VK_NULL_HANDLE;
    vk::Buffer froxelBuffer;   // FroxelCells, sized for the largest grid so far
    vk::BufferState froxelState;
    VkDeviceAddress froxelAddress = 0;
    uint64_t froxelCapacity = 0;
    bool froxelsThisFrame = false;
    PostProcessStats lastPostProcessStats;
    void createPostProcessPipelines();
    void destroyPostProcess();
    // In writeFrameData, after the light table and clusters: fog's header fields, the froxel
    // grid and buffer, and whether this frame meters exposure.
    void preparePostProcess(Frame& f, FrameData& header);
    void recordFog(VkCommandBuffer cmd, Frame& f);
    void recordExposureHistogram(VkCommandBuffer cmd);
    void recordExposureAdapt(VkCommandBuffer cmd, Frame& f);
    // The tonemap pass's grading and exposure fields.
    void gradeTonemap(TonemapPushConstants& push) const;
    float authoredBloom() const;   // the scene's, or the postprocess volumes' override

    // ---- Drawing (G12; RendererCulling.cpp, Renderer/Culling.h) ---------------------------
    DrawSettings drawSettings;
    DrawStats drawStats;   // this frame's, as passes record
    DrawStats lastDrawStats;   // the last finished frame's, for the report
    bool instancingActive() const { return drawSettings.instancing; }
    // Occlusion culling: the depth pyramid (R32F, every level down to 1 x 1), kept in
    // GENERAL with its own barriers like bloom's chain: only the culling pass touches it.
    struct Hzb {
        vk::Image image;
        VkExtent2D extent{};   // level 0
        uint32_t levels = 0;
        std::vector<VkImageView> levelViews;
        VkImageView allView = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;   // the scene depth its first set reads
        VkDescriptorPool pool = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> levelSets;   // source -> level
        VkDescriptorSet cullSet = VK_NULL_HANDLE;   // every level, for cull.comp
    };
    Hzb hzb;
    VkSampler hzbSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout cullSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout hzbLayout = VK_NULL_HANDLE, cullLayout = VK_NULL_HANDLE;
    VkPipeline hzbPipeline = VK_NULL_HANDLE, cullPipeline = VK_NULL_HANDLE;
    bool occlusionThisFrame = false;
    const char* occlusionReason = "";
    uint32_t cullCount = 0;   // this frame's tested draws
    uint32_t lastTested = 0, lastOccluded = 0;   // from the most recent finished frame
    void createCullingPipelines();
    void destroyCullingPipelines();
    void updateHzb(bool want);
    void destroyHzb(Hzb& pyramid);
    // prepareDraws, after the draw table: decides the culling and fills its draws.
    void prepareOcclusion(Frame& f);
    void recordOcclusion(VkCommandBuffer cmd, Frame& f);
    DrawStats finishDrawStats(Frame& f);
    // The pipeline cache (RendererPipelineCache.cpp): loaded before any pipeline is made,
    // saved when the renderer shuts down, keyed to the GPU, its driver and the shaders.
    VkPipelineCache pipelineCacheHandle = VK_NULL_HANDLE;
    std::filesystem::path pipelineCacheFile;
    uint64_t pipelineCacheLoadedBytes = 0;
    const char* pipelineCacheState = "off";
    void openPipelineCache(const std::string& folder);
    void closePipelineCache();

    // ---- Character and specialized shading (A07-A09; RendererShading.cpp, Renderer/Shading.h)
    // Clearcoat and hair are more maths in mesh.frag, nothing else. Glass with
    // transmission_quality above off draws in a pass of its own after the opaque scene,
    // over a copy of it with mips; skin with skin_quality above off draws its diffuse light
    // into three targets of its own, blurred and added back. Neither has images, pipelines
    // in use or passes while it's off, or while none of it is on screen.
    std::atomic<bool> shadingClearcoat{true};
    std::atomic<TransmissionQuality> shadingTransmission{TransmissionQuality::Medium};
    std::atomic<SkinQuality> shadingSkin{SkinQuality::High};
    std::atomic<HairQuality> shadingHair{HairQuality::High};
    std::atomic<TerrainQuality> shadingTerrain{TerrainQuality::High};
    std::atomic<bool> shadingTriplanar{true};   // LookSettings::triplanar (the polish pass)
    std::atomic<WaterQuality> shadingWater{WaterQuality::High};
    std::atomic<bool> shadingGraphs{true};
    // Material graphs' shaders (W4, RendererMaterialGraphs.cpp): each one's SPIR-V and its
    // pipelines, built as they're first needed (graphPipelineIndex). Main thread.
    static constexpr uint32_t kGraphPipelines = 20;   // 4 solid, 8 mesh, 8 depth EQUAL
    struct SurfaceShader {
        std::vector<uint32_t> spirv;
        std::array<VkPipeline, kGraphPipelines> pipelines{};
    };
    std::array<SurfaceShader, kMaxSurfaceShaders> surfaceShaders;
    void createSurfaceShader(SurfaceShaderHandle handle, std::span<const uint32_t> spirv);
    void destroySurfaceShader(SurfaceShaderHandle handle);
    void destroySurfaceShaders();   // shutdown
    // Which of a graph's pipelines a draw uses: as meshPipelineFor, or over the prepass.
    static uint32_t graphPipelineIndex(const DrawCommand& draw, bool depthEqual);
    // Builds the pipelines this frame's graph draws need, before they're sorted by pipeline.
    void ensureGraphPipelines(std::span<const DrawCommand> draws);
    void buildGraphPipeline(SurfaceShader& shader, uint32_t index);
    void fillGraphShading(const MaterialGraphShading& graph, GraphShadingData& out);
    void ensureGraphCapacity(Frame& f, uint32_t count);
    ShadingStats lastShadingStats;
    std::array<VkPipeline, 4> transmissionPipelines{};   // + 1 double-sided, + 2 mirrored
    std::array<VkPipeline, 8> skinPipelines{};   // indexed by prepassIndex
    VkPipelineLayout skinBlurLayout = VK_NULL_HANDLE;
    VkPipeline skinBlurPipeline = VK_NULL_HANDLE, skinCompositePipeline = VK_NULL_HANDLE;
    // The transmission pass's copy of the opaque scene, with mips (rough glass reads the
    // blurrier ones). Two slots, as the particles' copy.
    struct TransmissionBackground {
        vk::Image image;
        uint32_t slot = 0;
        uint32_t levels = 0;
    };
    TransmissionBackground transmissionBackground;
    uint32_t transmissionSlots[2] = {0, 0};
    bool transmissionSlotBusy[2] = {false, false};
    // The skin targets: light (diffuse light, fog transmittance), skin (colour, receiver)
    // and the blur's scratch; a pair of slot triples, as above.
    struct SkinTargets {
        vk::Image light, skin, scratch;
        uint32_t slots[3] = {0, 0, 0};
        int pair = 0;
    };
    SkinTargets skinTargets;
    vk::ImageState skinLightState, skinState, skinScratchState;
    uint32_t skinSlots[2][3] = {};
    bool skinSlotBusy[2] = {false, false};
    // Decided by prepareShading for this frame.
    bool transmissionThisFrame = false, skinThisFrame = false;
    VkRect2D skinRect{};   // where on screen skin can diffuse to this frame
    uint32_t idleTransmissionFrames = 0, idleSkinFrames = 0;   // frames without any, to free the images
    void setShadingSettings(const ShadingSettings& settings);
    // drawMesh: the draw's ShadingData, and whether it has one.
    bool fillShading(
        const DrawMaterial& material, float scale, DrawCommand& command, ShadingData& out,
        const std::function<bool(const TextureBinding&)>& vertexTangents);
    // drawMesh, family terrain: the draw's TerrainShadingData.
    void fillTerrainShading(const TerrainShading& terrain, TerrainShadingData& out);
    void ensureTerrainCapacity(Frame& f, uint32_t count);
    // prepareDraws, after sorting: decides the passes and finishes the draws' ShadingData.
    void prepareShading(Frame& f);
    void ensureShadingCapacity(Frame& f, uint32_t count);
    void createShadingPipelines();
    void ensureTransmissionPipelines();   // the first frame with glass in its pass
    void ensureSkinPipelines();   // the first frame with skin diffusion
    void destroyShadingPipelines();
    void updateTransmissionBackground(bool want);
    void destroyTransmissionBackground(TransmissionBackground& background);
    void updateSkinTargets(bool want);
    void destroySkinTargets(SkinTargets& targets);
    void recordTransmissionCopy(VkCommandBuffer cmd);
    void recordSkin(VkCommandBuffer cmd, Frame& f);
    void recordSkinBlur(VkCommandBuffer cmd, Frame& f, uint32_t mode);
    // The scene after its opaque part, when glass or skin split it: glass and the other
    // see-through surfaces, back to front, and the grid.
    void recordSeeThrough(VkCommandBuffer cmd, Frame& f);

    // ---- Screen effects (RendererScreenEffects.cpp) --------------------------------------
    // V4 contact shadows and V1 screen-space reflections run between the surface prepass and
    // the scene, which reads them through the bindless table; V3 motion blur and V2 depth
    // of field run on the scene after TAA, before exposure, bloom and tone mapping. Each
    // has images, descriptor sets and a compute pipeline only while it's on.
    struct ContactTargets {
        vk::Image image;   // full resolution R8: 1 lit, 0 blocked
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t slot = 0;
    };
    struct ReflectionTargets {
        vk::Image previous;   // last frame's scene at half resolution
        vk::Image result;   // half resolution, premultiplied by confidence, kReflectionMips levels
        VkImageView resultTop = VK_NULL_HANDLE;   // level 0, for the compute shader to write
        uint32_t levels = 0;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t slot = 0;
    };
    struct MotionBlurTargets {
        vk::Image image;   // full resolution: the blurred scene, copied back
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    struct DofTargets {
        vk::Image half[2];   // the downsample (colour, signed blur) and the gather
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[3] = {};   // downsample, gather, composite
    };
    // M2a screen-space GI: half resolution, read through the bindless table; it reads the
    // reflections' copy of last frame's scene, so it needs reflections_quality on.
    struct SsgiTargets {
        vk::Image image;
        VkImage source = VK_NULL_HANDLE;   // the reflections' history image its set reads
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t slot = 0;
    };
    SsgiTargets ssgiTargets;
    uint32_t ssgiSlots[2] = {0, 0};
    bool ssgiSlotBusy[2] = {false, false};
    VkPipeline ssgiPipeline = VK_NULL_HANDLE;
    bool ssgiThisFrame = false;
    uint32_t ssgiFrame = 0;
    bool ssgiWanted() const;
    void destroySsgiTargets(SsgiTargets& targets);
    void recordScreenGi(VkCommandBuffer cmd, Frame& f);
    ScreenEffectsSettings screenEffects;   // asked for
    ScreenEffectsStats lastScreenEffectsStats;
    ContactTargets contactTargets;
    ReflectionTargets reflectionTargets;
    MotionBlurTargets motionBlurTargets;
    DofTargets dofTargets;
    vk::ImageState motionBlurState;
    uint32_t contactSlots[2] = {0, 0}, reflectionSlots[2] = {0, 0};
    bool contactSlotBusy[2] = {false, false}, reflectionSlotBusy[2] = {false, false};
    bool contactFormatSupported = true;   // R8 storage images
    VkSampler screenNearestSampler = VK_NULL_HANDLE, screenLinearSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout screenSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout screenLayout = VK_NULL_HANDLE;
    // Made the first frame each effect runs, so a game with them off never compiles them.
    VkPipeline contactPipeline = VK_NULL_HANDLE, ssrPipeline = VK_NULL_HANDLE, motionBlurPipeline = VK_NULL_HANDLE;
    VkPipeline dofPipelines[3] = {};
    // This frame's decisions (prepareScreenEffects).
    bool contactThisFrame = false;
    bool reflectionsThisFrame = false;   // the history copy runs
    bool reflectionTraceThisFrame = false;   // and the trace, which needs last frame's
    bool motionBlurThisFrame = false;
    bool dofThisFrame = false;
    glm::vec3 contactSunView{0.0f, 1.0f, 0.0f};   // towards the sun, view space
    float motionBlurScale = 0.0f;   // strength * shutter / frame seconds
    float dofRadius = 0.0f;   // full-resolution pixels
    // V1's history: last frame's scene in reflectionTargets.previous, and its camera.
    bool reflectionHistory = false;
    bool reflectionLayoutsReady = false;
    RenderViewId reflectionView;
    glm::mat4 reflectionPreviousViewProjection{1.0f};
    bool cameraCutThisFrame = false;   // Renderer::cutCamera, kept past decideHistory

    void createScreenEffects();   // samplers and layouts; at start-up
    void destroyScreenEffects();
    bool contactWanted() const;
    bool reflectionsWanted() const;
    bool motionBlurWanted() const;
    bool dofWanted() const;
    bool screenPrepassWanted() const { return contactWanted() || reflectionsWanted() || dofWanted(); }
    void updateScreenEffectTargets();   // at a frame boundary, like the others
    void destroyScreenEffectTargets();   // the GPU must be idle (resize, shutdown)
    void destroyContactTargets(ContactTargets& targets);
    void destroyReflectionTargets(ReflectionTargets& targets);
    void destroyMotionBlurTargets(MotionBlurTargets& targets);
    void destroyDofTargets(DofTargets& targets);
    // Decides this frame's effects and fills their header fields (writeFrameData).
    void prepareScreenEffects(FrameData& header, const LightData* lights, uint32_t directionalCount);
    void finishScreenEffects();   // after submit: this frame becomes the reflections' history
    void recordContactShadows(VkCommandBuffer cmd, Frame& f);
    void recordReflections(VkCommandBuffer cmd, Frame& f);
    void recordReflectionCopy(VkCommandBuffer cmd);
    void recordMotionBlur(VkCommandBuffer cmd, Frame& f);
    void recordMotionBlurCopy(VkCommandBuffer cmd);
    void recordDepthOfField(VkCommandBuffer cmd, Frame& f, uint32_t step);

    // ---- The modern look (RendererGlobalIllumination.cpp, RendererSky.cpp) -------------
    // M2b global illumination: the GiVolume's geometry voxelized from three axes, a distance
    // field by jump flooding, probes moved out of geometry, then each frame every probe's rays
    // traced through the field and folded into two atlases that mesh.frag reads (gi.glsl).
    // Its images keep their own barriers, like bloom's: only these passes write them.
    struct GiTargets {
        GiGrid grid;
        glm::vec3 fieldOrigin{0.0f}, probeOrigin{0.0f};
        vk::Image albedo, normal, emissive, seeds[2], field;   // 3D, grid.voxels
        vk::Image irradiance, depth;   // the probe atlases, 2D
        uint32_t tilesX = 0;
        uint32_t probes = 0;
        uint32_t rayCapacity = 0;   // rays a probe the ray buffer holds
        vk::Buffer offsets, rays;
        VkDeviceAddress offsetsAddress = 0, raysAddress = 0;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t pair = 0;   // which pair of bindless slots the atlases sit in
        uint32_t updates = 0;   // probe updates since made (their running average starts fresh)
        uint32_t finalSeeds = 0;
        uint64_t fieldBuilds = 0;
        uint64_t bytes = 0;
        bool valid() const { return field.image != VK_NULL_HANDLE; }
    };
    LookSettings lookSettings;   // asked for
    LookStats lastLookStats;
    GlobalIlluminationDesc giDesc;
    GiTargets giTargets;
    uint32_t giSlots[2][2] = {{0, 0}, {0, 0}};
    bool giSlotBusy[2] = {false, false};
    VkSampler giFieldSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout giSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout giComputeLayout = VK_NULL_HANDLE, giVoxelLayout = VK_NULL_HANDLE;
    // Made the first frame global illumination runs.
    VkPipeline giFieldPipeline = VK_NULL_HANDLE, giTracePipeline = VK_NULL_HANDLE, giUpdatePipeline = VK_NULL_HANDLE;
    VkPipeline giVoxelPipeline = VK_NULL_HANDLE;
    // This frame's decisions (prepareGlobalIllumination).
    bool giThisFrame = false;
    bool softShadowsThisFrame = false;   // M4: the sun has a size and soft_shadows is on
    bool giFieldThisFrame = false;
    uint32_t giFramesSinceField = 0;
    uint32_t giRaysThisFrame = 0;
    glm::mat3 giRotation{1.0f};
    uint32_t giRandom = 0x9E3779B9u;
    std::vector<uint32_t> giDraws;   // gatheredDraws inside the field, voxelized this frame

    void createGlobalIllumination();   // sampler and layouts; at start-up
    void destroyGlobalIllumination();
    bool giWanted() const;
    void updateGiTargets();   // at a frame boundary, like the others
    void destroyGiTargets(GiTargets& targets);
    void prepareGlobalIllumination(FrameData& header);
    void recordGiField(VkCommandBuffer cmd, Frame& f);
    void recordGiProbes(VkCommandBuffer cmd, Frame& f);
    vk::Image createVolume(glm::uvec3 size, VkFormat format, VkImageUsageFlags usage);

    // M3 physical sky (RendererSky.cpp): three small tables (atmosphere.glsl) and, with
    // clouds, a panorama of the upper sky. Made while the scene's Environment asks for the
    // atmosphere; their images keep their own barriers, like GI's.
    struct SkyTargets {
        vk::Image transmittance, multiScatter, view, clouds;   // clouds: none with cloud_quality off
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[4] = {};   // a storage-image set for each, to write it
        SkyQuality quality = SkyQuality::High;
        CloudQuality cloudQuality = CloudQuality::Off;
        uint64_t bytes = 0;
        bool valid() const { return view.image != VK_NULL_HANDLE; }
    };
    struct SkyAirKey {
        float density = -1.0f, haze = -1.0f;
        bool operator==(const SkyAirKey&) const = default;
    };
    SkyTargets skyTargets;
    SkyAirKey skyAir;   // what the transmittance and multiple scattering tables were made for
    uint32_t skySlots[4] = {0, 0, 0, 0};
    bool skyBusy = false;   // retired targets still in flight: their slots can't be reused yet
    VkDescriptorSetLayout skySetLayout = VK_NULL_HANDLE;
    VkPipelineLayout skyComputeLayout = VK_NULL_HANDLE;
    VkPipeline skyAtmospherePipeline = VK_NULL_HANDLE, skyCloudsPipeline = VK_NULL_HANDLE;
    bool skyThisFrame = false, skyTablesThisFrame = false, cloudsThisFrame = false;
    glm::vec3 skySun{0.0f, 1.0f, 0.0f};   // toward the first directional light
    glm::vec3 skySunColor{0.0f};   // its colour before the air tints it
    void createSky();
    void destroySky();
    bool skyWanted() const;
    CloudQuality effectiveCloudQuality() const;
    void updateSkyTargets();
    void destroySkyTargets(SkyTargets& targets);
    // Tints directional lights by the air between them and the camera, and fills the
    // header's sky fields (writeFrameData, before the lights are copied).
    void prepareSky(FrameData& header, LightData* lights, uint32_t directionalCount, float sunSourceSize);
    void recordSkyTables(VkCommandBuffer cmd);

    // ---- Retiring resources -----------------------------------------------------------
    // Freed once every frame submitted so far has finished, checked at each frame start.
    // Turning an effect off releases its images this way, without waiting for the GPU.
    struct Retired {
        uint64_t afterFrame;   // frameTimeline value that means the GPU is done with it
        std::function<void()> destroy;
    };
    std::vector<Retired> retired;
    void retire(std::function<void()> destroy);
    void collectRetired(bool all);   // all: the GPU is idle (shutdown, resize)

    // ---- Screenshots ------------------------------------------------------------------

    vk::Buffer screenshotBuffer;
    VkExtent2D screenshotExtent{};

    void recordScreenshotCopy(VkCommandBuffer cmd);

    // Waits for the frame that copied the image, then writes the PNG.
    void finishScreenshot();

    vk::ImageState swapchainState;

    // ---- Identity and reports (RendererReports.cpp) -----------------------------------

    RenderViewId currentView;   // the view being drawn (Renderer::setCamera)
    uint32_t viewChanges = 0;   // times the view changed: each one starts history afresh
    std::string loggedFallbacks;   // the settings fallbacks last logged

    void setView(RenderViewId id);
    RendererCapabilities capabilities() const;
    std::vector<EffectiveSetting> effectiveSettings() const;
    // Logs requested settings the device can't honour, once each time that changes.
    void logSettingFallbacks();
    RendererMemoryReport memoryReport() const;
};

}   // namespace shockwave
