// Shared by every pass that draws the scene's meshes (mesh, shadow): the draw table, the
// vertex layout, and how a material slot finds its texel. One copy, so the alpha a shadow
// map cuts out is exactly the alpha the scene cuts out (G02).
//
// Needs GL_EXT_buffer_reference, GL_EXT_buffer_reference_uvec2, GL_EXT_scalar_block_layout
// and GL_EXT_nonuniform_qualifier.

struct Vertex {
    vec3 position;
    vec3 normal;
    vec2 uv;
    vec4 color;
    vec4 tangent;   // xyz along +u; w: handedness of the bitangent
};

layout(buffer_reference, scalar) readonly buffer VertexBuffer {
    Vertex vertices[];
};
layout(buffer_reference, scalar) readonly buffer Uv1Buffer {
    vec2 uv1[];
};
layout(buffer_reference, scalar) readonly buffer LightmapUvBuffer {
    vec2 lightmapUv[];
};
// A draw's probe sample (G06): irradiance / pi spherical harmonics, rgb in xyz, in the
// order of Assets/LightingData.h. Must match ProbeData in RendererImpl.h.
struct ProbeData {
    vec4 sh[9];
};
layout(buffer_reference, scalar) readonly buffer ProbeBuffer {
    ProbeData probe;
};
// DrawData::indirectSource: where diffuse light from the surroundings comes from.
const uint kIndirectEnvironment = 0u, kIndirectLightmap = 1u, kIndirectProbes = 2u;

// How one material slot reads its texture. Must match SlotBinding in RendererImpl.h.
struct SlotBinding {
    vec2 offset;
    vec2 scale;
    float rotation;   // radians; KHR_texture_transform's
    uint samplerAndSet;   // bits 0..15: sampler, bit 16: UV set 1
};

// Slots, in MaterialSlot order.
const uint kBaseColor = 0u, kNormal = 1u, kMetallicRoughness = 2u, kEmissive = 3u, kOcclusion = 4u;
// DrawData::flags
const uint kDerivativeTangents = 1u;   // the normal map's UVs don't follow the vertex tangents

// A draw's detail layer and second layer (A02). Must match LayerData in RendererImpl.h.
struct LayerData {
    uint detailColor;   // bindless slots; 0: the white texture (detailNormal: none)
    uint detailNormal;
    uint detailMask;
    uint detailMaskChannel;
    float detailStrength;
    float detailNormalScale;
    float detailRoughness;
    float detailRoughnessStrength;
    vec2 detailFade;   // metres from the camera: starts, finishes; finishes 0: never fades
    uint layerMask;
    uint layerBaseColor;
    uint layerNormal;
    uint layerMetallicRoughness;
    uint layerMaskSource;   // 0..3 the mask texture's channel, 4..6 the vertex colour's
    uint flags;
    vec4 layerBaseColorFactor;
    float layerMetallic;
    float layerRoughness;
    float layerNormalScale;
    float pad;
    SlotBinding slots[7];   // MaterialSlot::DetailColor onwards
};
layout(buffer_reference, scalar) readonly buffer LayerBuffer {
    LayerData layer;
};
// LayerData::flags
const uint kLayerDetail = 1u, kLayerSecond = 2u;
const uint kLayerDetailDerivativeTangents = 4u, kLayerSecondDerivativeTangents = 8u;
// LayerData::slots
const uint kDetailColor = 0u, kDetailNormal = 1u, kDetailMask = 2u, kLayerMaskSlot = 3u;
const uint kLayerBaseColor = 4u, kLayerNormal = 5u, kLayerMetallicRoughness = 6u;

