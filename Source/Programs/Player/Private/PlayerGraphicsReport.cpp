// --graphics-report: what the GPU supports, each graphics setting as asked for and as it
// actually runs (and why they differ), and GPU memory by category. Taken after a few
// frames, so effects that size themselves on the first frame are counted.

#include "Player.h"

#include <Assets/AssetFolder.h>
#include <Effects/Effects.h>
#include <Engine/GraphicsBudget.h>
#include <Engine/Foliage.h>
#include <Engine/Terrain.h>

#include <Renderer/Renderer.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace player {

namespace {

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') {
            out += "\\n";
            continue;
        }
        out += c;
    }
    return out + "\"";
}

double mib(uint64_t bytes) { return double(bytes) / (1024.0 * 1024.0); }

// Motion vectors and TAA (G09, G10) in the last frame.
std::string temporalJson(const shockwave::TemporalStats& t) {
    char text[320];
    std::snprintf(
        text, sizeof(text),
        "{\"motion\": %s, \"taa\": %s, \"reset\": \"%s\", \"resets\": %u, \"history_draws\": %u, "
        "\"new_draws\": %u, \"jitter\": [%.4f, %.4f]}",
        t.motion ? "true" : "false", t.taa ? "true" : "false", shockwave::historyResetName(t.reset), t.resets,
        t.historyDraws, t.newDraws, t.jitter.x, t.jitter.y);
    return text;
}

// Clustered local lighting (G11) in the last frame; the GPU's counts are a frame or two late.
std::string clustersJson(const shockwave::ClusterStats& c) {
    char text[512];
    std::snprintf(
        text, sizeof(text),
        "{\"requested\": \"%s\", \"clustered\": %s, \"reason\": \"%s\", \"tile_size\": %u, "
        "\"grid\": [%u, %u, %u], \"cluster_far\": %g, \"local_lights\": %u, \"directional_lights\": %u, "
        "\"list_bytes\": %llu, \"max_candidates\": %u, \"average_candidates\": %.3f, \"overflow_clusters\": %u}",
        shockwave::lightCullingName(c.requested), c.clustered ? "true" : "false", c.reason, c.grid.tileSize,
        c.grid.tilesX, c.grid.tilesY, c.grid.slices, double(c.farPlane), c.localLights, c.directionalLights,
        static_cast<unsigned long long>(c.listBytes), c.maxCandidates, double(c.averageCandidates), c.overflowClusters);
    return text;
}

// Particles (A04) in the last frame.
std::string particlesJson(const shockwave::ParticleSettings& s, const shockwave::ParticleStats& p) {
    char text[896];
    std::snprintf(
        text, sizeof(text),
        "{\"soft_particles\": %s, \"distortion\": %s, \"lighting\": \"%s\", \"draws\": %u, \"vertices\": %u, "
        "\"soft_draws\": %u, \"distortion_draws\": %u, \"skipped_distortion\": %u, \"scene_lit_draws\": %u, "
        "\"depth_pass\": %s, \"motion_vectors\": %s, \"motion_draws\": %u, \"shadows\": \"%s\", "
        "\"shadowed_draws\": %u, \"normal_mapped_draws\": %u, \"detail\": \"%s\", \"uv_distortion_draws\": %u, "
        "\"blend_texture_draws\": %u, \"falloff_draws\": %u, \"quality\": \"%s\", \"gpu_sprites\": %s, "
        "\"sprites\": %u, \"resolution\": \"%s\", \"half_draws\": %u}",
        s.softParticles ? "true" : "false", s.distortion ? "true" : "false",
        shockwave::particleLightingName(s.lighting), p.draws, p.vertices, p.softDraws, p.distortionDraws,
        p.skippedDistortion, p.sceneLitDraws, p.depthPass ? "true" : "false", s.flipbookMotion ? "true" : "false",
        p.motionDraws, shockwave::particleShadowsName(s.shadows), p.shadowedDraws, p.normalMappedDraws,
        shockwave::particleDetailName(s.detail), p.uvDistortionDraws, p.blendTextureDraws, p.falloffDraws,
        shockwave::particleQualityName(s.quality), s.gpuSprites ? "true" : "false", p.sprites,
        shockwave::particleResolutionName(s.resolution), p.halfDraws);
    return text;
}

