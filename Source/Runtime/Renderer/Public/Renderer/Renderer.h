#pragma once

#include <Renderer/GpuSelection.h>
#include <Renderer/Look.h>
#include <Renderer/Mesh.h>
#include <Renderer/Particles.h>
#include <Renderer/PostProcess.h>
#include <Renderer/Decals.h>
#include <Renderer/ReflectionProbes.h>
#include <Renderer/RenderTypes.h>
#include <Renderer/Culling.h>
#include <Renderer/ScreenEffects.h>
#include <Renderer/Shading.h>
#include <Renderer/Clusters.h>
#include <Renderer/Temporal.h>
#include <Renderer/TextureData.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace shockwave {

class JobSystem;
class Window;

struct RendererOptions {
    std::string backend = "vulkan";   // a renderer plugin: "vulkan", "null"; see availableBackends()
    bool vsync = true;
    // Keep a CPU copy of every mesh and texture so the backend can be swapped or reloaded
    // while running. The editor turns this on; it costs memory equal to the asset data.
    bool swappable = false;
    // Where compiled pipelines are kept between runs, so the next start compiles fewer
    // (docs/Drawing.md). Empty: none, every start compiles them all.
    std::string pipelineCacheFolder;
};

// Public face of the renderer. The drawing itself is done by a backend plugin (Vulkan by
// default; see RenderBackend.h), so games never include Vulkan headers, a Metal or
// headless renderer can stand in, and the editor can swap or reload the backend while
// it runs without anyone re-creating their meshes and textures.
//
// Threading: createMesh, createTexture, updateTexture and drawMesh may be called from
// any thread, including job system workers. Draws go into per-thread lists, so
// recording them doesn't contend. setClearColor and setCamera belong to the thread running
// Application::onRender, and setCamera must come before that frame's drawMesh calls.
//
// Swapping: switchBackend and reloadBackend tear the backend down and start the new one
// between frames, then replay every setting and resource. Handles stay valid. It needs
// RendererOptions::swappable, which keeps a CPU copy of each mesh and texture.
class Renderer {
public:
    // Throws std::runtime_error when the backend can't be loaded or started.
    Renderer(Window& window, JobSystem& jobs, const RendererOptions& options);
    ~Renderer();

    using ShadowStats = shockwave::ShadowStats;
    using PassTiming = shockwave::PassTiming;
    static constexpr uint32_t kMaxLights = shockwave::kMaxLights;

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Resources live until the renderer shuts down.
    MeshHandle createMesh(std::span<const Vertex> vertices, std::span<const uint32_t> indices);
    // With its second UV set, when it has one (setMeshUv1).
    MeshHandle createMesh(const MeshData& mesh);
    // A mesh that bends with a skeleton: one VertexSkin per vertex. Draw it with
    // drawSkinnedMesh to pose it; drawMesh shows it as modelled (its bind pose).
    MeshHandle createSkinnedMesh(
        std::span<const Vertex> vertices, std::span<const uint32_t> indices, std::span<const VertexSkin> skin);
    // Main thread, between frames, after users have dropped these handles. The slot is
    // recycled at once; the GPU memory is freed once the frames still in flight are done
    // with it, without waiting (pendingFrees). Used by model reload and level unloading.
    void destroyMesh(MeshHandle mesh);
    void destroyTexture(TextureHandle texture);
    // Destroyed meshes, textures and other GPU objects whose memory is waiting for a frame
    // still in flight (S04, docs/AssetResidency.md). Main thread.
    size_t pendingFrees() const;
    // Waits for the GPU and frees them now: shutdown, tests. Main thread, between frames.
    void flushFrees();
    // RGBA8 pixels, rows top to bottom. Mipmaps are generated on the GPU. Every texture
    // lives in one bindless table, so any draw can use any texture at no extra cost.
    // usage: Material lets texture_quality drop its largest levels (setTextureQuality); the
    // renderer then keeps a CPU copy to rebuild it from when the setting changes.
    TextureHandle createTexture(
        uint32_t width, uint32_t height, std::span<const uint8_t> rgba, bool srgb = true,
        TextureUsage usage = TextureUsage::Fixed);
    // Replaces a texture's pixels (and size, if it changed) for hot reload. Everything
    // using the handle shows the new image from the next frame, at the texture's current
    // quality. Any thread. usage, when given, replaces the one it was made with.
    void updateTexture(
        TextureHandle texture, uint32_t width, uint32_t height, std::span<const uint8_t> rgba, bool srgb = true,
        std::optional<TextureUsage> usage = {});
    // An ImTextureID for showing a texture in the GUI (an asset browser thumbnail, say);
    // 0 when the GUI is off. Main thread. Valid for the current frame: ask every frame,
    // since a reload hands out a new one.
    uint64_t guiTexture(TextureHandle texture);