// A draw's shading family (A07-A09, Renderer/Shading.h): clearcoat, transmission, skin,
// hair cards, water. Must match ShadingData in RendererImpl.h.
struct ShadingData {
    uint family;   // 0 standard, 1 skin, 2 hair card, 3 transmission, 4 terrain, 5 water
    uint flags;   // kShading*
    float clearcoat;
    float clearcoatRoughness;   // perceptual
    float clearcoatNormalScale;
    uint clearcoatTexture;   // bindless slots; 0: the white texture (clearcoatNormalTexture: none)
    uint clearcoatNormalTexture;
    uint transmissionTexture;
    float transmission;
    float ior;
    float thickness;   // metres in the world (the object's scale applied)
    float hairAnisotropy;
    vec3 absorption;   // sigma per metre, per channel
    uint hairDirection;   // root to tip: 0 +u, 1 +v
    vec3 skinRadius;   // metres per channel, times the strength
    float skinMaxPixels;
    uint skinReceiver;   // 1..255 in the skin pass; 0: none
    float pad0;
    uvec2 terrain;   // family terrain (W1b): a TerrainShadingBuffer; 0: none
    vec3 waterShallow;   // family water (W3): the body's colour, shallow to deep
    float waterDepthFade;   // metres
    vec3 waterDeep;
    float waterClarity;   // metres
    float waterInverseRippleScale;   // repeats a metre
    float waterRippleSpeed;   // metres a second
    float waterFoamDistance;   // metres; 0: none
    uint waterNormalTexture;   // bindless slot; 0: flat
    uvec2 graph;   // a material graph's GraphShadingBuffer (W4); 0: none
    SlotBinding slots[4];   // MaterialSlot::Clearcoat onwards
};
layout(buffer_reference, scalar) readonly buffer ShadingBuffer {
    ShadingData shading;
};
// A material graph's values (W4, Assets/MaterialGraph.h): its params, then its textures and
// their samplers (bindless slots). Must match GraphShadingData in RendererImpl.h.
struct GraphShadingData {
    vec4 params[16];
    uint textures[16];
    uint samplers[16];
};
layout(buffer_reference, scalar) readonly buffer GraphShadingBuffer {
    GraphShadingData graph;
};
// ShadingData::flags
const uint kShadingCoat = 1u, kShadingCoatDerivativeTangents = 2u;
const uint kShadingThin = 4u;   // transmission: a sheet, nothing bends
const uint kShadingAnisotropic = 8u;   // hair: the stretched highlight
const uint kShadingSkinDiffusion = 16u;   // skin: the scene leaves its diffuse light to the skin pass
const uint kShadingRefract = 32u;   // transmission medium and high: solid glass bends the background
const uint kShadingRoughTaps = 64u;   // transmission high: four more taps for rough glass
const uint kShadingSimplifiedGlass = 128u;   // transmission off (or no pass this frame): blended stand-in
const uint kShadingWaterLow = 256u;   // water_quality low: no refraction or foam, one ripple sample
// ShadingData::slots
const uint kClearcoatSlot = 0u, kClearcoatNormalSlot = 1u, kTransmissionSlot = 2u, kWaterNormalSlot = 3u;
// ShadingData::family
const uint kFamilyStandard = 0u, kFamilySkin = 1u, kFamilyHairCard = 2u, kFamilyTransmission = 3u, kFamilyTerrain = 4u,
           kFamilyWater = 5u;

// A painted terrain draw's layers (W1b, Renderer/Shading.h). Must match TerrainShadingData
// in RendererImpl.h.
struct TerrainLayerData {
    uint baseColor;   // bindless slots; 0: white (normal: none)
    uint normal;
    uint metallicRoughness;
    uint layerSampler;   // a material sampler, for all three
    vec4 baseColorFactor;
    float roughness;
    float metallic;
    float normalScale;
    float inverseUvMetres;
};
struct TerrainShadingData {
    uint weights;   // bindless slot of the RGBA8 weights, one texel per terrain point
    uint layers;   // bit i: layer i is sampled in this draw
    uint flags;   // kTerrain*
    uint weightsSampler;   // a material sampler, clamped at the edges
    vec2 weightScale;   // weights uv = world XZ * weightScale + weightOffset
    vec2 weightOffset;
    vec2 corner;   // world XZ of the terrain's corner, where the layers' UVs start
    vec2 pad2;
    TerrainLayerData layer[4];
};
layout(buffer_reference, scalar) readonly buffer TerrainShadingBuffer {
    TerrainShadingData terrain;
};
// TerrainShadingData::flags
const uint kTerrainLow = 1u;   // terrain_quality low: the two heaviest layers, no normal maps
const uint kTerrainTriplanar = 2u;   // the triplanar setting: steep slopes projected from the side

