#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require

// PT7: camera-facing sprites, one ParticleSprite record each (Renderer/Particles.h),
// turned into their quads here: six vertices per sprite, no index buffer. The corners,
// uvs and defaults are expandParticleSprite's, so a sprite looks exactly as on the
// triangle path, and the same particle.frag draws it.

#include "frame.glsl"

// Must match ParticleSprite in Renderer/Particles.h.
struct ParticleSprite {
    vec3 center;
    uint color;      // RGBA8, sRGB-encoded rgb
    vec2 halfSize;
    float rotation;  // radians, from Effekseer's billboard right
    uint params;     // half2: flipbook rate, alpha threshold
    vec4 uvRect;     // min u, min v, max u, max v
    vec4 nextUvRect;
};

layout(buffer_reference, scalar) readonly buffer ParticleSprites {
    ParticleSprite sprites[];
};
layout(buffer_reference, scalar) readonly buffer ParticleBatches {
    uint unused[];
};

// Must match ParticlePushConstants in RendererParticles.cpp; vertices holds the sprites.
layout(push_constant, scalar) uniform PushConstants {
    mat4 viewProjection;
    ParticleSprites sprites;
    ParticleBatches batches;
    FrameBuffer frame;
    uint depthSlot;
    uint backgroundSlot;
    uint flags;
    uint pad;
} pc;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outUv;
layout(location = 2) out vec2 outAlphaUv;
layout(location = 3) out vec2 outNextUv;
layout(location = 4) out vec3 outNormal;
layout(location = 5) out vec2 outParams;
layout(location = 6) flat out uint outBatch;
layout(location = 7) out vec3 outWorldPosition;
// Distortion (A04), Effekseer's: where a metre along the tangent and the binormal lands
// in clip space, for the fragment to measure the scene's displacement on screen with.
layout(location = 8) out vec4 outClipTangent;
layout(location = 9) out vec4 outClipBinormal;
// PT2: the advanced textures' own uvs, two to a slot.
layout(location = 10) out vec4 outDistortionBlendUv;   // xy distortion, zw blend
layout(location = 11) out vec4 outBlendAlphaDistortionUv;   // xy blend alpha, zw blend distortion

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

// The quad's two triangles, as the triangle path indexes them (kParticleQuadIndices).
const uint kCorners[6] = uint[6](3u, 1u, 0u, 3u, 0u, 2u);

void main() {
    ParticleSprite s = pc.sprites.sprites[gl_VertexIndex / 6];
    uint corner = kCorners[gl_VertexIndex % 6];
    // Effekseer's billboard axes (particleSpriteAxes): its camera front is the view's third row.
    mat4 view = pc.frame.view;
    vec3 front = vec3(view[0][2], view[1][2], view[2][2]);
    vec3 r0 = normalize(cross(vec3(0.0, 1.0, 0.0), front));
    vec3 u0 = normalize(cross(front, r0));
    float c = cos(s.rotation), sn = sin(s.rotation);
    vec3 right = r0 * c + u0 * sn;
    vec3 up = u0 * c - r0 * sn;
    // Lower left, lower right, upper left, upper right.
    float sx = (corner & 1u) != 0u ? 1.0 : -1.0;
    float sy = corner >= 2u ? 1.0 : -1.0;
    vec3 position = s.center + right * (sx * s.halfSize.x) + up * (sy * s.halfSize.y);
    bool maxU = sx > 0.0, maxV = sy < 0.0;
    gl_Position = pc.viewProjection * vec4(position, 1.0);
    vec4 color = unpackUnorm4x8(s.color);
    outColor = vec4(srgbToLinear(color.rgb), color.a);
    outUv = vec2(maxU ? s.uvRect.z : s.uvRect.x, maxV ? s.uvRect.w : s.uvRect.y);
    outAlphaUv = vec2(0.0);
    outNextUv = vec2(maxU ? s.nextUvRect.z : s.nextUvRect.x, maxV ? s.nextUvRect.w : s.nextUvRect.y);
    // The triangle path's unlit defaults: normal +Y, tangent +X, after their unorm8 round trip.
    vec3 normal = vec3(128.0, 255.0, 128.0) / 255.0 * 2.0 - 1.0;
    vec3 tangent = vec3(255.0, 128.0, 128.0) / 255.0 * 2.0 - 1.0;
    outNormal = normal;
    outParams = unpackHalf2x16(s.params);
    outBatch = gl_InstanceIndex;
    outWorldPosition = position;
    outClipTangent = pc.viewProjection * vec4(position + tangent, 1.0);
    outClipBinormal = pc.viewProjection * vec4(position + cross(normal, tangent), 1.0);
    outDistortionBlendUv = vec4(0.0);
    outBlendAlphaDistortionUv = vec4(0.0);
}
