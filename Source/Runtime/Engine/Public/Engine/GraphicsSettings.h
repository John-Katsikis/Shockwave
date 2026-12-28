#pragma once

#include <Engine/Subsystem.h>
#include <Renderer/Clusters.h>
#include <Renderer/Culling.h>
#include <Renderer/Decals.h>
#include <Renderer/Look.h>
#include <Renderer/Particles.h>
#include <Renderer/PostProcess.h>
#include <Renderer/RenderTypes.h>
#include <Renderer/ScreenEffects.h>
#include <Renderer/Shading.h>

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace shockwave {
class Engine;
struct Project;

// Player preferences, independent of scene lighting, materials and the renderer backend.
// Every field is described once in graphicsSettingInfo(): files, schema, command line,
// editor and game menus all read that table.
struct GraphicsSettings {
    float renderScale = 1;
    ShadowQuality shadows = ShadowQuality::High;
    float lodErrorPixels = 1;
    bool vsync = true;
    double frameLimit = 0;
    bool lowLatency = false;
    AntiAliasing antiAliasing = AntiAliasing::None;
    BloomQuality bloomQuality = BloomQuality::High;
    float bloomScale = 1;   // the player's multiplier on the scene's authored bloom intensity
    TextureQuality textureQuality = TextureQuality::Ultra;   // material textures' largest resident level
    uint32_t anisotropy = 16;   // 1, 2, 4, 8 or 16: caps every sampler's anisotropic filtering
    MaterialQuality materialQuality = MaterialQuality::High;   // low: materials skip their detail layer (A02)
    // Off by default, like anti-aliasing: the presets turn it on (G04).
    AmbientOcclusion ambientOcclusion = AmbientOcclusion::Off;
    // Baked lightmaps and probe volumes (G05, G06); off draws the environment instead.
    bool bakedLighting = true;
    // Local reflection probes (G07); off reflects the global environment everywhere.
    bool reflectionProbes = true;
    // Projected decals (G08): how many a frame draws, nearest first; off draws none.
    DecalQuality decals = DecalQuality::High;
    // Clustered local lighting (G11): how pixels find their point and spot lights. The same
    // picture every way; brute force is the reference.
    LightCulling lightCulling = LightCulling::Auto;
    // Particles (A04): soft edges against the scene, heat-haze distortion, lighting by
    // every light in the scene or by the sun and ambient alone, and flipbooks blended along
    // their motion vectors instead of cross-faded. Low turns all four down.
    bool softParticles = true;
    bool particleDistortion = true;
    ParticleLighting particleLighting = ParticleLighting::Scene;
    bool particleMotionVectors = true;
    // Shadows on lit particles (PT1): off, the sun's cascades, or every shadowed light.
    ParticleShadows particleShadows = ParticleShadows::All;
    // Effekseer's advanced texture features (PT2): UV distortion, blend textures and
    // falloff with full; basic draws without them.
    ParticleDetail particleDetail = ParticleDetail::Full;
    // How readily particle effects are skipped by priority and distance (PT6).
    ParticleQuality particleQuality = ParticleQuality::High;
    // Plain sprites built on the GPU from one record each (PT7); off builds every quad on the CPU.
    bool particleGpuSprites = true;
    // Effects marked low_res drawn into half-size targets and blended in (PT7b); full in every preset.
    ParticleResolution particleResolution = ParticleResolution::Full;
    // Colour and fog (A05, A06): white balance and LUTs from postprocess profiles, their
    // auto exposure, and how fog is drawn. Grading and auto exposure are the scene's look,
    // so presets leave them alone; fog quality follows the preset.
    bool colorGrading = true;
    bool autoExposure = true;
    FogQuality fogQuality = FogQuality::Medium;
    // Character and specialized shading (A07-A09, docs/Shading.md): coats, glass, skin and
    // hair. Each off or low draws its documented stand-in, with no pass or memory for it.
    bool clearcoat = true;
    TransmissionQuality transmissionQuality = TransmissionQuality::Medium;
    SkinQuality skinQuality = SkinQuality::High;
    HairQuality hairQuality = HairQuality::High;
    // Painted terrain (W1b): high blends every layer at a pixel; low only its two heaviest,
    // without their normal maps.
    TerrainQuality terrainQuality = TerrainQuality::High;
    // Water (W3): high refracts, adds foam and mixes two ripple samples; low none of those.
    WaterQuality waterQuality = WaterQuality::High;
    // Material graphs (W4): off draws graph materials as their plain standard material, with
    // no graph pipelines built.
    bool materialGraphs = true;
    // Foliage (W2a): the share of instances drawn (0 draws none and makes no draw calls) and
    // a scale on every type's distance.
    float foliageDensity = 1;   // 0..1
    float foliageDistance = 1;   // 0.5..1.5
    // Screen effects (V1-V4): small shadows where things touch, reflections of what's on
    // screen, motion blur and the scene's depth of field. Off by default except depth of
    // field, which is the scene's look like colour grading; each off has no pass or memory.
    ContactShadows contactShadows = ContactShadows::Off;
    ScreenReflections reflectionsQuality = ScreenReflections::Off;
    float motionBlur = 0;   // 0..1
    bool depthOfField = true;
    // M1: the lens effects scenes ask for (vignette, film grain, chromatic aberration). The
    // scene's look, like depth of field, so on in every preset; off draws them at 0, at no cost.
    bool lensEffects = true;
    // The modern look (M2-M5, Renderer/Look.h): bounced light from probes and from the
    // screen, the physical sky's tables and clouds, contact-hardening soft shadows and
    // parallax. Each off has no pass or memory.
    GlobalIllumination globalIllumination = GlobalIllumination::Medium;
    ScreenGi screenGi = ScreenGi::Off;
    SkyQuality skyQuality = SkyQuality::High;
    CloudQuality cloudQuality = CloudQuality::Medium;
    SoftShadows softShadows = SoftShadows::On;
    Parallax parallax = Parallax::High;
    // The polish pass (Renderer/Look.h): normal and emissive decals, local fog volumes,
    // triplanar terrain and distance-based texture streaming. Each off has no cost.
    bool decalDetail = true;
    bool fogVolumes = true;
    bool triplanar = true;
    bool textureStreaming = true;
    // Drawing (G12, docs/Drawing.md): copies of a mesh in one call, and skipping what the
    // depth prepass proves hidden. The same picture either way: only the cost differs.
    bool instancing = true;
    OcclusionCulling occlusionCulling = OcclusionCulling::On;
    // The memory budget for optional effects, in MiB (G13, docs/GraphicsBudget.md). Over it,
    // effects are turned down in a fixed order until they fit. 0: no budget.
    uint32_t memoryBudgetMb = 0;
    bool operator==(const GraphicsSettings&) const = default;
};
enum class GraphicsPreset { Low, Medium, High, Ultra };
const char* graphicsPresetName(GraphicsPreset preset);   // "low", ...
// Presets set the quality keys (GraphicsSettingInfo::preset) and keep the rest: pacing
// choices and personal ones like bloom_scale.
GraphicsSettings graphicsPreset(GraphicsPreset preset, GraphicsSettings base = {});
// The preset whose quality keys these settings match, or none: "Custom".
std::optional<GraphicsPreset> matchingGraphicsPreset(const GraphicsSettings& settings);

// How a change reaches the screen (docs/Graphics/01-SettingsAndTextures.md 1.2).
enum class GraphicsApply {
    Uniform,   // the next frame's constants
    Pipeline,   // pipelines are ready; switches at a frame boundary
    Targets,   // new images are made, then the old ones freed once their frames finish
    Restart,   // only takes effect after a restart (none today)
};
const char* graphicsApplyName(GraphicsApply apply);   // "uniform", ...

// One setting, as files, the schema, menus and tools all see it.
struct GraphicsSettingInfo {
    const char* key;   // as spelled in .swgraphics and on the command line
    const char* label;   // for menus: "Anti-aliasing"
    const char* category;   // "Quality", "Display"
    const char* tooltip;
    const char* values;   // for the schema: "0.25..2", "none, fxaa"
    std::vector<const char*> choices;   // enum and true/false values in menu order; empty for numbers
    GraphicsApply apply;
    bool preset;   // presets set it
    std::string (*get)(const GraphicsSettings&);
    // Parses and range-checks one value; leaves settings unchanged and says why on failure.
    bool (*set)(GraphicsSettings&, const std::string& value, std::string& error);
};
const std::vector<GraphicsSettingInfo>& graphicsSettingInfo();
const GraphicsSettingInfo* findGraphicsSetting(const std::string& key);
// "key=value" or key and value: for --graphics-set and the editor.
bool setGraphicsSetting(
    GraphicsSettings& settings, const std::string& key, const std::string& value, std::string& error);
bool validateGraphicsSettings(const GraphicsSettings& settings, std::string& error);
// Missing fields inherit out's values. Failed reads leave out unchanged.
bool loadGraphicsSettings(const std::filesystem::path& file, GraphicsSettings& out, std::string& error);
bool saveGraphicsSettings(const std::filesystem::path& file, const GraphicsSettings& settings, std::string& error);
std::string graphicsSettingsText(const GraphicsSettings& settings);
std::string graphicsSettingsSchema();
// Manifest defaults overlaid by optional Config/Graphics.swgraphics. No user state.
bool projectGraphicsSettings(const Project& project, GraphicsSettings& out, std::string& error);

// game.graphics(): main-thread API, including UI callbacks. apply() validates the whole
// request, then queues it for the next frame boundary. Never changes GPU resources while
// recording a frame. No file access or allocations occur in an unchanged frame.
// Without an Engine (tests/tools), the same validation and state API works in memory.
class Graphics final : public Subsystem {
public:
    explicit Graphics(Engine* engine = nullptr) : m_engine(engine) {}
    GraphicsSettings current() const;   // applied values, read from the engine (also sees editor edits)
    GraphicsSettings requested() const;   // newest queued values, otherwise current()
    bool apply(const GraphicsSettings& settings, std::string& error);
    // Defaults + user file are configured by the host, never by a game module.
    bool configure(const GraphicsSettings& defaults, std::filesystem::path userFile, std::string& error);
    const GraphicsSettings& defaults() const { return m_defaults; }
    const std::filesystem::path& file() const { return m_file; }
    // Save an explicit validated selection. Saving does not change rendering; callers
    // can save first, then apply, so a failed write leaves the live settings untouched.
    bool save(const GraphicsSettings& settings, std::string& error) const;

    // How the last apply() went: pending until the frame boundary (and while the renderer
    // is still making new images), then applied, or applied with a fallback the renderer
    // explains in Renderer::effectiveSettings.
    enum class State { Applied, Pending, AppliedWithFallback };
    struct Status {
        uint64_t generation = 0;   // counts apply() calls that passed validation
        State state = State::Applied;
        std::vector<EffectiveSetting> fallbacks;   // settings running differently, and why
    };
    Status status() const;

    // The memory budget (graphics_memory_budget_mb, docs/GraphicsBudget.md): what optional
    // effects took when last measured, the settings it turned down (as in status()), and
    // whether they're still over with everything optional at its lowest.
    uint64_t budgetedBytes() const { return m_budgetedBytes; }
    const std::vector<EffectiveSetting>& budgetDrops() const { return m_drops; }
    bool overBudget() const { return m_overBudget; }

private:
    friend class Engine;
    struct Project;
    void commit();
    void afterFrame();   // the memory budget: measure, and turn one effect down if over
    void push(const GraphicsSettings& settings, const GraphicsSettings& previous);
    GraphicsSettings running() const;   // what the renderer runs, budget steps included
    Engine* m_engine;
    GraphicsSettings m_defaults, m_headless;
    std::optional<GraphicsSettings> m_pending;
    std::filesystem::path m_file;
    uint64_t m_generation = 0;
    GraphicsSettings m_wanted;   // the last settings applied, before the memory budget
    std::vector<EffectiveSetting> m_drops;
    bool m_overBudget = false;
    int m_budgetWait = 0;
    uint64_t m_budgetedBytes = 0;
    std::pair<int, int> m_budgetExtent{0, 0};
};
}   // namespace shockwave
