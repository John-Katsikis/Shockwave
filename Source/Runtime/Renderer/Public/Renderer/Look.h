#pragma once
// The modern look (M2-M5, docs/GlobalIllumination.md, docs/Sky.md, docs/Shadows.md,
// docs/Shading.md): what the player's global_illumination, screen_gi, sky_quality,
// cloud_quality, soft_shadows and parallax settings ask for, the scene's bounce-light
// volume, and what the last frame drew.
//
// Each one off is exactly the frame without it: no pass, no image, no memory. One that's on
// but can't run this frame (no GiVolume in the scene, no surface prepass, a debug view)
// draws as off and says why in the graphics report.
#include <glm/glm.hpp>

#include <cstdint>

namespace shockwave {

// M2b: light bouncing between surfaces, from probes traced against a signed distance field
// of the GiVolume's geometry. Low traces fewer rays a probe and refreshes the field less
// often; the picture settles to the same light, more slowly and with more noise.
enum class GlobalIllumination : uint32_t { Off, Low, Medium, High };
const char* globalIlluminationName(GlobalIllumination quality);   // "off", "low", "medium", "high"
uint32_t globalIlluminationRays(GlobalIllumination quality);   // rays a probe a frame: 0, 32, 64, 128
uint32_t globalIlluminationFieldInterval(GlobalIllumination quality);   // frames between field rebuilds: 0, 16, 8, 2

// M2a: bounce light and occlusion from what's on screen, at half resolution, over the probes.
enum class ScreenGi : uint32_t { Off, Low, High };
const char* screenGiName(ScreenGi quality);   // "off", "low", "high"
uint32_t screenGiSteps(ScreenGi quality);   // steps along each ray: 0, 8, 16

// M3: the physical sky's lookup tables (Environment sky_mode atmosphere) and clouds over it.
enum class SkyQuality : uint32_t { Low, High };
const char* skyQualityName(SkyQuality quality);   // "low", "high"
enum class CloudQuality : uint32_t { Off, Low, Medium, High };
const char* cloudQualityName(CloudQuality quality);   // "off", "low", "medium", "high"
uint32_t cloudSteps(CloudQuality quality);   // ray-march steps: 0, 24, 48, 96

// M4: shadows that are sharp where an object touches the ground and soften with distance
// from it (percentage-closer soft shadows), sized by each light's source_size.
enum class SoftShadows : uint32_t { Off, On };
const char* softShadowsName(SoftShadows value);   // "off", "on"

// M5: height maps that make surfaces look deep (parallax occlusion mapping).
enum class Parallax : uint32_t { Off, Low, High };
const char* parallaxName(Parallax quality);   // "off", "low", "high"
uint32_t parallaxSteps(Parallax quality);   // 0, 8, 24

struct LookSettings {
    GlobalIllumination globalIllumination = GlobalIllumination::Medium;
    ScreenGi screenGi = ScreenGi::Off;
    SkyQuality sky = SkyQuality::High;
    CloudQuality clouds = CloudQuality::Medium;
    SoftShadows softShadows = SoftShadows::On;
    Parallax parallax = Parallax::High;
    // The polish pass (docs/ModernLook.md#polish): decals that also bend the surface's
    // normal and glow (decal_detail), local fog volumes (fog_volumes), triplanar terrain on
    // steep slopes (triplanar), and dropping the largest levels of textures only far-away
    // things use (texture_streaming). Each off is exactly the frame without it.
    bool decalDetail = true;
    bool fogVolumes = true;
    bool triplanar = true;
    bool textureStreaming = true;
    bool operator==(const LookSettings&) const = default;
};

// M2b: the scene's bounce-light volume (GiVolume), world space and axis aligned. Nothing
// outside it gets bounced light; inside, it replaces the environment's ambient light for
// surfaces without a lightmap. Kept until changed (Renderer::setGlobalIllumination).
struct GlobalIlluminationDesc {
    bool enabled = false;
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{10.0f};   // metres
    float probeSpacing = 1.5f;   // metres between probes, at least
    float voxelSize = 0.25f;   // metres a cell of the distance field, at least
    float intensity = 1.0f;   // multiplies the bounced light
    float skyIntensity = 1.0f;   // multiplies the sky's light reaching the probes
    float hysteresis = 0.97f;   // share of last frame's probe light kept: higher is smoother, slower
    bool operator==(const GlobalIlluminationDesc&) const = default;
};
inline constexpr uint32_t kMaxGiProbesPerAxis = 48;
inline constexpr uint32_t kMaxGiVoxelsPerAxis = 192;
inline constexpr uint64_t kMaxGiProbes = 32768;
inline constexpr uint64_t kMaxGiVoxels = 4u << 20;   // about 64 MiB of field and voxels
// The probe grid and field size a volume gets: spacing and voxel size grow when the volume
// would need more than the limits above.
struct GiGrid {
    glm::uvec3 probes{0};
    glm::vec3 probeSpacing{0.0f};
    glm::uvec3 voxels{0};
    float voxelSize = 0.0f;
};
GiGrid giGrid(const GlobalIlluminationDesc& desc);

// The last frame's (Renderer::lookStats). A reason is "" when the effect ran or was off.
struct LookStats {
    bool globalIllumination = false;
    const char* giReason = "";
    uint32_t giProbes = 0;
    uint32_t giRays = 0;   // a probe this frame
    glm::uvec3 giVoxels{0};
    uint64_t giBytes = 0;
    uint64_t giFieldBuilds = 0;   // since the volume last changed
    bool screenGi = false;
    const char* screenGiReason = "";
    uint64_t screenGiBytes = 0;
    bool atmosphere = false;   // the physical sky drew this frame
    const char* atmosphereReason = "";
    uint64_t atmosphereBytes = 0;
    bool clouds = false;
    const char* cloudReason = "";
    uint64_t cloudBytes = 0;
    bool softShadows = false;
    const char* softShadowReason = "";
    bool parallax = false;
};

}   // namespace shockwave