    // ---- Optimised assets (docs/Optimisation.md) ----
    // Simpler levels of detail for a mesh (MeshData::lods and lodIndices), right after
    // createMesh. Each draw then uses the simplest level that looks the same at its
    // distance (setLodSettings). Same threads as createMesh.
    void setMeshLods(MeshHandle mesh, std::span<const MeshLod> lods, std::span<const uint32_t> lodIndices);
    // A texture in a format the backend supports (supportsTextureFormat), mipmaps
    // included: BC7 from a .ktx2 file, say. Same threads as createTexture.
    TextureHandle createTexture(const TextureData& texture, TextureUsage usage = TextureUsage::Fixed);
    void updateTexture(TextureHandle texture, const TextureData& data, std::optional<TextureUsage> usage = {});
    bool supportsTextureFormat(TextureFormat format) const;
    // ---- Material bindings (G02) ----
    // A second UV set for a mesh (MeshData::uv1), one per vertex, right after createMesh
    // or createSkinnedMesh. Same threads as createMesh.
    void setMeshUv1(MeshHandle mesh, std::span<const glm::vec2> uv1);
    // Lightmap UVs for a baked receiver's mesh (MeshData::lightmapUv, G05), one per vertex,
    // right after createMesh. Same threads as createMesh.
    void setMeshLightmapUv(MeshHandle mesh, std::span<const glm::vec2> uv);
    // The sampler for desc, made the first time it's asked for and the same handle after
    // that. Any thread; resolve them when loading a material, not per draw. Past
    // kMaxSamplers distinct descs it logs once and returns the default.
    SamplerHandle sampler(const SamplerDesc& desc);
    SamplerDesc samplerDesc(SamplerHandle sampler) const;
    // ---- Material graphs (W4, docs/MaterialGraph.md) ----
    // A material graph's compiled fragment shader (Assets/ShaderCompiler.h), for
    // MaterialGraphShading::shader. Its pipelines are built here, so a level pays for them
    // while it loads. Main thread, between frames. Throws past kMaxSurfaceShaders.
    SurfaceShaderHandle createSurfaceShader(std::span<const uint32_t> spirv);
    // Main thread, between frames, after materials have dropped it; its pipelines are freed
    // once no frame in flight uses them.
    void destroySurfaceShader(SurfaceShaderHandle shader);
    size_t surfaceShaderCount() const;   // alive now
    // The most anisotropic filtering any texture gets, 1 (off), 2, 4, 8 or 16; the device's
    // limit caps it too. Samplers are remade at the frame boundary and the old ones freed
    // once no frame uses them. Main thread.
    void setAnisotropy(uint32_t anisotropy);
    uint32_t anisotropy() const;
    // Whether draws use their materials' detail layers (MaterialLayers). From the next
    // frame's draws on. Main thread.
    void setMaterialQuality(MaterialQuality quality);
    MaterialQuality materialQuality() const;
    // Whether draws use the baked lighting they're given (DrawMaterial::indirect, G05 and
    // G06). Off draws everything with the environment's light, as if nothing were baked.
    // From the next frame's draws on. Main thread.
    void setBakedLighting(bool enabled);
    bool bakedLighting() const;

    // ---- Projected decals (G08, Renderer/Decals.h) ----
    // This frame's decals, added to any already given; same thread as setCamera, cleared
    // after each frame. Invalid ones (no size, opacity outside 0..1) are skipped, and past
    // kMaxSubmittedDecals the rest are dropped.
    void drawDecals(std::span<const DecalDesc> decals);
    // The decals_quality setting: the most decals a frame draws (decalBudget). Off has no
    // decal pass, buffers or prepass for them; changing it frees or makes them at a frame
    // boundary without waiting for the GPU.
    void setDecalQuality(DecalQuality quality);
    DecalQuality decalQuality() const;
    DecalStats decalStats() const;   // the last frame's
    // The light_culling setting (G11, Renderer/Clusters.h): how each pixel finds its point
    // and spot lights. Brute force has no cluster pass or buffers; the image is the same.
    void setLightCulling(LightCulling culling);
    LightCulling lightCulling() const;
    ClusterStats clusterStats() const;   // the last frame's