// One entry per draw in the frame's draw table. Must match DrawData in RendererImpl.h.
struct DrawData {
    mat4 mvp;
    mat4 model;
    mat4 normalMatrix;
    vec4 tint;
    vec2 uvScale;
    uvec2 vertexBuffer;   // a VertexBuffer: MoltenVK (macOS) reads references kept inside buffers as null
    uint textureIndex;
    float alphaCutoff;
    float roughness;
    float metallic;
    vec3 emissive;
    uint normalTexture;   // 0: none
    uint metallicRoughnessTexture;
    uint emissiveTexture;
    uint occlusionTexture;
    float normalScale;
    float occlusionStrength;
    uint flags;
    uvec2 uv1Buffer;   // a Uv1Buffer; 0: the mesh has no second UV set, UV0 stands in
    SlotBinding slots[5];
    uvec2 layers;   // a LayerBuffer; 0: no detail or second layer
    uvec2 lightmapUvBuffer;   // a LightmapUvBuffer, with kIndirectLightmap
    uint lightmapTexture;   // bindless slot, with kIndirectLightmap
    uint indirectSource;
    uvec2 probes;   // a ProbeBuffer, with kIndirectProbes
    // Local reflection probes (G07, reflection.glsl): index + 1 of the first in the low 16
    // bits and of the second in the high 16; 0: the global environment only.
    uint reflections;
    uint decalLayers;   // G08: decal receiver layer bits (Renderer/Decals.h); 0 for blended draws
    // G09: where the draw was last frame, for motion vectors: last frame's unjittered view
    // projection times its model matrix, and its vertices then (a skinned draw's previous
    // pose; 0: the same vertices as now). history 0: no previous pose, no motion written.
    mat4 previousMvp;
    uvec2 previousVertexBuffer;
    uint history;
    float wind;   // W2a: metres of sway per metre above the origin; 0: still
    uvec2 shading;   // a ShadingBuffer (A07-A09); 0: standard without a coat
    float windPhase;   // W2a: wind time * rate, this frame...
    float previousWindPhase;   // ...and last (motion vectors)
    float parallaxScale;   // M5: depth carved by the normal map's alpha; 0: flat
    uint pad2;
};

layout(buffer_reference, scalar) readonly buffer DrawBuffer {
    DrawData draws[];
};

// Wind (W2a, foliage): where a vertex sways to, in the world, at model-space height y and
// world position world. Roots (y 0) stay still. Must match mesh.vert and shadow.vert's use.
const vec3 kWindDirection = vec3(1.0, 0.0, 0.3);
vec3 windOffset(float wind, float y, vec3 world, float phase) {
    return kWindDirection * (wind * max(y, 0.0) * sin(phase + world.x * 0.35 + world.z * 0.27));
}

// Both UV sets of a vertex, with the draw's uvScale (MeshRenderer tiling) applied.
vec4 vertexUvs(DrawData draw, Vertex v, uint index) {
    vec2 uv1 = v.uv;
    if (draw.uv1Buffer != uvec2(0u)) uv1 = Uv1Buffer(draw.uv1Buffer).uv1[index];
    return vec4(v.uv, uv1) * draw.uvScale.xyxy;
}

// The slot's UVs: uv' = offset + R(rotation) * (scale * uv), R = [cos sin; -sin cos].
// An identity transform returns uv untouched, bit for bit.
vec2 slotUv(SlotBinding slot, vec4 uvs) {
    vec2 uv = (slot.samplerAndSet & 0x10000u) != 0u ? uvs.zw : uvs.xy;
    uv *= slot.scale;
    if (slot.rotation != 0.0) {
        float c = cos(slot.rotation), s = sin(slot.rotation);
        uv = vec2(c * uv.x + s * uv.y, -s * uv.x + c * uv.y);
    }
    return uv + slot.offset;
}
uint slotSampler(SlotBinding slot) { return slot.samplerAndSet & 0xFFFFu; }

#ifdef DRAW_SAMPLING
// The bindless tables, set 0 (RendererPipelines.cpp createBindless).
layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 6) uniform sampler materialSamplers[];

vec4 sampleSlot(uint image, SlotBinding slot, vec2 uv) {
    return texture(sampler2D(textures[nonuniformEXT(image)], materialSamplers[nonuniformEXT(slotSampler(slot))]), uv);
}
// Base color alpha, as alpha testing sees it in every pass.
float baseAlpha(DrawBuffer table, uint draw, vec4 uvs, float vertexAlpha) {
    SlotBinding slot = table.draws[draw].slots[kBaseColor];
    return sampleSlot(table.draws[draw].textureIndex, slot, slotUv(slot, uvs)).a * vertexAlpha;
}
#endif
