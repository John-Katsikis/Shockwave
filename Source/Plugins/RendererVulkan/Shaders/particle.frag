#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require

// Particles: texture times vertex color times the batch's tint, in linear HDR. Blending
// (alpha, add, subtract, multiply) is fixed-function, one pipeline per mode. The reactive
// variant (G09) writes how much each particle changes what's behind it instead, for TAA.
//
// A04: soft particles fade against the scene's depth; distortion batches show the scene
// behind them, displaced; lit batches can take every light in the frame (scene lighting).
// PT1: lit batches take the lights' shadows (particle_shadows) and can be normal mapped.
// PT2: Effekseer's advanced texture features (particle_detail full), with its maths: UV
// distortion, blend textures and falloff.
layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linearSampler;
// Binding 2 is the shadow comparison sampler; shadows.glsl compares by hand instead (Apple GPUs).

#include "frame.glsl"
#include "clusters.glsl"
#include "fog.glsl"
#include "shadows.glsl"

// Must match ParticleBatchData in RendererImpl.h.
struct ParticleBatchData {
    vec4 tint;          // linear; rgb may exceed 1
    vec4 edgeColor;     // alpha cutoff edge: rgb, a = width
    vec3 lightDirection;
    uint texture;
    vec3 lightColor;
    uint alphaTexture;
    vec3 ambient;
    uint flags;
    float emissive;
    uint blend;         // ParticleBlend
    float softDistance; // metres; 0: no fade against the scene
    float softNear;     // metres; 0: no fade near the camera
    float softNearOffset;
    float distortion;   // metres at full strength
    vec2 motionScale;   // kFlipbookMotion: uv a full motion vector moves over one frame
    uint motionTexture;
    uint normalTexture; // kNormalMap: tangent-space normals at the color uv
    uint uvDistortionTexture;   // kUVDistortion
    float uvDistortionIntensity;
    uint blendTexture;          // kBlendTexture
    uint blendAlphaTexture;     // 0: none
    uint blendDistortionTexture;// 0: none
    float blendDistortionIntensity;
    uint blendMode;             // ParticleTextureBlend
    uint falloffMode;           // kFalloff: ParticleFalloffBlend
    float falloffPower;
    float pad0;
    vec4 falloffBegin;          // facing the camera
    vec4 falloffEnd;            // edge on
};

layout(buffer_reference, scalar) readonly buffer ParticleVertices {
    uint unused[];
};
layout(buffer_reference, scalar) readonly buffer ParticleBatches {
    ParticleBatchData batches[];
};

// Must match ParticlePushConstants in RendererParticles.cpp.
layout(push_constant, scalar) uniform PushConstants {
    mat4 viewProjection;
    ParticleVertices vertices;
    ParticleBatches batches;
    FrameBuffer frame;
    uint depthSlot;        // scene depth (reverse-Z) to fade and reject against; 0: none
    uint backgroundSlot;   // the scene before particles, for distortion; 0: none
    uint flags;            // kPass*
    uint pad;
} pc;

// Flags, as in Renderer/Particles.h.
const uint kLit = 1u << 0;
const uint kFlipbookBlend = 1u << 1;
const uint kAlphaTexture = 1u << 2;
const uint kClampUv = 1u << 3;
const uint kAlphaCutoff = 1u << 4;
const uint kDistortion = 1u << 5;
const uint kFlipbookMotion = 1u << 6;
const uint kNormalMap = 1u << 7;
const uint kUVDistortion = 1u << 8;
const uint kBlendTexture = 1u << 9;
const uint kFalloff = 1u << 10;
const uint kBlendMultiply = 4u;
// ParticlePushConstants::flags, as in RendererParticles.cpp.
const uint kPassSceneLighting = 1u << 0;
const uint kPassSoft = 1u << 1;
const uint kPassShadowSun = 1u << 2;   // particle_shadows sun or all: directional lights' cascades
const uint kPassShadowLocal = 1u << 3;   // particle_shadows all: point and spot lights' maps too
const uint kPassHalf = 1u << 4;   // PT7b: the half-resolution pass (fragCoord)
// Renderer/Particles.h kParticleShadowLift: the look-up moves this far toward the light, so
// a soft card doesn't shadow itself.
const float kShadowLift = 0.15;
// The furthest distortion moves a look-up, in uv: a tenth of the screen.
const float kMaxDistortionUv = 0.1;