// Particle effects' budget and culling (PT6) in the last frame: the pool, what was refused
// and stopped since the start, and what culling skipped.
std::string effectsJson(const shockwave::EffectsStats& e) {
    char text[384];
    std::snprintf(
        text, sizeof(text),
        "{\"playing\": %u, \"particles\": %u, \"max_particles\": %u, \"refused\": %llu, "
        "\"stopped_for_budget\": %llu, \"culled\": %u, \"culled_far\": %u, \"sorted_particles\": %u}",
        e.playing, e.particles, e.maxParticles, static_cast<unsigned long long>(e.refused),
        static_cast<unsigned long long>(e.stoppedForBudget), e.culled, e.culledFar, e.sortedParticles);
    return text;
}

// Colour grading, exposure and fog (A05, A06) in the last frame; metering is a frame or two late.
std::string postProcessJson(const shockwave::PostProcessSettings& s, const shockwave::PostProcessStats& p) {
    char text[768];
    std::snprintf(
        text, sizeof(text),
        "{\"color_grading\": %s, \"auto_exposure\": %s, \"white_balance\": %s, \"luts\": %u, "
        "\"luts_approximated\": %s, \"exposure\": %.4f, \"auto_share\": %.4f, \"metered_valid\": %s, "
        "\"metered_target\": %.4f, \"clamped_fraction\": %.4f, \"exposure_resets\": %u, "
        "\"fog_requested\": \"%s\", \"fog_quality\": \"%s\", \"fog_reason\": \"%s\", "
        "\"froxels\": [%u, %u, %u], \"froxel_tile\": %u, \"fog_bytes\": %llu, \"exposure_bytes\": %llu, "
        "\"fog_volumes\": %u, \"fog_volume_reason\": \"%s\"}",
        s.colorGrading ? "true" : "false", s.autoExposure ? "true" : "false", p.whiteBalance ? "true" : "false", p.luts,
        p.lutsApproximated ? "true" : "false", double(p.exposure), double(p.autoExposure),
        p.meteredValid ? "true" : "false", double(p.meteredTarget), double(p.clampedFraction), p.exposureResets,
        shockwave::fogQualityName(p.fogRequested), shockwave::fogQualityName(p.fogQuality), p.fogReason,
        p.froxels.tilesX, p.froxels.tilesY, p.froxels.slices, p.froxels.tileSize,
        static_cast<unsigned long long>(p.fogBytes), static_cast<unsigned long long>(p.exposureBytes), p.fogVolumes,
        p.fogVolumeReason);
    return text;
}

// Character and specialized shading (A07-A09) in the last frame.
std::string shadingJson(const shockwave::ShadingSettings& s, const shockwave::ShadingStats& p) {
    char text[768];
    std::snprintf(
        text, sizeof(text),
        "{\"clearcoat\": %s, \"transmission_quality\": \"%s\", \"skin_quality\": \"%s\", \"hair_quality\": \"%s\", "
        "\"water_quality\": \"%s\", "
        "\"coat_draws\": %u, \"transmission_draws\": %u, \"simplified_glass_draws\": %u, \"skin_draws\": %u, "
        "\"hair_draws\": %u, \"anisotropic_hair\": %s, \"water_draws\": %u, \"simplified_water_draws\": %u, "
        "\"transmission_pass\": %s, \"skin_pass\": %s, "
        "\"transmission_bytes\": %llu, \"skin_bytes\": %llu}",
        s.clearcoat ? "true" : "false", shockwave::transmissionQualityName(s.transmission),
        shockwave::skinQualityName(s.skin), shockwave::hairQualityName(s.hair), shockwave::waterQualityName(s.water),
        p.coatDraws, p.transmissionDraws, p.simplifiedGlassDraws, p.skinDraws, p.hairDraws,
        p.anisotropicHair ? "true" : "false", p.waterDraws, p.simplifiedWaterDraws,
        p.transmissionPass ? "true" : "false", p.skinPass ? "true" : "false",
        static_cast<unsigned long long>(p.transmissionBytes), static_cast<unsigned long long>(p.skinBytes));
    return text;
}