    // ---- Local reflection probes (G07, Renderer/ReflectionProbes.h) ----
    // Whether the backend can make TextureShape::Cube textures (createTexture refuses them
    // otherwise).
    bool supportsTextureShape(TextureShape shape) const;
    // The scene's probes, kept until changed (at most kMaxReflectionProbes; the rest are
    // dropped with a warning). Each draw then reads up to two whose boxes its bounds touch.
    // Main thread, before the frame's draws.
    void setReflectionProbes(std::span<const ReflectionProbeDesc> probes);
    // The reflection_probes setting: off draws every reflection from the global environment,
    // exactly as with no probes at all. From the next frame's draws on. Main thread.
    void setLocalReflections(bool enabled);
    bool localReflections() const;
    // Reflection capture: the next frame's HDR scene colour (SceneCapture), linear, before
    // exposure, bloom and anti-aliasing, drawn without local reflections and in the lit
    // view. Call before the frame's draws; once sceneCapturePending() turns false,
    // takeSceneCapture() hands it over. False, with the reason, when the backend can't
    // (the null renderer). Main thread.
    bool requestSceneCapture(std::string& error);
    bool sceneCapturePending() const;
    SceneCapture takeSceneCapture();

    // ---- Texture quality (A01) ----
    // Main thread. Material textures (TextureUsage::Material) are rebuilt with their
    // largest levels dropped, or brought back, on worker threads, a few per frame, and
    // each swaps in at a frame boundary; the old image is freed once no frame uses it.
    // Nothing waits for the GPU. textureResidency says how far along it is.
    void setTextureQuality(TextureQuality quality);
    TextureQuality textureQuality() const;
    // Streaming by distance (texture_streaming, docs/Optimisation.md): each material texture
    // also drops the levels no draw this frame needs, judged from the camera, the mesh's UV
    // density and the draw's distance, once they've gone unneeded for kStreamingDropFrames
    // frames; a closer draw brings them back the next frame. Textures no mesh draws keep
    // their levels. Main thread.
    void setTextureStreaming(bool enabled);
    bool textureStreaming() const;
    // A texture that always keeps the levels texture_quality gives it (an import's
    // "streaming false"). Main thread.
    void setTextureStreams(TextureHandle texture, bool streams);
    TextureResidencyStats textureResidency() const;
    // A texture's levels as the GPU has them now: its full size, and the first level kept.
    // False for an unknown texture.
    bool textureResidency(TextureHandle texture, uint32_t& width, uint32_t& height, uint32_t& firstMip) const;

    // Kept until changed. Main thread.
    void setLodSettings(const LodSettings& settings);
    const LodSettings& lodSettings() const;
    LodStats lodStats() const;   // last frame's
    // The player's foliage_density and foliage_distance (W2a), which the engine reads when
    // it chooses foliage to draw. Kept until changed. Main thread.
    void setFoliageSettings(const FoliageSettings& settings);
    FoliageSettings foliageSettings() const;