layout(location = 0) in vec4 inColor;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec2 inAlphaUv;
layout(location = 3) in vec2 inNextUv;
layout(location = 4) in vec3 inNormal;
layout(location = 5) in vec2 inParams;
layout(location = 6) flat in uint inBatch;
layout(location = 7) in vec3 inWorldPosition;
layout(location = 8) in vec4 inClipTangent;
layout(location = 9) in vec4 inClipBinormal;
layout(location = 10) in vec4 inDistortionBlendUv;   // xy distortion, zw blend
layout(location = 11) in vec4 inBlendAlphaDistortionUv;   // xy blend alpha, zw blend distortion
layout(location = 0) out vec4 outColor;

layout(constant_id = 0) const bool kReactive = false;
const uint kBlendOpaque = 0u, kBlendAlpha = 1u;

vec4 sampleTexture(uint index, vec2 uv, bool clampUv) {
    if (clampUv) uv = clamp(uv, 0.0, 1.0);
    return texture(sampler2D(textures[nonuniformEXT(index)], linearSampler), uv);
}

// A flipbook frame between two cells, blended along motion vectors (kFlipbookMotion):
// each cell's motion texture says where its pixels go by the next frame, in -1..1 times
// b.motionScale (red right, green down, 0.5 for still). The current frame is pushed
// forward by the rate and the next one pulled back by the rest, so they meet where the
// smoke is at this moment, and only then cross-fade: no double image.
vec4 flipbookMotion(ParticleBatchData b, vec2 uv, vec2 nextUv, float rate, bool clampUv) {
    vec2 motion = (sampleTexture(b.motionTexture, uv, clampUv).rg * 2.0 - 1.0) * b.motionScale;
    vec2 nextMotion = (sampleTexture(b.motionTexture, nextUv, clampUv).rg * 2.0 - 1.0) * b.motionScale;
    vec4 current = sampleTexture(b.texture, uv - motion * rate, clampUv);
    vec4 next = sampleTexture(b.texture, nextUv + nextMotion * (1.0 - rate), clampUv);
    return mix(current, next, rate);
}


