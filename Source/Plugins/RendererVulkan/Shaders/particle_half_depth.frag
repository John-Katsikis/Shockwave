#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require

// PT7b: the half-resolution depth. Each pixel takes the farthest of the 2x2 block of the
// scene's depth under it (the smallest, in reverse-Z): Renderer/Particles.h particleHalfDepth.
#include "particle_half.glsl"

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) * 2;
    float d = min(min(fullDepthAt(p), fullDepthAt(p + ivec2(1, 0))), min(fullDepthAt(p + ivec2(0, 1)), fullDepthAt(p + ivec2(1, 1))));
    gl_FragDepth = d;
}
