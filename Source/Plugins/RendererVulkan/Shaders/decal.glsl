// Projected decals (G08): the GLSL twin of Renderer/Decals.h's per-pixel rules, and the
// frame's decal table. Must match DecalData in RendererImpl.h.
struct DecalData {
    mat4 boxToWorld;   // the unit box [-0.5, 0.5]^3 to the world
    mat4 worldToBox;
    vec4 color;   // linear rgb, a: opacity
    vec3 facing;   // world direction surfaces face to take it in full (the box's +Z)
    float fadeStartCos;   // cos(angle_fade): full strength up to here, nothing side-on
    uint texture;   // bindless slot
    uint channels;   // 1: colour, 2: roughness and metallic, 4: normal, 8: emission
    uint receiverMask;
    float roughness;
    float metallic;
    uint normalTexture;   // bindless slot, tangent-space normal map
    uint emissiveTexture;   // bindless slot (0: white)
    float normalStrength;
    vec3 emissive;   // linear radiance
    float pad0;
};
layout(buffer_reference, scalar) readonly buffer DecalBuffer {
    DecalData decals[];
};
// Normal and emissive decals, which opaque shading applies itself (RendererDecals.cpp).
layout(buffer_reference, scalar) readonly buffer ExtraDecals {
    uint count;
    uint pad0, pad1, pad2;
    DecalData decals[];
};
const uint kDecalAlbedo = 1u, kDecalRoughnessMetallic = 2u, kDecalNormal = 4u, kDecalEmissive = 8u;

// A normal map's texel on a surface with this world normal (Renderer/Decals.h decalNormal):
// the box's +X is the tangent, +Y up the texture.
vec3 decalNormal(DecalData d, vec3 surface, vec3 texel) {
    vec3 t = d.boxToWorld[0].xyz;
    t -= surface * dot(surface, t);
    float tl = length(t);
    if (!(tl > 1e-6)) return surface;
    t /= tl;
    vec3 b = cross(surface, t);
    if (dot(b, d.boxToWorld[1].xyz) < 0.0) b = -b;
    vec3 m = texel * 2.0 - 1.0;
    m.xy *= d.normalStrength;
    m.z = max(m.z, 1e-3);
    return normalize(t * m.x + b * m.y + surface * m.z);
}

float decalAngleFade(DecalData d, vec3 normal) {
    float c = dot(normal, d.facing);
    if (!(c > 0.0)) return 0.0;
    return clamp(c / d.fadeStartCos, 0.0, 1.0);
}