vec3 linearToSrgb(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

// Renderer/Particles.h particleUVDistortionOffset, Effekseer's UVDistortionOffset: red and
// green, -1..1, green flipped (top-left texture origin), times the intensity. Effekseer
// takes the texture from its colour images, which Shockwave decodes from sRGB; the offset
// uses the stored values, as in the Effekseer editor, so they're encoded back. The texture
// repeats, as Effekseer's do unless set otherwise.
vec2 uvDistortionOffset(uint texture, vec2 uv, float intensity) {
    vec2 rg = linearToSrgb(sampleTexture(texture, uv, false).rgb).rg;
    return vec2(rg.x * 2.0 - 1.0, -(rg.y * 2.0 - 1.0)) * intensity;
}

// Renderer/Particles.h particleTextureBlend, Effekseer's ApplyTextureBlending: the blend
// texture (its uv moved by its own distortion texture, its alpha times the blend alpha
// texture's red * alpha) over the colour by b.blendMode. 0 slots: white, or none.
vec3 blendTexture(ParticleBatchData b, vec3 color) {
    vec2 offset = vec2(0.0);
    if (b.blendDistortionTexture != 0u)
        offset = uvDistortionOffset(b.blendDistortionTexture, inBlendAlphaDistortionUv.zw, b.blendDistortionIntensity);
    vec4 blend = sampleTexture(b.blendTexture, inDistortionBlendUv.zw + offset, false);
    if (b.blendAlphaTexture != 0u) {
        vec4 a = sampleTexture(b.blendAlphaTexture, inBlendAlphaDistortionUv.xy + offset, false);
        blend.a *= a.r * a.a;
    }
    if (b.blendMode == 0u) return blend.a * blend.rgb + (1.0 - blend.a) * color;
    if (b.blendMode == 1u) return color + blend.rgb * blend.a;
    if (b.blendMode == 2u) return color - blend.rgb * blend.a;
    return color * (blend.rgb * blend.a);
}

// This pixel in full-resolution coordinates: the half-resolution pass (PT7b) draws into an
// image half the scene's size, so its pixels cover two of the scene's each way.
vec2 fragCoord() {
    return (pc.flags & kPassHalf) != 0u ? gl_FragCoord.xy * 2.0 : gl_FragCoord.xy;
}

// Positive view distance of a reverse-Z device depth at this pixel; the sky (0) is infinitely far.
float viewDistance(float depth) {
    if (depth <= 0.0) return 1e30;
    vec2 ndc = vec2(fragCoord().x / pc.frame.renderSize.x * 2.0 - 1.0, 1.0 - fragCoord().y / pc.frame.renderSize.y * 2.0);
    vec4 h = pc.frame.inverseProjection * vec4(ndc, depth, 1.0);
    return -h.z / h.w;
}

float sceneDepth(ivec2 pixel) {
    ivec2 size = ivec2(pc.frame.renderSize);
    return texelFetch(sampler2D(textures[pc.depthSlot], linearSampler), clamp(pixel, ivec2(0), size - 1), 0).r;
}

// Renderer/Particles.h softParticleFade: Effekseer's soft particle fade.
float softFade(ParticleBatchData b, float zp) {
    float zs = viewDistance(sceneDepth(ivec2(fragCoord())));
    float fade = 1.0;
    if (b.softDistance > 0.0) fade = min(fade, (zs - zp) / b.softDistance);
    if (b.softNear > 0.0) fade = min(fade, (zp - b.softNearOffset) / b.softNear);
    return clamp(fade, 0.0, 1.0);
}

// As mesh.frag's: a light's range window over inverse-square falloff.
float rangeFalloff(float distance, float range) {
    float ratio = distance / range;
    float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
    return window * window / (distance * distance + 1.0);
}

// How much of light l reaches the particle (PT1): one comparison, no filter, taken
// kShadowLift metres toward the light (Renderer/Particles.h particleShadowPoint). 1 when
// particle_shadows leaves this kind of light out or it casts none.
float particleShadow(LightData l, vec3 toLight, float distance) {
    uint wanted = l.type == 0u ? kPassShadowSun : kPassShadowLocal;
    if ((pc.flags & wanted) == 0u || l.shadowView == 0xFFFFFFFFu) return 1.0;
    vec3 p = inWorldPosition + toLight * kShadowLift;
    float s = lightShadowFiltered(pc.frame, l, p, toLight, toLight, max(distance - kShadowLift, 0.0), 0.0, 0.0, 1u);
    return mix(1.0, s, l.shadowStrength);
}

// One light's diffuse light on a particle: Lambert, shadowed as particle_shadows says.
vec3 particleLight(uint i, vec3 n) {
    LightData l = pc.frame.lights[i];
    vec3 toLight;
    float attenuation = 1.0;
    float distance = 0.0;
    if (l.type == 0u) {
        toLight = -l.direction;
    } else {
        vec3 offset = l.position - inWorldPosition;
        distance = length(offset);
        if (distance >= l.range) return vec3(0.0);
        toLight = offset / max(distance, 1e-4);
        attenuation = rangeFalloff(distance, l.range);
        if (l.type == 2u) attenuation *= smoothstep(l.cosOuter, l.cosInner, dot(-toLight, l.direction));
    }
    float nDotL = max(dot(n, toLight), 0.0);
    if (nDotL <= 0.0 || attenuation <= 0.0) return vec3(0.0);
    return l.color * (nDotL * attenuation * particleShadow(l, toLight, distance));
}

// Renderer/Particles.h particleMappedNormal: the map's red and green bend the normal along
// the tangent and binormal (normal x tangent); blue is rebuilt.
vec3 mappedNormal(vec3 n, vec3 tangent, vec2 rg) {
    vec3 t = tangent - n * dot(n, tangent);
    if (dot(t, t) <= 1e-12) return n;
    t = normalize(t);
    vec3 bn = cross(n, t);
    vec2 xy = rg * 2.0 - 1.0;
    float z = sqrt(max(1.0 - dot(xy, xy), 0.0));
    return normalize(t * xy.x + bn * xy.y + n * z);
}

// particle_lighting scene: every directional light, the point and spot lights of this
// pixel's cluster (every one without lists), and the sky and ground's ambient light.
vec3 sceneLight(vec3 n, float z) {
    FrameBuffer frame = pc.frame;
    vec3 light = vec3(0.0);
    for (uint i = 0u; i < frame.directionalCount; ++i) light += particleLight(i, n);
    uint list = clusterListStart(frame, fragCoord(), z);
    ClusterLists lists = ClusterLists(frame.clusters);
    uint listed = list != kNoCluster ? lists.words[list] : kClusterOverflow;
    if ((listed & kClusterOverflow) != 0u) {
        for (uint i = frame.directionalCount; i < frame.lightCount; ++i) light += particleLight(i, n);
    } else {
        for (uint k = 0u; k < listed; ++k)
            light += particleLight((lists.words[list + 1u + (k >> 2)] >> ((k & 3u) * 8u)) & 0xFFu, n);
    }
    return light + mix(frame.groundAmbient, frame.skyAmbient, n.y * 0.5 + 0.5);
}

void main() {
    ParticleBatchData b = pc.batches.batches[inBatch];
    bool clampUv = (b.flags & kClampUv) != 0u;
    // UV distortion moves where the colour, flipbook, normal and alpha textures are read.
    vec2 uvOffset = vec2(0.0);
    if ((b.flags & kUVDistortion) != 0u)
        uvOffset = uvDistortionOffset(b.uvDistortionTexture, inDistortionBlendUv.xy, b.uvDistortionIntensity);
    vec2 uv = inUv + uvOffset, nextUv = inNextUv + uvOffset;
    vec4 tex;
    if ((b.flags & (kFlipbookBlend | kFlipbookMotion)) == (kFlipbookBlend | kFlipbookMotion)) {
        tex = flipbookMotion(b, uv, nextUv, inParams.x, clampUv);
    } else {
        tex = sampleTexture(b.texture, uv, clampUv);
        if ((b.flags & kFlipbookBlend) != 0u) tex = mix(tex, sampleTexture(b.texture, nextUv, clampUv), inParams.x);
    }
    if ((b.flags & kAlphaTexture) != 0u) {
        vec4 a = sampleTexture(b.alphaTexture, inAlphaUv + uvOffset, clampUv);
        tex.a *= a.r * a.a;
    }
    float zp = -(pc.frame.view * vec4(inWorldPosition, 1.0)).z;
    vec4 color;
    if ((b.flags & kDistortion) != 0u) {
        // Effekseer's background distortion: the texture's red and green, -1..1, times the
        // vertex colour's (as authored, sRGB), move the look-up up to b.distortion metres
        // along the tangent and binormal, as they land on screen.
        if (!kReactive && pc.backgroundSlot == 0u) discard;
        vec2 scale = (tex.rg * 2.0 - 1.0) * linearToSrgb(inColor.rgb).rg * b.distortion;
        vec2 size = pc.frame.renderSize;
        vec2 uv = fragCoord() / size;
        vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        vec2 moved = ndc + (inClipTangent.xy / inClipTangent.w - ndc) * scale.x +
                     (inClipBinormal.xy / inClipBinormal.w - ndc) * scale.y;
        vec2 offset = vec2(moved.x - ndc.x, ndc.y - moved.y) * 0.5;   // uv runs down
        float length2 = dot(offset, offset);
        if (length2 > kMaxDistortionUv * kMaxDistortionUv) offset *= kMaxDistortionUv * inversesqrt(length2);
        vec2 displaced = uv + offset;
        // Nothing nearer than the particle moves (no foreground bleeding into the haze), and
        // nothing comes from off the image.
        if (any(lessThan(displaced, vec2(0.0))) || any(greaterThan(displaced, vec2(1.0))) ||
            (pc.depthSlot != 0u && viewDistance(sceneDepth(ivec2(displaced * size))) < zp))
            displaced = uv;
        vec3 background = kReactive ? vec3(0.0) : texture(sampler2D(textures[pc.backgroundSlot], linearSampler), displaced).rgb;
        color = vec4(background, tex.a * inColor.a * b.tint.a);
    } else {
        color = tex * inColor * b.tint;
        if ((b.flags & kBlendTexture) != 0u) color.rgb = blendTexture(b, color.rgb);
        color.rgb *= b.emissive;
    }

    if ((b.flags & kAlphaCutoff) != 0u) {
        float threshold = inParams.y;
        if (color.a <= max(threshold, 0.0)) discard;
        // Pixels just above the threshold take the edge color: burning, dissolving edges.
        if (color.a - threshold < b.edgeColor.a && (b.flags & kDistortion) == 0u) color.rgb = b.edgeColor.rgb;
    }
    if ((b.flags & (kLit | kDistortion)) == kLit) {
        // The side facing the camera is the lit side, whichever way the triangle winds
        // (billboards face the camera; a model's inside shows its back faces).
        vec3 n = normalize(inNormal);
        if (dot(n, pc.frame.cameraPosition - inWorldPosition) < 0.0) n = -n;
        if ((b.flags & kNormalMap) != 0u) {
            // The texture's u direction in the world, from how uv changes across the pixel.
            vec3 dp1 = dFdx(inWorldPosition), dp2 = dFdy(inWorldPosition);
            vec2 du1 = dFdx(inUv), du2 = dFdy(inUv);
            float det = du1.x * du2.y - du2.x * du1.y;
            vec3 tangent = abs(det) > 1e-12 ? (dp1 * du2.y - dp2 * du1.y) / det : vec3(0.0);
            n = mappedNormal(n, tangent, sampleTexture(b.normalTexture, uv, clampUv).rg);
        }
        if ((pc.flags & kPassSceneLighting) != 0u) {
            color.rgb *= sceneLight(n, zp);
        } else {
            // Simple lighting: the batch's sun; its shadow is the first directional light's.
            float shadow = 1.0;
            if (pc.frame.directionalCount > 0u) shadow = particleShadow(pc.frame.lights[0], -b.lightDirection, 0.0);
            color.rgb *= max(dot(n, -b.lightDirection), 0.0) * shadow * b.lightColor + b.ambient;
        }
    }
    // Falloff (PT2, model particles): Renderer/Particles.h particleFalloff, as Effekseer's
    // model shaders, after lighting: toward the camera's front, against the surface normal.
    if ((b.flags & kFalloff) != 0u) {
        vec3 toCamera = vec3(pc.frame.view[0][2], pc.frame.view[1][2], pc.frame.view[2][2]);
        float facing = clamp(dot(normalize(toCamera), normalize(inNormal)), 0.0, 1.0);
        vec4 f = mix(b.falloffEnd, b.falloffBegin, pow(facing, b.falloffPower));
        if (b.falloffMode == 0u) color.rgb += f.rgb;
        else if (b.falloffMode == 1u) color.rgb -= f.rgb;
        else color.rgb *= f.rgb;
        color.a *= f.a;
    }
    // Soft particles: fading alpha fades every blend mode, as each scales by alpha (see
    // below for multiply); opaque batches don't blend, so don't fade.
    if ((pc.flags & kPassSoft) != 0u && pc.depthSlot != 0u && b.blend != kBlendOpaque) color.a *= softFade(b, zp);
    // Multiply blends dst * src; fade toward white (no change) as alpha drops.
    if (b.blend == kBlendMultiply) color.rgb = mix(vec3(1.0), color.rgb, color.a);
    // Fog (A06) between the camera and the particle: what it shows becomes S + T L over the
    // fogged scene; light it adds or takes away only dims (T E, no second S); a multiply
    // fades toward white. Distortion shows the already fogged scene, so takes none.
    if (!kReactive && pc.frame.fogMode != kFogNone && pc.frame.debugView == 0u && (b.flags & kDistortion) == 0u) {
        vec4 fog = sceneFog(pc.frame, fragCoord(), inWorldPosition);
        if (b.blend == kBlendOpaque || b.blend == kBlendAlpha) color.rgb = fog.rgb + fog.a * color.rgb;
        else if (b.blend == kBlendMultiply) color.rgb = mix(vec3(1.0), color.rgb, fog.a);
        else color.rgb *= fog.a;
    }
    if (kReactive) {
        // Opaque particles have no motion vectors, so nothing of history is kept under them;
        // alpha blending replaces alpha of what's behind (distortion too: it changes what's
        // behind wherever it covers); adding and subtracting change it by up to the
        // brightest channel; multiplying by how far from white it is.
        float reactive = 1.0;
        if (b.blend == kBlendAlpha || (b.flags & kDistortion) != 0u) reactive = color.a;
        else if (b.blend == kBlendMultiply) reactive = 1.0 - min(color.r, min(color.g, color.b));
        else if (b.blend != kBlendOpaque) reactive = max(color.r, max(color.g, color.b)) * color.a;
        outColor = vec4(clamp(reactive, 0.0, 1.0));
        return;
    }
    outColor = color;
}