    // Per-frame commands, called from Application::onRender.
    void setClearColor(const Color& color);
    // view: a standard right-handed, Y-up view matrix (glm::lookAt).
    // projection: reverse-Z (see perspectiveReverseZ in Camera.h).
    // id: the view this camera draws for (RenderViewId::create, once per view), so temporal
    // effects keep separate history per view; leave it out for a view without history.
    void setCamera(const glm::mat4& view, const glm::mat4& projection, RenderViewId id = {});
    RenderViewId currentView() const;   // the id passed with the last setCamera
    // This frame's camera jumped (a teleport, a cut between shots, a respawn): temporal
    // effects drop their history instead of smearing the old view into the new one. Same
    // thread as setCamera, before the frame ends; a new RenderViewId does this by itself.
    void cutCamera();
    // The camera set last, for systems that build geometry for it (particle effects).
    const glm::mat4& cameraView() const;
    const glm::mat4& cameraProjection() const;
    // key: which object this is, stable across frames (RenderTypes.h). Draws without one
    // still render, but temporal effects treat them as new every frame.
    void drawMesh(
        MeshHandle mesh, const glm::mat4& transform, TextureHandle texture = {},
        const glm::vec4& tint = glm::vec4(1.0f), const DrawMaterial& material = {}, RenderInstanceKey key = {});
    // A skinned mesh in a pose. joints: one matrix per joint the mesh's VertexSkins name,
    // taking a vertex from the mesh as modelled to its posed place in the mesh's space
    // (the joint's current matrix times its inverse bind matrix). The renderer skins the
    // vertices on the GPU once and the scene and every shadow map draw the result. Same
    // threads as drawMesh; joints is copied before it returns.
    void drawSkinnedMesh(
        MeshHandle mesh, const glm::mat4& transform, std::span<const glm::mat4> joints, TextureHandle texture = {},
        const glm::vec4& tint = glm::vec4(1.0f), const DrawMaterial& material = {}, RenderInstanceKey key = {});
    // Many copies of one mesh with one material (W2a, foliage): one call instead of one per
    // copy, which is what makes tens of thousands of blades of grass affordable. Each copy
    // is its own entry in the frame's draw table (so they batch, cull and shadow like any
    // draw), but the material is worked out once. Instance i's key is first with part + i,
    // so temporal effects follow each copy; with parts (one per transform) it is part +
    // parts[i] instead, for a set that skips some copies but keeps each one's key. lodLevel:
    // -1 picks each copy's level by distance; 0 or more draws that level (a large number:
    // the simplest). Same threads as drawMesh; transforms and parts are read before it returns.
    void drawMeshInstances(
        MeshHandle mesh, std::span<const glm::mat4> transforms, TextureHandle texture, const glm::vec4& tint,
        const DrawMaterial& material, RenderInstanceKey first, int lodLevel = -1, std::span<const uint32_t> parts = {});
    // Seconds on the game's clock for DrawMaterial::wind, once a frame before its draws; the
    // previous frame's value moves motion vectors.
    void setWindTime(float seconds);
    float windTime() const;   // the last value given (M3: the clouds drift with it)
    // Kept until changed. Same thread as setCamera.
    void setGrid(const GridSettings& grid);
    // Particle geometry for this frame (Renderer/Particles.h), drawn into the HDR scene
    // after the opaque geometry, depth tested and blended in the order given. Same thread
    // as setCamera; the data is copied, so it can be reused straight away. Several calls
    // in one frame add up.
    void drawParticles(const ParticleDrawList& particles);
    // The player's particle settings (A04): soft particles, distortion and how lit
    // particles are lit. Each is off-able; off costs nothing.
    void setParticleSettings(const ParticleSettings& settings);
    ParticleSettings particleSettings() const;
    // Colour, exposure and fog for this view (A05, A06; Renderer/PostProcess.h), from the
    // Engine's postprocess volumes. Kept until changed; same thread as setCamera. Without
    // it the Environment's exposure and bloom apply, ungraded and without fog.
    void setPostProcess(const PostProcessDesc& desc);
    const PostProcessDesc& postProcess() const;
    // The player's colour_grading, auto_exposure and fog_quality settings. Each off is the
    // scene without it, with no passes or memory for it. Main thread.
    void setPostProcessSettings(const PostProcessSettings& settings);
    PostProcessSettings postProcessSettings() const;
    PostProcessStats postProcessStats() const;   // the last frame's
    // The player's clearcoat, transmission_quality, skin_quality and hair_quality settings
    // (A07-A09, Renderer/Shading.h). Each off or low draws the documented stand-in, with no
    // pass or memory for what it leaves out. Main thread.
    void setShadingSettings(const ShadingSettings& settings);
    ShadingSettings shadingSettings() const;
    ShadingStats shadingStats() const;   // the last frame's
    // The player's contact_shadows, reflections_quality and motion_blur settings (V1, V3,
    // V4, Renderer/ScreenEffects.h). Each off is the frame without it: no pass, no memory.
    // Main thread.
    void setScreenEffectsSettings(const ScreenEffectsSettings& settings);
    ScreenEffectsSettings screenEffectsSettings() const;
    // Whether the scene is playing (true by default). The editor sets false while editing,
    // so motion blur draws only in Play; the graphics report says why it paused.
    void setScenePlaying(bool playing);
    bool scenePlaying() const;
    ScreenEffectsStats screenEffectsStats() const;   // the last frame's
    // The player's global_illumination, screen_gi, sky_quality, cloud_quality, soft_shadows
    // and parallax settings (M2-M5, Renderer/Look.h). Each off is the frame without it: no
    // pass, no memory. Main thread.
    void setLookSettings(const LookSettings& settings);
    LookSettings lookSettings() const;
    LookStats lookStats() const;   // the last frame's
    // The scene's bounce-light volume (M2b, GiVolume); disabled: none. Kept until changed.
    // Main thread, before the frame's draws.
    void setGlobalIllumination(const GlobalIlluminationDesc& desc);
    const GlobalIlluminationDesc& globalIllumination() const;
    // Pipeline warm-up (S10, docs/ReleaseTier.md): asset loading calls warmPipelines with
    // what a material needs, so its pipelines are built on the loading screen and not at
    // its first draw. Off (project key pipeline_warmup false, player --no-pipeline-warmup)
    // makes it do nothing: pipelines are then built at first use, as before S10.
    // pipelinesCreated counts every pipeline made since the renderer started;
    // warmedPipelines those made by warm-up. Main thread.
    void setPipelineWarmup(bool enabled);
    bool pipelineWarmup() const;
    void warmPipelines(const PipelineNeeds& needs);   // built as the next frame begins
    uint64_t pipelinesCreated() const;
    uint64_t warmedPipelines() const;
    // Instancing and occlusion culling (G12, Renderer/Culling.h).
    void setDrawSettings(const DrawSettings& settings);
    DrawSettings drawSettings() const;
    DrawStats drawStats() const;   // the last frame's

