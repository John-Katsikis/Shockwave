#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linearSampler;
layout(set = 0, binding = 3) uniform textureCube environmentCube;

#include "frame.glsl"
#include "fog.glsl"
#include "atmosphere.glsl"

// Must match SkyPushConstants in RendererEnvironment.cpp.
layout(push_constant, scalar) uniform PushConstants {
    mat4 inverseViewProjection;
    FrameBuffer frame;
    vec4 background;   // w 1: no environment map, the clear colour instead (fog still applies)
} pc;

layout(location = 0) in vec4 vDirection;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 direction = normalize(vDirection.xyz / vDirection.w);
    FrameBuffer frame = pc.frame;
    vec3 sky;
    if (frame.skyMode != 0u) {
        // M3: the physical sky from its view table, the sun's disc, then the clouds.
        uint viewTable = frame.skyView, transmittanceTable = frame.skyTransmittance, clouds = frame.cloudTexture;
        float altitude = frame.cameraAltitude, radius = frame.sunAngularRadius;
        vec3 sun = frame.sunDirection, illuminance = frame.sunIlluminance;
        vec3 viewPos = atmosphereViewPos(altitude);
        sky = atmosphereSky(viewTable, viewPos, direction, sun) * illuminance;
        float cosAngle = dot(direction, sun);
        float edge = cos(radius);
        if (cosAngle > edge - 0.0005 && direction.y > -0.01) {
            // Limb darkening: dimmer toward the disc's edge.
            float r = clamp(acos(clamp(cosAngle, -1.0, 1.0)) / radius, 0.0, 1.0);
            float limb = pow(max(1.0 - r * r, 0.0), 0.25);
            float disc = smoothstep(edge - 0.0005, edge + 0.0005, cosAngle);
            vec3 transmitted = atmosphereTransmittance(transmittanceTable, viewPos, sun);
            sky += illuminance * transmitted * 20.0 * limb * disc;
        }
        if (clouds != 0u && direction.y > 0.0) {
            vec4 cloud = textureLod(sampler2D(textures[clouds], linearSampler), cloudPanoramaUv(direction), 0.0);
            sky = sky * cloud.a + cloud.rgb;
        }
    } else {
        sky = pc.background.w > 0.5 ? pc.background.rgb
                                    : textureLod(samplerCube(environmentCube, linearSampler), direction, 0.0).rgb;
    }
    // Fog (A06): the sky counts as fogSkyDistance away. The fog view shows transmittance.
    if (frame.fogMode != kFogNone && (frame.debugView == 0u || frame.debugView == 12u)) {
        vec4 fog = skyFog(frame, gl_FragCoord.xy, direction);
        sky = frame.debugView == 12u ? vec3(fog.a) : fog.rgb + fog.a * sky;
    } else if (frame.debugView == 12u) {
        sky = vec3(1.0);
    }
    outColor = vec4(sky, 1.0);
}
