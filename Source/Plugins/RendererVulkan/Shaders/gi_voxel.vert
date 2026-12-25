#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require

// Global illumination's voxelization (M2b, RendererGlobalIllumination.cpp): the scene's draw
// table seen straight along one axis of the GiVolume, at one pixel a field cell, so each
// fragment marks the cell its surface passes through. Drawn three times, along x, y and z,
// so surfaces at any angle leave no gaps. Same vertex pulling as shadow.vert.
#include "draw.glsl"

// Must match GiVoxelPushConstants in RendererGlobalIllumination.cpp.
layout(push_constant, scalar) uniform PushConstants {
    DrawBuffer drawBuffer;
    uvec2 pad;
    mat4 viewProjection;   // world to this axis's view of the field
    vec3 origin;   // the field's corner
    float voxelSize;
    uvec3 voxels;
    uint axis;
} pc;

layout(location = 0) out vec4 vUvs;
layout(location = 1) out vec3 vWorld;
layout(location = 2) out vec3 vNormal;
layout(location = 3) out vec4 vColor;
layout(location = 4) flat out uint vDraw;

void main() {
    DrawData draw = pc.drawBuffer.draws[gl_InstanceIndex];
    Vertex v = VertexBuffer(draw.vertexBuffer).vertices[gl_VertexIndex];
    vec4 world = draw.model * vec4(v.position, 1.0);
    if (draw.wind > 0.0) world.xyz += windOffset(draw.wind, v.position.y, world.xyz, draw.windPhase);
    gl_Position = pc.viewProjection * world;
    vUvs = vertexUvs(draw, v, gl_VertexIndex);
    vWorld = world.xyz;
    vNormal = normalize(mat3(draw.normalMatrix) * v.normal);
    vColor = v.color * draw.tint;
    vDraw = gl_InstanceIndex;
}