    // Lights for this frame; cleared after each frame. Same thread as setCamera. Up to
    // kMaxLights are used, the rest are dropped (and counted in droppedLights()). With no
    // lights at all, a default sun keeps unlit scenes readable.
    void addLight(const LightDesc& light);
    void setLighting(const LightingDesc& lighting);
    void setDebugView(DebugView view);
    DebugView debugView() const;
    uint32_t lightCount() const;   // lights used last frame, not counting the default sun
    uint32_t droppedLights() const;   // lights over kMaxLights last frame
    // Main thread. Changing it rebuilds the shadow maps before the next frame.
    void setShadowQuality(ShadowQuality quality);
    ShadowQuality shadowQuality() const;
    ShadowStats shadowStats() const;
    // Main thread, like the rest of the settings. Turning either off skips its passes and
    // frees its images once the frames using them finish; neither waits for the GPU.
    void setAntiAliasing(AntiAliasing aa);
    AntiAliasing antiAliasing() const;
    // Screen-space ambient occlusion and the depth and normal prepass it reads (G03, G04).
    // Off has no prepass and no images; changing it makes the new ones beside the old.
    void setAmbientOcclusion(AmbientOcclusion quality);
    AmbientOcclusion ambientOcclusion() const;
    // scale: the player's multiplier on the scene's authored bloom intensity, 0..1; 0 or
    // BloomQuality::Off draws no bloom.
    void setBloom(BloomQuality quality, float scale);
    BloomQuality bloomQuality() const;
    float bloomScale() const;

    // Saves the next finished frame, tonemapped, as a PNG at output resolution (the
    // editor viewport or the window, without GUI). Main thread. The result is reported
    // by screenshotResult() once screenshotPending() turns false: empty on success,
    // otherwise why it failed.
    void requestScreenshot(const std::string& path);
    bool screenshotPending() const;
    const std::string& screenshotResult() const;

    // The last frame's render graph as text: each pass in order, what it reads and
    // writes, and the barriers the graph inserted. For the Stats window and tools.
    std::string frameGraph() const;

    // Resolution independence: the scene renders into its own HDR target at
    // renderScale x window resolution, then is scaled to the window. 1.0 = native,
    // below 1 trades sharpness for speed, above 1 supersamples. Clamped to 0.25..2.
    void setRenderScale(float scale);
    float renderScale() const;
    uint32_t renderWidth() const;
    uint32_t renderHeight() const;

    // Editor viewports: render the scene offscreen at width x height pixels (before render
    // scale) instead of to the window, and show it in the GUI with
    // ImGui::Image(renderer.sceneTexture(), size). (0, 0) goes back to the window.
    void setViewport(uint32_t width, uint32_t height);
    uint64_t sceneTexture() const;   // an ImTextureID; 0 when the GUI is off

    // Vsync on caps the frame rate to the display (FIFO); off renders flat out.
    void setVsync(bool vsync);
    bool vsync() const;

