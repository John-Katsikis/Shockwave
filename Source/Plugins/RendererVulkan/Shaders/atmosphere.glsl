// The physical sky (M3, RendererSky.cpp, docs/Sky.md), after Hillaire, "A Scalable and
// Production Ready Sky and Atmosphere Rendering Technique" (EGSR 2020): air (Rayleigh), dust
// and moisture (Mie) and ozone around a planet the size of Earth, in megametres. Three small
// tables hold it: transmittance (how much sunlight gets through to a height), multiple
// scattering (light that bounced more than once, cheaply) and the sky view (the sky's colour
// in every direction from the camera, with the sun straight ahead), so drawing the sky
// is one lookup. Shared by sky_atmosphere.comp, sky_clouds.comp, sky.frag and
// environment_sky.comp.
//
// The including shader declares textures[] (binding 0) and linearSampler (binding 1).

const float kAtmospherePi = 3.14159265;
const float kGroundRadius = 6.360;   // Mm
const float kAtmosphereRadius = 6.460;
const vec3 kRayleighScattering = vec3(5.802, 13.558, 33.1);   // per Mm
const float kMieScattering = 3.996;
const float kMieAbsorption = 4.4;
const vec3 kOzoneAbsorption = vec3(0.650, 1.881, 0.085);

// density scales the air, haze the dust and moisture (1: Earth on a clear day).
void atmosphereAt(vec3 pos, float density, float haze, out vec3 rayleigh, out float mie, out vec3 extinction) {
    float altitude = (length(pos) - kGroundRadius) * 1000.0;   // km
    float rayleighDensity = exp(-altitude / 8.0) * density;
    float mieDensity = exp(-altitude / 1.2) * haze;
    rayleigh = kRayleighScattering * rayleighDensity;
    mie = kMieScattering * mieDensity;
    float ozone = max(0.0, 1.0 - abs(altitude - 25.0) / 15.0) * density;
    extinction = rayleigh + vec3(mie + kMieAbsorption * mieDensity) + kOzoneAbsorption * ozone;
}

// Distance along a ray from inside a sphere to its surface; -1 when it misses (from outside).
float sphereExit(vec3 origin, vec3 dir, float radius) {
    float b = dot(origin, dir);
    float c = dot(origin, origin) - radius * radius;
    if (c > 0.0 && b > 0.0) return -1.0;
    float disc = b * b - c;
    if (disc < 0.0) return -1.0;
    if (disc > b * b) return -b + sqrt(disc);   // inside
    return -b - sqrt(disc);   // outside: the near hit
}

float rayleighPhase(float cosTheta) { return 3.0 * (1.0 + cosTheta * cosTheta) / (16.0 * kAtmospherePi); }
float miePhase(float cosTheta) {
    const float g = 0.8;
    float scale = 3.0 / (8.0 * kAtmospherePi);
    float num = (1.0 - g * g) * (1.0 + cosTheta * cosTheta);
    float denom = (2.0 + g * g) * pow(1.0 + g * g - 2.0 * g * cosTheta, 1.5);
    return scale * num / denom;
}

// The transmittance table: v height, u the sun's zenith cosine.
vec3 atmosphereTransmittance(uint table, vec3 pos, vec3 sunDir) {
    float height = length(pos);
    vec3 up = pos / height;
    vec2 uv = vec2(clamp(0.5 + 0.5 * dot(sunDir, up), 0.0, 1.0),
                   clamp((height - kGroundRadius) / (kAtmosphereRadius - kGroundRadius), 0.0, 1.0));
    return textureLod(sampler2D(textures[table], linearSampler), uv, 0.0).rgb;
}
vec3 atmosphereMultiScatter(uint table, vec3 pos, vec3 sunDir) {
    float height = length(pos);
    vec3 up = pos / height;
    vec2 uv = vec2(clamp(0.5 + 0.5 * dot(sunDir, up), 0.0, 1.0),
                   clamp((height - kGroundRadius) / (kAtmosphereRadius - kGroundRadius), 0.0, 1.0));
    return textureLod(sampler2D(textures[table], linearSampler), uv, 0.0).rgb;
}

// The camera's place: on the planet's surface, its altitude (metres) above it.
vec3 atmosphereViewPos(float altitude) { return vec3(0.0, kGroundRadius + max(altitude, 0.0) * 1e-6 + 0.0002, 0.0); }

// The sky view table's texel for a world direction; per unit of sun illuminance.
vec3 atmosphereSky(uint table, vec3 viewPos, vec3 rayDir, vec3 sunDir) {
    float height = length(viewPos);
    vec3 up = viewPos / height;
    float horizon = acos(clamp(sqrt(max(height * height - kGroundRadius * kGroundRadius, 0.0)) / height, -1.0, 1.0));
    float altitudeAngle = horizon - acos(clamp(dot(rayDir, up), -1.0, 1.0));
    float azimuth;
    vec3 flatDir = rayDir - up * dot(rayDir, up);
    if (dot(flatDir, flatDir) < 1e-8) {
        azimuth = 0.0;   // straight up or down: every azimuth is the same
    } else {
        vec3 right = cross(sunDir, up);
        if (dot(right, right) < 1e-8) right = vec3(1.0, 0.0, 0.0);
        right = normalize(right);
        vec3 forward = cross(up, right);
        vec3 projected = normalize(flatDir);
        azimuth = atan(dot(projected, right), dot(projected, forward)) + kAtmospherePi;
    }
    float v = 0.5 + 0.5 * sign(altitudeAngle) * sqrt(abs(altitudeAngle) * 2.0 / kAtmospherePi);
    return textureLod(sampler2D(textures[table], linearSampler), vec2(azimuth / (2.0 * kAtmospherePi), v), 0.0).rgb;
}

// The cloud panorama (sky_clouds.comp): u the world azimuth, v the sine of the elevation,
// square-rooted so the horizon gets more texels. rgb light, a transmittance.
vec2 cloudPanoramaUv(vec3 dir) {
    float u = atan(dir.x, -dir.z) / (2.0 * kAtmospherePi) + 0.5;
    return vec2(u, sqrt(clamp(dir.y, 0.0, 1.0)));
}
vec3 cloudPanoramaDir(vec2 uv) {
    float s = uv.y * uv.y;
    float c = sqrt(max(1.0 - s * s, 0.0));
    float a = (uv.x - 0.5) * 2.0 * kAtmospherePi;
    return vec3(sin(a) * c, s, -cos(a) * c);
}
