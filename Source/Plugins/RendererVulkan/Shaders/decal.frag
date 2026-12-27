#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require

// The decal pass (G08, docs/GraphicsImplementation.md 12.2): for the visible surface at
// this pixel, as the surface prepass left it, whether it's inside the decal's box, on a
// layer the decal lands on and facing it; if so, the decal's premultiplied colour and
// coverage, blended "over" what earlier decals left (the pipeline's blend). Opaque
// shading then applies the result once: albedo = base (1 - A) + C (mesh.frag).
#include "frame.glsl"
#include "screen.glsl"
#include "decal.glsl"

layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linearSampler;
layout(set = 1, binding = 0) uniform sampler2D sceneDepth;   // the prepass's, nearest
layout(set = 1, binding = 1) uniform sampler2D surfaceNormals;   // octahedral, view space
layout(set = 1, binding = 2) uniform usampler2D decalLayers;   // the surface's receiver layers

layout(push_constant, scalar) uniform PushConstants {
    FrameBuffer frame;
    DecalBuffer decals;
} pc;

// The polish pass (decal_detail): the pipeline with the normal and emissive buffers too.
layout(constant_id = 0) const bool kDetail = false;

layout(location = 0) flat in uint vDecal;
layout(location = 0) out vec4 outAlbedo;   // premultiplied linear colour, coverage
layout(location = 1) out vec4 outMaterial;   // premultiplied roughness, metallic, -, coverage
layout(location = 2) out vec4 outNormal;   // premultiplied world normal, coverage (kDetail)
layout(location = 3) out vec4 outEmissive;   // premultiplied linear HDR emissive, coverage (kDetail)

void main() {
    DecalData d = pc.decals.decals[vDecal];
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(sceneDepth, pixel, 0).r;
    vec2 uv = (vec2(pixel) + 0.5) / pc.frame.renderSize;
    vec3 viewPosition;
    if (!viewPositionFromDepth(uv, depth, pc.frame.inverseProjection, viewPosition)) discard;   // sky
    // The view is rigid: its inverse is the transpose of its rotation.
    mat3 toWorld = transpose(mat3(pc.frame.view));
    vec3 world = toWorld * (viewPosition - pc.frame.view[3].xyz);
    vec3 local = (d.worldToBox * vec4(world, 1.0)).xyz;
    if (any(greaterThan(abs(local), vec3(0.5)))) discard;
    if ((texelFetch(decalLayers, pixel, 0).r & d.receiverMask) == 0u) discard;
    vec3 normal = toWorld * octDecode(texelFetch(surfaceNormals, pixel, 0).rg);
    float fade = decalAngleFade(d, normal);
    if (fade <= 0.0) discard;

    // u along +X, v down -Y; kept half a texel inside so filtering never reads the far edge.
    vec2 boxUv = vec2(local.x + 0.5, 0.5 - local.y);
    vec2 size = vec2(textureSize(sampler2D(textures[nonuniformEXT(d.texture)], linearSampler), 0));
    vec2 textureUv = clamp(boxUv, 0.5 / size, 1.0 - 0.5 / size);
    vec4 texel = texture(sampler2D(textures[nonuniformEXT(d.texture)], linearSampler), textureUv);
    float alpha = clamp(texel.a * d.color.a * fade, 0.0, 1.0);
    outAlbedo = (d.channels & kDecalAlbedo) != 0u ? vec4(texel.rgb * d.color.rgb * alpha, alpha) : vec4(0.0);
    outMaterial = (d.channels & kDecalRoughnessMetallic) != 0u
                      ? vec4(d.roughness * alpha, d.metallic * alpha, 0.0, alpha)
                      : vec4(0.0);
    if (kDetail) {
        outNormal = vec4(0.0);
        outEmissive = vec4(0.0);
        if ((d.channels & kDecalNormal) != 0u) {
            // The decal's frame on the surface: tangent along the box's +X laid onto the
            // surface, bitangent completing it (the box's +Y for a decal facing the surface).
            vec3 axisX = normalize(vec3(d.boxToWorld[0]));
            vec3 t = axisX - normal * dot(normal, axisX);
            float tl = length(t);
            if (tl > 1e-4) {
                t /= tl;
                vec3 b = cross(normal, t);
                vec2 mapSize =
                    vec2(textureSize(sampler2D(textures[nonuniformEXT(d.normalTexture)], linearSampler), 0));
                vec2 mapUv = clamp(boxUv, 0.5 / mapSize, 1.0 - 0.5 / mapSize);
                vec3 m = texture(sampler2D(textures[nonuniformEXT(d.normalTexture)], linearSampler), mapUv).xyz * 2.0 -
                         1.0;
                m.xy *= d.normalScale;
                m.z = max(m.z, 1e-3);
                vec3 bent = normalize(t * m.x + b * m.y + normal * m.z);
                outNormal = vec4(bent * alpha, alpha);
            }
        }
        if ((d.channels & kDecalEmissive) != 0u) {
            vec3 glow = d.emissive;
            if (d.emissiveTexture != 0u) {
                vec2 mapSize =
                    vec2(textureSize(sampler2D(textures[nonuniformEXT(d.emissiveTexture)], linearSampler), 0));
                vec2 mapUv = clamp(boxUv, 0.5 / mapSize, 1.0 - 0.5 / mapSize);
                glow *= texture(sampler2D(textures[nonuniformEXT(d.emissiveTexture)], linearSampler), mapUv).rgb;
            }
            outEmissive = vec4(glow * alpha, alpha);
        }
    }
}
