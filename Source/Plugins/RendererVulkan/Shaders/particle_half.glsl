// PT7b, shared by particle_half_depth.frag and particle_half_composite.frag: the bindless
// table, the frame, and ParticlePushConstants (RendererParticles.cpp) with the fields
// these passes use.
layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linearSampler;

#include "frame.glsl"

// Must match ParticlePushConstants in RendererParticles.cpp.
layout(push_constant, scalar) uniform PushConstants {
    mat4 viewProjection;
    uvec2 vertices;       // unused here
    uvec2 batches;        // unused here
    FrameBuffer frame;
    uint depthSlot;       // the scene's depth (reverse-Z)
    uint halfColorSlot;   // the half-resolution particles, premultiplied (ParticlePushConstants::backgroundSlot)
    uint flags;
    uint halfDepthSlot;   // the half-resolution depth (ParticlePushConstants::pad)
} pc;

float fullDepthAt(ivec2 pixel) {
    ivec2 size = ivec2(pc.frame.renderSize);
    return texelFetch(sampler2D(textures[nonuniformEXT(pc.depthSlot)], linearSampler), clamp(pixel, ivec2(0), size - 1), 0).r;
}

// Positive view distance of a reverse-Z depth at a full-resolution position; the sky (0)
// is infinitely far.
float viewDistanceAt(vec2 position, float depth) {
    if (depth <= 0.0) return 1e30;
    vec2 ndc = vec2(position.x / pc.frame.renderSize.x * 2.0 - 1.0, 1.0 - position.y / pc.frame.renderSize.y * 2.0);
    vec4 h = pc.frame.inverseProjection * vec4(ndc, depth, 1.0);
    return -h.z / h.w;
}