    // ---- Frame pacing and GPU timing ----
    // With vsync, show the newest finished frame at each refresh rather than queueing
    // frames (FIFO latest ready, where the driver has it).
    void setLowLatency(bool lowLatency);
    // Blocks until the last presented frame has reached the screen (Vulkan present wait),
    // or, without present wait, until the GPU has finished it. The engine's low-latency
    // mode calls this before reading input, so input is as fresh as possible when the
    // frame is shown. Returns the time between the last two frames reaching the screen,
    // in milliseconds, or 0 when that's unknown.
    float waitForPresent();
    const char* presentTiming() const;   // how presentation is timed: "present wait 2", ...
    const char* presentModeName() const;   // "FIFO", "mailbox", ...
    // The GPU time of each render graph pass in the latest frame the GPU has finished, and
    // their total. Empty and 0 when the GPU has no timestamp support.
    const std::vector<PassTiming>& passTimings() const;
    float gpuFrameMs() const;

    float aspectRatio() const;   // of the scene's output (window or viewport), independent of render scale
    const char* gpuName() const;
    // Every GPU found and why this one renders (GpuSelection.h); null without a GPU.
    const GpuChoice* gpuChoice() const;
    uint32_t drawCount() const;   // draws submitted last frame
    uint32_t culledDraws() const;   // of those, outside the camera's view, so not drawn in the scene
    ParticleStats particleStats() const;   // last frame's particle upload (Renderer/Particles.h)
    uint32_t unkeyedDraws() const;   // of drawCount, draws without a RenderInstanceKey
    TemporalStats temporalStats() const;   // last frame's motion vectors and TAA (Temporal.h)

    // ---- Capabilities, effective settings and memory (RenderTypes.h) ----
    // What the GPU supports that effects depend on: formats, indirect drawing, limits.
    RendererCapabilities capabilities() const;
    // Each graphics setting as requested and as actually running, with the reason when they
    // differ (vsync falling back to another present mode, say). Settles after a frame.
    std::vector<EffectiveSetting> effectiveSettings() const;
    // GPU memory by category, plus the CPU copies a swappable renderer keeps.
    RendererMemoryReport memoryReport() const;

    // Called by the engine. beginFrame returns false when there is nothing to
    // draw into (minimized window, swapchain being rebuilt).
    bool beginFrame();
    void endFrame();
    // The GPU device was lost (a driver reset, a hang, the GPU removed): nothing is drawn
    // or submitted again, beginFrame returns false, and the engine tells the application
    // (Application::onRendererLost). It can't be undone in this process; restart it.
    bool deviceLost() const;
    const std::string& deviceLostReason() const;
    // Developer fault injection: behaves from the next frame as if the device were lost,
    // the reason saying it was injected. For tests of the recovery path (player
    // --inject-device-lost), never reachable from a shipped game's own UI.
    void injectDeviceLost();
    void onResize();
    void waitIdle();
    // After ImGui::CreateContext and the SDL3 backend. A renderer's GUI shutdown takes down
    // every GUI platform window with it, the main one included, so after a swap
    // restartPlatform is called to set the platform side up again before the new backend's
    // GUI starts.
    void initGui(std::function<void()> restartPlatform = {});
    void shutdownGui();
    void newGuiFrame();
    // Creates, moves and draws the windows of GUI panels dragged out of the main window.
    // After endFrame, on the main thread; nothing to do unless multi-viewports are on.
    void renderGuiWindows();

    // ---- Backends ----
    // The renderer plugins that can be loaded, built-in ones first.
    static std::vector<std::string> availableBackends();
    const std::string& backendName() const;
    const char* backendDescription() const;
    uint32_t backendFlags() const;   // kRendererDrawsGui, kRendererPresents (RenderBackend.h)
    bool swappable() const;
    // Replaces the backend with another plugin, between frames on the main thread. Every
    // handle stays valid. On failure (missing plugin, it can't start) the current backend
    // keeps running and error says why.
    bool switchBackend(const std::string& name, std::string& error);
    // Starts the current backend again from its library as it is on disk now: rebuild a
    // renderer plugin (or its shaders), reload, and see the change without restarting.
    bool reloadBackend(std::string& error);
    // The current backend's library, to watch for rebuilds; empty when it's built in.
    const std::filesystem::path& backendFile() const;

    // ---- Game UI overlay (GameUI module, RenderTypes.h) ----
    // The size in pixels UI draws at: the editor viewport, or the window. Main thread.
    glm::uvec2 uiOutputSize() const;
    // Draws this frame's UI over the tonemapped scene; screenshots include it. Call from
    // Application::onRender, on the main thread. The list is copied before it returns.
    void drawUi(const UiDrawList& list);

private:
    struct State;
    std::unique_ptr<State> m;
};

}   // namespace shockwave