// Batching and occlusion culling (G12) in the last frame.
std::string drawingJson(const shockwave::DrawSettings& s, const shockwave::DrawStats& d) {
    std::string reason;
    for (const char* c = d.occlusionReason; c && *c; ++c) reason += *c == '"' ? '\'' : *c;
    char text[768];
    std::snprintf(
        text, sizeof(text),
        "{\"instancing\": %s, \"occlusion_culling\": \"%s\", \"objects\": %u, \"calls\": %u, "
        "\"instanced\": %u, \"occlusion_active\": %s, \"occlusion_reason\": \"%s\", "
        "\"multi_draw_indirect\": %s, \"tested\": %u, \"occluded\": %u, \"hzb_bytes\": %llu, ",
        s.instancing ? "true" : "false", shockwave::occlusionCullingName(s.occlusion), d.objects, d.calls, d.instanced,
        d.occlusionActive ? "true" : "false", reason.c_str(), d.multiDrawIndirect ? "true" : "false", d.tested,
        d.occluded, static_cast<unsigned long long>(d.hzbBytes));
    std::ostringstream json;
    json << text << "\"pipeline_cache\": {\"file\": " << quoted(d.pipelineCacheFile)
         << ", \"loaded_bytes\": " << d.pipelineCacheBytes << ", \"state\": " << quoted(d.pipelineCacheState) << "}}";
    return json.str();
}

}   // namespace

std::string graphicsInfoJson(const shockwave::GraphicsSettings& settings, const fs::path& userFile) {
    const auto preset = shockwave::matchingGraphicsPreset(settings);
    std::ostringstream json;
    json << "{\n  \"user_file\": " << quoted(userFile.string())
         << ",\n  \"preset\": " << quoted(preset ? shockwave::graphicsPresetName(*preset) : "custom")
         << ",\n  \"settings\": {";
    const auto& info = shockwave::graphicsSettingInfo();
    for (size_t i = 0; i < info.size(); ++i)
        json << (i ? ", " : "") << quoted(info[i].key) << ": " << quoted(info[i].get(settings));
    json << "},\n  \"descriptors\": [";
    for (size_t i = 0; i < info.size(); ++i) {
        const auto& d = info[i];
        json << (i ? ",\n" : "\n") << "    {\"key\": " << quoted(d.key) << ", \"label\": " << quoted(d.label)
             << ", \"category\": " << quoted(d.category) << ", \"values\": " << quoted(d.values)
             << ", \"applies\": " << quoted(shockwave::graphicsApplyName(d.apply))
             << ", \"preset\": " << (d.preset ? "true" : "false") << ", \"tooltip\": " << quoted(d.tooltip) << "}";
    }
    json << "\n  ]\n}\n";
    return json.str();
}

