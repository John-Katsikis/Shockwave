#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require

// PT7b: the half-resolution particles blended over the scene. Each pixel takes its four
// nearest half pixels, weighted by bilinear weight times 1 / (0.001 + the difference of
// their view distances), normalised (Renderer/Particles.h particleUpsampleWeights), so
// smoke doesn't bleed over the edges of nearer things. Premultiplied: the pipeline adds it
// over the scene times one minus its alpha.
#include "particle_half.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    vec2 full = gl_FragCoord.xy;
    ivec2 halfSize = (ivec2(pc.frame.renderSize) + 1) / 2;
    vec2 h = full * 0.5 - 0.5;
    ivec2 base = ivec2(floor(h));
    vec2 f = h - floor(h);
    float zFull = viewDistanceAt(full, fullDepthAt(ivec2(full)));
    const ivec2 offsets[4] = ivec2[4](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
    float bilinear[4] = float[4]((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 q = clamp(base + offsets[i], ivec2(0), halfSize - 1);
        float halfDepth = texelFetch(sampler2D(textures[nonuniformEXT(pc.halfDepthSlot)], linearSampler), q, 0).r;
        float zHalf = viewDistanceAt(vec2(q) * 2.0 + 1.0, halfDepth);
        float w = bilinear[i] / (0.001 + abs(zFull - zHalf));
        sum += texelFetch(sampler2D(textures[nonuniformEXT(pc.halfColorSlot)], linearSampler), q, 0) * w;
        total += w;
    }
    outColor = total > 0.0 ? sum / total : vec4(0.0);
}
