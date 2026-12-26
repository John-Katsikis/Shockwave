#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

// Marks the field cell under each fragment as solid, with the surface's colour (what light
// bouncing off it takes on), its normal and the light it gives off. Many fragments may land
// in one cell; whichever writes last wins, which is close enough at this size.
#define DRAW_SAMPLING
#include "draw.glsl"

layout(push_constant, scalar) uniform PushConstants {
    DrawBuffer drawBuffer;
    uvec2 pad;
    mat4 viewProjection;
    vec3 origin;
    float voxelSize;
    uvec3 voxels;
    uint axis;
} pc;

layout(set = 1, binding = 0, rgba8) uniform writeonly image3D albedoVolume;   // rgb colour, a 1: solid
layout(set = 1, binding = 1, rgba8) uniform writeonly image3D normalVolume;   // normal * 0.5 + 0.5
layout(set = 1, binding = 2, rgba16f) uniform writeonly image3D emissiveVolume;

layout(location = 0) in vec4 vUvs;
layout(location = 1) in vec3 vWorld;
layout(location = 2) in vec3 vNormal;
layout(location = 3) in vec4 vColor;
layout(location = 4) flat in uint vDraw;

void main() {
    DrawData draw = pc.drawBuffer.draws[vDraw];
    SlotBinding slot = draw.slots[kBaseColor];
    vec4 base = sampleSlot(draw.textureIndex, slot, slotUv(slot, vUvs)) * vColor;
    if (draw.alphaCutoff >= 0.0 && base.a < draw.alphaCutoff) discard;
    ivec3 cell = ivec3(floor((vWorld - pc.origin) / pc.voxelSize));
    if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, ivec3(pc.voxels)))) discard;
    vec3 emissive = draw.emissive;
    if (draw.emissiveTexture != 0u) {
        SlotBinding e = draw.slots[kEmissive];
        emissive *= sampleSlot(draw.emissiveTexture, e, slotUv(e, vUvs)).rgb;
    }
    // Metals bounce their colour only as reflections; diffuse bounce sees them dark.
    vec3 albedo = clamp(base.rgb * (1.0 - draw.metallic * 0.8), 0.0, 1.0);
    vec3 n = normalize(vNormal);   // as modelled: a ray meeting its back is inside something
    imageStore(albedoVolume, cell, vec4(albedo, 1.0));
    imageStore(normalVolume, cell, vec4(n * 0.5 + 0.5, 1.0));
    imageStore(emissiveVolume, cell, vec4(emissive, 1.0));
}