void Player::graphicsReport() {
    const shockwave::Renderer& renderer = engine().renderer();
    const shockwave::RendererCapabilities caps = renderer.capabilities();
    auto settings = renderer.effectiveSettings();
    // Settings the memory budget turned down: requested is the player's choice, not the step.
    const shockwave::Graphics& graphics = engine().graphics();
    for (const shockwave::EffectiveSetting& drop : graphics.budgetDrops()) {
        auto row = std::find_if(settings.begin(), settings.end(), [&](const auto& r) { return r.name == drop.name; });
        if (row == settings.end()) {
            settings.push_back(drop);
            continue;
        }
        row->requested = drop.requested;
        row->reason = row->reason.empty() ? drop.reason : drop.reason + "; " + row->reason;
    }
    const shockwave::RendererMemoryReport memory = renderer.memoryReport();
    const shockwave::TextureResidencyStats residency = renderer.textureResidency();

    std::printf("renderer: %s\n", caps.backend.c_str());
    if (!caps.device.empty())
        std::printf("device: %s\ndriver: %s\napi: %s\n", caps.device.c_str(), caps.driver.c_str(), caps.api.c_str());
    std::printf("\ncapabilities:\n");
    for (const auto& f : caps.features)
        std::printf(
            "  %-34s %s%s%s\n", f.name.c_str(), f.supported ? "yes" : "no", f.detail.empty() ? "" : "  ",
            f.detail.c_str());
    std::printf("\nlimits:\n");
    for (const auto& l : caps.limits)
        std::printf("  %-34s %llu\n", l.name.c_str(), static_cast<unsigned long long>(l.value));
    std::printf("\nsettings (requested -> effective):\n");
    for (const auto& s : settings) {
        std::printf(
            "  %-16s %s -> %s%s%s\n", s.name.c_str(), s.requested.c_str(), s.effective.c_str(),
            s.reason.empty() ? "" : "  (", s.reason.empty() ? "" : (s.reason + ")").c_str());
        if (!s.detail.empty()) std::printf("  %-16s   %s\n", "", s.detail.c_str());
    }
    std::printf("\ngpu memory:\n");
    for (size_t i = 0; i < memory.gpu.size(); ++i) {
        const auto& usage = memory.gpu[i];
        if (!usage.allocations) continue;
        std::printf(
            "  %-20s %9.2f MiB  %u allocation%s\n", shockwave::gpuMemoryCategoryName(shockwave::GpuMemoryCategory(i)),
            mib(usage.bytes), usage.allocations, usage.allocations == 1 ? "" : "s");
    }
    std::printf("  %-20s %9.2f MiB\n", "total", mib(memory.gpuBytes()));
    std::printf("  %-20s %9.2f MiB\n", "pipeline cache", mib(memory.pipelineCacheBytes));
    const uint64_t pipelines = renderer.pipelinesCreated();
    // Since the first frame, less what warm-up built as frames began: what a draw had to wait for.
    const uint64_t whileDrawing = m_pipelinesBeforeFrames < 0 ? 0
                                                              : pipelines - uint64_t(m_pipelinesBeforeFrames) -
                                                                    (renderer.warmedPipelines() - m_warmedBeforeFrames);
    std::printf(
        "\npipelines: %llu built, %llu of them by warm-up while loading (%s), %llu while drawing\n",
        static_cast<unsigned long long>(pipelines), static_cast<unsigned long long>(renderer.warmedPipelines()),
        renderer.pipelineWarmup() ? "on" : "off", static_cast<unsigned long long>(whileDrawing));
    if (memory.deviceBudget)
        std::printf(
            "  %-20s %9.2f of %.2f MiB (the driver's count, device-local heaps)\n", "device usage",
            mib(memory.deviceUsage), mib(memory.deviceBudget));
    std::printf("  %-20s %9.2f MiB (CPU copies for swapping the renderer)\n", "cpu copies", mib(memory.cpuCopyBytes));
    std::printf(
        "\ntexture quality: %u of %u material textures reduced, %u pending; %.2f MiB on the GPU (%.2f MiB at "
        "ultra)\n",
        residency.reduced, residency.textures, residency.pending, mib(residency.residentBytes),
        mib(residency.fullBytes));
    std::printf(
        "texture streaming: %s; %u textures hold fewer levels for their distance\n",
        renderer.textureStreaming() ? "on" : "off", residency.streamed);

    // Terrains (W1a): how many, the chunks they submit, and what levels of detail saved.
    uint32_t terrains = 0, terrainChunks = 0;
    m_world.each<const shockwave::Terrain>([&](shockwave::Entity, const shockwave::Terrain& t) {
        const auto asset = t.visible ? engine().assets().terrain(t.asset) : nullptr;
        if (!asset) return;
        ++terrains;
        terrainChunks += static_cast<uint32_t>(asset->chunks.size());
    });
    const shockwave::LodStats lod = renderer.lodStats();
    const shockwave::ShadingStats shadingStats = renderer.shadingStats();
    if (terrains)
        std::printf(
            "\nterrain: %u terrain%s, %u chunks submitted; %u draws used a simpler level; %u painted draws sampled %u "
            "layers (terrain_quality %s)\n",
            terrains, terrains == 1 ? "" : "s", terrainChunks, lod.reducedDraws, shadingStats.terrainDraws,
            shadingStats.terrainLayers, shockwave::terrainQualityName(renderer.shadingSettings().terrain));

    // Foliage (W2a): what the last frame chose and submitted.
    const shockwave::FoliageStats& foliage = shockwave::lastFoliageStats();
    const shockwave::FoliageSettings foliageSettings = renderer.foliageSettings();
    if (foliage.foliages)
        std::printf(
            "\nfoliage: %u foliage%s, %u of %u instances drawn from %u of %u cells in range, %u calls, %.3f ms to "
            "submit (foliage_density %g, foliage_distance %g)\n",
            foliage.foliages, foliage.foliages == 1 ? "" : "s", foliage.instancesDrawn, foliage.instances,
            foliage.cellsDrawn, foliage.cells, foliage.calls, foliage.submitMs, double(foliageSettings.density),
            double(foliageSettings.distance));

    if (m_tool.benchmarkJson.empty()) return;
    std::ostringstream json;
    json << "{\n  \"renderer\": " << quoted(caps.backend) << ",\n  \"device\": " << quoted(caps.device)
         << ",\n  \"driver\": " << quoted(caps.driver) << ",\n  \"api\": " << quoted(caps.api)
         << ",\n  \"capabilities\": [";
    for (size_t i = 0; i < caps.features.size(); ++i) {
        const auto& f = caps.features[i];
        json << (i ? ",\n" : "\n") << "    {\"name\": " << quoted(f.name)
             << ", \"supported\": " << (f.supported ? "true" : "false") << ", \"detail\": " << quoted(f.detail) << "}";
    }
    json << "\n  ],\n  \"limits\": {";
    for (size_t i = 0; i < caps.limits.size(); ++i)
        json << (i ? ", " : "") << quoted(caps.limits[i].name) << ": " << caps.limits[i].value;
    json << "},\n  \"settings\": [";
    for (size_t i = 0; i < settings.size(); ++i) {
        const auto& s = settings[i];
        json << (i ? ",\n" : "\n") << "    {\"name\": " << quoted(s.name) << ", \"requested\": " << quoted(s.requested)
             << ", \"effective\": " << quoted(s.effective) << ", \"reason\": " << quoted(s.reason)
             << ", \"detail\": " << quoted(s.detail) << "}";
    }
    json << "\n  ],\n  \"memory\": {\n    \"categories\": {";
    for (size_t i = 0; i < memory.gpu.size(); ++i)
        json << (i ? ", " : "") << quoted(shockwave::gpuMemoryCategoryName(shockwave::GpuMemoryCategory(i)))
             << ": {\"bytes\": " << memory.gpu[i].bytes << ", \"allocations\": " << memory.gpu[i].allocations << "}";
    json << "},\n    \"gpu_bytes\": " << memory.gpuBytes()
         << ",\n    \"pipeline_cache_bytes\": " << memory.pipelineCacheBytes
         << ",\n    \"device_usage_bytes\": " << memory.deviceUsage
         << ",\n    \"device_budget_bytes\": " << memory.deviceBudget
         << ",\n    \"cpu_copy_bytes\": " << memory.cpuCopyBytes
         << "\n  },\n  \"texture_residency\": {\"material_textures\": " << residency.textures
         << ", \"reduced\": " << residency.reduced << ", \"pending\": " << residency.pending
         << ", \"resident_bytes\": " << residency.residentBytes << ", \"full_bytes\": " << residency.fullBytes
         << ", \"retained_cpu_bytes\": " << residency.retainedBytes
         << ", \"streaming\": " << (renderer.textureStreaming() ? "true" : "false")
         << ", \"streamed\": " << residency.streamed << "},\n  \"temporal\": " << temporalJson(renderer.temporalStats())
         << ",\n  \"clusters\": " << clustersJson(renderer.clusterStats())
         << ",\n  \"particles\": " << particlesJson(renderer.particleSettings(), renderer.particleStats())
         << ",\n  \"effects\": " << effectsJson(m_effects->stats())
         << ",\n  \"postprocess\": " << postProcessJson(renderer.postProcessSettings(), renderer.postProcessStats())
         << ",\n  \"shading\": " << shadingJson(renderer.shadingSettings(), renderer.shadingStats())
         << ",\n  \"pipelines\": {\"created\": " << pipelines << ", \"warmed\": " << renderer.warmedPipelines()
         << ", \"warmup\": " << (renderer.pipelineWarmup() ? "true" : "false")
         << ", \"while_drawing\": " << whileDrawing << "}"
         << ",\n  \"drawing\": " << drawingJson(renderer.drawSettings(), renderer.drawStats())
         << ",\n  \"memory_budget\": {\"budget_mb\": " << graphics.current().memoryBudgetMb
         << ", \"budgeted_bytes\": " << shockwave::budgetedMemoryBytes(memory)
         << ", \"turned_down\": " << graphics.budgetDrops().size()
         << ", \"over_budget\": " << (graphics.overBudget() ? "true" : "false") << "}"
         << ",\n  \"terrain\": {\"terrains\": " << terrains << ", \"chunks\": " << terrainChunks
         << ", \"lod_reduced_draws\": " << lod.reducedDraws << ", \"triangles\": " << lod.triangles
         << ", \"full_triangles\": " << lod.fullTriangles << ", \"painted_draws\": " << shadingStats.terrainDraws
         << ", \"layers_sampled\": " << shadingStats.terrainLayers
         << ", \"low_quality_draws\": " << shadingStats.terrainLowDraws
         << ", \"triplanar_layers\": " << shadingStats.terrainTriplanarLayers
         << ", \"terrain_quality\": " << quoted(shockwave::terrainQualityName(renderer.shadingSettings().terrain))
         << "}" << ",\n  \"foliage\": {\"foliages\": " << foliage.foliages << ", \"cells\": " << foliage.cells
         << ", \"cells_drawn\": " << foliage.cellsDrawn << ", \"instances\": " << foliage.instances
         << ", \"instances_drawn\": " << foliage.instancesDrawn << ", \"calls\": " << foliage.calls
         << ", \"submit_ms\": " << foliage.submitMs << ", \"density\": " << foliageSettings.density
         << ", \"distance\": " << foliageSettings.distance << "}"
         << ",\n  \"material_graphs\": {\"enabled\": " << (renderer.shadingSettings().materialGraphs ? "true" : "false")
         << ", \"shaders\": " << renderer.surfaceShaderCount() << ", \"draws\": " << shadingStats.graphDraws
         << ", \"compiled\": " << (m_assets ? m_assets->graphStats().compiled : 0)
         << ", \"from_cache\": " << (m_assets ? m_assets->graphStats().fromCache : 0)
         << ", \"load_ms\": " << (m_assets ? m_assets->graphStats().milliseconds : 0.0)
         << ", \"errors\": " << (m_assets ? m_assets->graphStats().errors.size() : 0) << "}"
         << ",\n  \"unkeyed_draws\": " << renderer.unkeyedDraws() << ",\n  \"draws\": " << renderer.drawCount()
         << ",\n  \"frame_graph\": " << quoted(renderer.frameGraph()) << "\n}\n";
    std::ofstream out(m_tool.benchmarkJson, std::ios::trunc);
    out << json.str();
    out.close();
    if (!out) {
        std::fprintf(stderr, "Player: can't write %s\n", m_tool.benchmarkJson.string().c_str());
        m_exitCode = 1;
        return;
    }
    std::printf("Wrote %s\n", m_tool.benchmarkJson.string().c_str());
}

}   // namespace player
