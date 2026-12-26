#include <Renderer/Look.h>

#include <algorithm>
#include <cmath>

namespace shockwave {

const char* globalIlluminationName(GlobalIllumination quality) {
    switch (quality) {
    case GlobalIllumination::Off: return "off";
    case GlobalIllumination::Low: return "low";
    case GlobalIllumination::Medium: return "medium";
    case GlobalIllumination::High: return "high";
    }
    return "off";
}
uint32_t globalIlluminationRays(GlobalIllumination quality) {
    switch (quality) {
    case GlobalIllumination::Off: return 0;
    case GlobalIllumination::Low: return 32;
    case GlobalIllumination::Medium: return 64;
    case GlobalIllumination::High: return 128;
    }
    return 0;
}
uint32_t globalIlluminationFieldInterval(GlobalIllumination quality) {
    switch (quality) {
    case GlobalIllumination::Off: return 0;
    case GlobalIllumination::Low: return 16;
    case GlobalIllumination::Medium: return 8;
    case GlobalIllumination::High: return 2;
    }
    return 0;
}

const char* screenGiName(ScreenGi quality) {
    switch (quality) {
    case ScreenGi::Off: return "off";
    case ScreenGi::Low: return "low";
    case ScreenGi::High: return "high";
    }
    return "off";
}
uint32_t screenGiSteps(ScreenGi quality) {
    switch (quality) {
    case ScreenGi::Off: return 0;
    case ScreenGi::Low: return 8;
    case ScreenGi::High: return 16;
    }
    return 0;
}

const char* skyQualityName(SkyQuality quality) { return quality == SkyQuality::High ? "high" : "low"; }

const char* cloudQualityName(CloudQuality quality) {
    switch (quality) {
    case CloudQuality::Off: return "off";
    case CloudQuality::Low: return "low";
    case CloudQuality::Medium: return "medium";
    case CloudQuality::High: return "high";
    }
    return "off";
}
uint32_t cloudSteps(CloudQuality quality) {
    switch (quality) {
    case CloudQuality::Off: return 0;
    case CloudQuality::Low: return 24;
    case CloudQuality::Medium: return 48;
    case CloudQuality::High: return 96;
    }
    return 0;
}

const char* softShadowsName(SoftShadows value) { return value == SoftShadows::On ? "on" : "off"; }

const char* parallaxName(Parallax quality) {
    switch (quality) {
    case Parallax::Off: return "off";
    case Parallax::Low: return "low";
    case Parallax::High: return "high";
    }
    return "off";
}
uint32_t parallaxSteps(Parallax quality) {
    switch (quality) {
    case Parallax::Off: return 0;
    case Parallax::Low: return 8;
    case Parallax::High: return 24;
    }
    return 0;
}

GiGrid giGrid(const GlobalIlluminationDesc& desc) {
    GiGrid grid;
    const glm::vec3 size = glm::max(desc.halfExtents * 2.0f, glm::vec3(0.1f));
    if (!std::isfinite(size.x + size.y + size.z)) return grid;
    // Probes sit on the volume's corners and evenly between: at least two an axis, at most
    // kMaxGiProbesPerAxis, no closer than the spacing asked for.
    const float spacing = std::max(std::isfinite(desc.probeSpacing) ? desc.probeSpacing : 1.5f, 0.1f);
    for (int a = 0; a < 3; ++a) {
        const float wanted = std::ceil(size[a] / spacing) + 1.0f;
        grid.probes[a] = static_cast<uint32_t>(std::clamp(wanted, 2.0f, float(kMaxGiProbesPerAxis)));
        grid.probeSpacing[a] = size[a] / float(grid.probes[a] - 1);
    }
    // At most kMaxGiProbes in all: wider spacing everywhere until they fit.
    for (float scale = 1.1f; uint64_t(grid.probes.x) * grid.probes.y * grid.probes.z > kMaxGiProbes; scale *= 1.1f)
        for (int a = 0; a < 3; ++a) {
            const float wanted = std::ceil(size[a] / (spacing * scale)) + 1.0f;
            grid.probes[a] = static_cast<uint32_t>(std::clamp(wanted, 2.0f, float(kMaxGiProbesPerAxis)));
            grid.probeSpacing[a] = size[a] / float(grid.probes[a] - 1);
        }
    // The field: cubic cells, as small as asked unless an axis would pass the limit.
    float voxel = std::max(std::isfinite(desc.voxelSize) ? desc.voxelSize : 0.25f, 0.02f);
    const float longest = std::max(size.x, std::max(size.y, size.z));
    voxel = std::max(voxel, longest / float(kMaxGiVoxelsPerAxis));
    for (;;) {
        for (int a = 0; a < 3; ++a)
            grid.voxels[a] =
                static_cast<uint32_t>(std::clamp(std::ceil(size[a] / voxel), 4.0f, float(kMaxGiVoxelsPerAxis)));
        if (uint64_t(grid.voxels.x) * grid.voxels.y * grid.voxels.z <= kMaxGiVoxels) break;
        voxel *= 1.05f;
    }
    grid.voxelSize = voxel;
    return grid;
}

}   // namespace shockwave
