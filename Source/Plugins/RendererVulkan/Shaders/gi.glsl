// Global illumination's probes (M2b, RendererGlobalIllumination.cpp, docs/GlobalIllumination.md):
// how a surface reads the bounced light around it. Shared by mesh.glsl (every surface) and
// gi_trace.comp (each ray's hit, for light that bounces more than once).
//
// The probes stand on a grid through the GiVolume. Each keeps, in two atlases of small
// octahedral tiles, the light arriving from every direction (irradiance / pi, cosine
// weighted, 6 x 6 texels inside a one-texel border) and how far it can see in every
// direction (mean and mean square distance, 14 x 14). A point blends its eight surrounding
// probes trilinearly, each weighted down when it's behind the surface or can't see the point
// (Chebyshev's inequality on the distances), so light doesn't leak through walls.
//
// The including shader declares textures[] (binding 0) and linearSampler (binding 1), and
// includes frame.glsl first.

const uint kGiIrradianceTexels = 6u;   // inside a tile's border
const uint kGiDepthTexels = 14u;

// A probe's offset from its grid point (xyz, metres) and whether it's used (w 1); probes
// inside geometry are moved out of it, or switched off when they can't be.
layout(buffer_reference, scalar) readonly buffer GiProbeOffsets {
    vec4 offsets[];
};

// Octahedral mapping of a unit direction to [-1, 1]^2 and back.
vec2 giOctEncode(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 p = n.xz;
    if (n.y < 0.0) p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    return p;
}
vec3 giOctDecode(vec2 p) {
    vec3 n = vec3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

uvec3 giProbeCoord(FrameBuffer frame, uint index) {
    uvec3 counts = frame.giProbes;
    return uvec3(index % counts.x, (index / counts.x) % counts.y, index / (counts.x * counts.y));
}
uint giProbeIndex(FrameBuffer frame, uvec3 coord) {
    uvec3 counts = frame.giProbes;
    return coord.x + counts.x * (coord.y + counts.y * coord.z);
}

// A probe's tile in an atlas of tiles kGi*Texels + 2 wide, giTilesX to a row: the texel
// coordinate (in pixels, floating) where direction d lands.
vec2 giAtlasTexel(FrameBuffer frame, uint probe, vec3 d, uint inner) {
    uint tilesX = frame.giTilesX;
    uvec2 tile = uvec2(probe % tilesX, probe / tilesX);
    float size = float(inner + 2u);
    return vec2(tile) * size + 1.0 + (giOctEncode(d) * 0.5 + 0.5) * float(inner);
}

// The bounced light reaching a surface at p with normal n, seen from direction v (toward
// the camera), as irradiance / pi. weight: how much of it is the volume's (fading to 0 a
// probe spacing from its faces); the caller blends what's left with the environment's.
vec3 giIrradiance(FrameBuffer frame, vec3 p, vec3 n, vec3 v, out float weight) {
    weight = 0.0;
    uvec3 counts = frame.giProbes;
    vec3 origin = frame.giOrigin, spacing = frame.giSpacing;
    vec3 extent = spacing * vec3(counts - 1u);
    vec3 inside = min(p - origin, origin + extent - p) / spacing;
    float fade = clamp(min(inside.x, min(inside.y, inside.z)) + 1.0, 0.0, 1.0);
    if (fade <= 0.0) return vec3(0.0);
    float minSpacing = min(spacing.x, min(spacing.y, spacing.z));
    // Look a little off the surface, toward the camera, so a surface doesn't read probes
    // that its own field cell hides.
    vec3 biased = p + n * (frame.giNormalBias * minSpacing) + v * (frame.giViewBias * minSpacing);
    vec3 rel = clamp((biased - origin) / spacing, vec3(0.0), vec3(counts - 1u));
    uvec3 base = min(uvec3(floor(rel)), counts - 2u);
    vec3 alpha = clamp(rel - vec3(base), 0.0, 1.0);
    GiProbeOffsets offsets = GiProbeOffsets(frame.giOffsets);
    uint irradianceSlot = frame.giIrradiance, depthSlot = frame.giDepth;
    vec2 irradianceSize = vec2(textureSize(sampler2D(textures[irradianceSlot], linearSampler), 0));
    vec2 depthSize = vec2(textureSize(sampler2D(textures[depthSlot], linearSampler), 0));
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (uint i = 0u; i < 8u; ++i) {
        uvec3 corner = uvec3(i & 1u, (i >> 1u) & 1u, (i >> 2u) & 1u);
        uint index = giProbeIndex(frame, base + corner);
        vec4 offset = offsets.offsets[index];
        if (offset.w <= 0.0) continue;
        vec3 probe = origin + vec3(base + corner) * spacing + offset.xyz;
        vec3 toPoint = biased - probe;
        float distance = max(length(toPoint), 1e-4);
        vec3 direction = toPoint / distance;
        vec3 trilinear = mix(1.0 - alpha, alpha, vec3(corner));
        // Behind the surface: a smooth backface weight, never quite zero.
        float facing = (dot(-direction, n) + 1.0) * 0.5;
        float w = facing * facing + 0.2;
        // Can the probe see the point? Variance shadow test on its distances that way.
        vec2 dUv = giAtlasTexel(frame, index, direction, kGiDepthTexels) / depthSize;
        vec2 moments = textureLod(sampler2D(textures[depthSlot], linearSampler), dUv, 0.0).rg;
        float mean = moments.x;
        float variance = abs(moments.y - mean * mean);
        if (distance > mean) {
            float d = distance - mean;
            float chebyshev = variance / (variance + d * d);
            w *= max(chebyshev * chebyshev * chebyshev, 0.0);
        }
        w = max(w, 1e-6);
        const float crush = 0.2;
        if (w < crush) w *= w * w / (crush * crush);
        w *= trilinear.x * trilinear.y * trilinear.z;
        vec2 iUv = giAtlasTexel(frame, index, n, kGiIrradianceTexels) / irradianceSize;
        sum += textureLod(sampler2D(textures[irradianceSlot], linearSampler), iUv, 0.0).rgb * w;
        total += w;
    }
    if (total <= 1e-8) return vec3(0.0);
    weight = fade;
    return sum / total * frame.giIntensity;
}
