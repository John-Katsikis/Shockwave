// Shadow map look-ups, shared by mesh.glsl (every surface) and particle.frag (lit
// particles, PT1). The including shader declares textures[] (binding 0) and
// linearSampler (binding 1), and includes frame.glsl first.

// Per-pixel noise, to rotate the filter disk so few samples look smooth rather than banded.
float interleavedGradientNoise(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// One bilinear depth comparison, as a comparison sampler makes it (lit where the point's
// depth is at least the map's: reverse-Z, GREATER_OR_EQUAL), done by hand. These shaders
// read colour from textures[] too, and a comparison sampler on that array makes MoltenVK
// declare the whole of it depth-only, so every colour read there came back grey on Apple
// GPUs. The four texels are fetched clamped to the atlas, as the old clamp-to-edge sampler
// did (a repeating sampler would wrap onto the far side of the atlas).
float shadowCompare(uint atlas, vec2 uv, vec2 atlasSize, float depth) {
    vec2 st = uv * atlasSize - 0.5;
    vec2 f = fract(st);
    ivec2 i0 = ivec2(floor(st));
    ivec2 last = ivec2(atlasSize) - 1;
    ivec2 a = clamp(i0, ivec2(0), last), b = clamp(i0 + 1, ivec2(0), last);
    vec4 mapDepth = vec4(texelFetch(sampler2D(textures[atlas], linearSampler), a, 0).r,
                         texelFetch(sampler2D(textures[atlas], linearSampler), ivec2(b.x, a.y), 0).r,
                         texelFetch(sampler2D(textures[atlas], linearSampler), ivec2(a.x, b.y), 0).r,
                         texelFetch(sampler2D(textures[atlas], linearSampler), b, 0).r);
    vec4 lit = step(mapDepth, vec4(depth));
    return mix(mix(lit.x, lit.y, f.x), mix(lit.z, lit.w, f.x), f.y);
}

// How much of a light reaches this point through one shadow map: 1 lit .. 0 shadowed.
// Many depth comparisons spread over a rotated disk (each one bilinear), for soft edges.
// taps: how many comparisons (meshes use frame.shadowTaps; particles one).
float filterShadow(
    FrameBuffer frame, uint atlas, uint viewIndex, vec3 worldPos, vec3 n, vec3 toLight, float lightDistance,
    float radius, float bias, uint taps) {
    ShadowView s = ShadowViews(frame.shadowViews).views[viewIndex];
    float texel = s.texelSize * (s.perspective != 0u ? lightDistance : 1.0);
    // Normal offset: look the point up a little off the surface, more at grazing angles,
    // so a surface doesn't shadow itself (acne).
    float nDotL = clamp(dot(n, toLight), 0.0, 1.0);
    vec3 p = worldPos + n * (texel * bias * (1.5 - nDotL)) + toLight * (texel * bias * 0.5);
    vec4 clip = s.viewProjection * vec4(p, 1.0);
    if (clip.w <= 0.0) return 1.0;
    vec3 ndc = clip.xyz / clip.w;
    if (any(greaterThan(abs(ndc.xy), vec2(1.0))) || ndc.z <= 0.0 || ndc.z > 1.0) return 1.0;

    vec2 atlasSize = vec2(textureSize(sampler2D(textures[atlas], linearSampler), 0));
    vec2 atlasTexel = 1.0 / atlasSize;
    vec2 center = s.rect.xy + (ndc.xy * 0.5 + 0.5) * s.rect.zw;
    vec2 lo = s.rect.xy + atlasTexel * 0.5, hi = s.rect.xy + s.rect.zw - atlasTexel * 0.5;
    float angle = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;
    float lit = 0.0;
    for (uint i = 0u; i < taps; ++i) {
        // Vogel (golden angle) disk: evenly spread for any number of samples.
        float r = sqrt((float(i) + 0.5) / float(taps)) * radius;
        float theta = float(i) * 2.39996323 + angle;
        vec2 uv = clamp(center + vec2(cos(theta), sin(theta)) * r * atlasTexel, lo, hi);
        lit += shadowCompare(atlas, uv, atlasSize, ndc.z);
    }
    return lit / float(taps);
}

// The sun's cascade for a point: the first whose slice of the view reaches past it.
uint sunCascade(FrameBuffer frame, vec3 worldPos, out float depth) {
    depth = dot(worldPos - frame.cameraPosition, frame.cameraForward);
    uint cascade = 0u;
    while (cascade + 1u < frame.cascadeCount && depth > frame.cascadeEnds[cascade]) cascade++;
    return cascade;
}

// How much of a light gets through to this point. The sun picks its cascade by distance
// along the view and blends into the next near the end of each (and out at the shadow
// distance), so changes in sharpness don't show as lines. Spot lights have one map; point
// lights six, one per cube face (+X, -X, +Y, -Y, +Z, -Z).
// radius, bias and taps go to filterShadow; meshes pass the light's own and
// frame.shadowTaps (lightShadow below).
float lightShadowFiltered(
    FrameBuffer frame, LightData l, vec3 worldPos, vec3 n, vec3 toLight, float distance, float radius, float bias,
    uint taps) {
    uint atlas = frame.localAtlas;
    uint first = l.shadowView, second = 0xFFFFFFFFu;
    float blend = 1.0, fade = 1.0;
    if (l.type == 0u) {
        float depth;
        uint cascade = sunCascade(frame, worldPos, depth);
        if (depth >= frame.shadowDistance) return 1.0;
        atlas = frame.cascadeAtlas;
        first = l.shadowView + cascade;
        float start = cascade == 0u ? 0.0 : frame.cascadeEnds[cascade - 1u];
        float end = frame.cascadeEnds[cascade];
        blend = clamp((end - depth) / max((end - start) * 0.15, 1e-3), 0.0, 1.0);
        if (cascade + 1u < frame.cascadeCount) {
            if (blend < 1.0) second = first + 1u;
        } else {
            fade = blend;
            blend = 1.0;
        }
    } else if (l.type == 1u) {
        vec3 v = worldPos - l.position;
        vec3 a = abs(v);
        first += a.x >= a.y && a.x >= a.z ? (v.x > 0.0 ? 0u : 1u) : a.y >= a.z ? (v.y > 0.0 ? 2u : 3u) : (v.z > 0.0 ? 4u : 5u);
    }
    // One filter call site (looped), which keeps the shader small.
    float result = 1.0;
    for (uint k = 0u; k < 2u; ++k) {
        uint view = k == 0u ? first : second;
        if (view == 0xFFFFFFFFu) break;
        float s = filterShadow(frame, atlas, view, worldPos, n, toLight, distance, radius, bias, taps);
        result = k == 0u ? s : mix(s, result, blend);
    }
    return mix(1.0, result, fade);
}

// As meshes are shadowed: the light's softness and bias, frame.shadowTaps comparisons.
float lightShadow(FrameBuffer frame, LightData l, vec3 worldPos, vec3 n, vec3 toLight, float distance) {
    uint taps = max(frame.shadowTaps, 1u);  // Outside the call: see FrameBuffer in frame.glsl.
    return lightShadowFiltered(frame, l, worldPos, n, toLight, distance, l.shadowSoftness, l.shadowBias, taps);
}
