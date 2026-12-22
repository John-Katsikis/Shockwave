#pragma once

// The bridge between Effekseer and Shockwave's renderers. Effekseer's node renderers
// (sprites, ribbons, rings, tracks and models) fill vertex arrays on the CPU; this
// "capture" renderer collects them as world-space triangles in a ParticleDrawList that
// any RenderBackend can draw. No Effekseer graphics backend, shader or GPU resource is
// involved, which is what keeps effects working across renderer plugins and hot swaps.
//
// Main thread only, like Effects.

#include <Renderer/Particles.h>
#include <Renderer/Renderer.h>

#include <Effekseer.h>
#include <EffekseerRenderer.ModelRendererBase.h>
#include <EffekseerRenderer.Renderer.h>
#include <EffekseerRenderer.Renderer_Impl.h>
#include <EffekseerRenderer.RenderStateBase.h>
#include <EffekseerRenderer.StandardRenderer.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace shockwave::effects {

class CaptureRenderer;

// A texture Effekseer loaded, living in the renderer's bindless table. Effekseer releases
// textures when it frees an effect, possibly mid-simulation on a worker, so the handle is
// queued and freed on the main thread instead of here (TextureGraveyard).
class TextureGraveyard {
public:
    void bury(TextureHandle handle);
    // Main thread, between frames.
    void flush(Renderer* renderer);

private:
    std::mutex m_mutex;
    std::vector<TextureHandle> m_handles;
};

class BridgeTexture final : public Effekseer::Backend::Texture {
public:
    BridgeTexture(TextureHandle handle, int32_t width, int32_t height, TextureGraveyard* graveyard);
    ~BridgeTexture() override;
    TextureHandle handle() const { return m_handle; }

private:
    TextureHandle m_handle;
    TextureGraveyard* m_graveyard;
};

// Creates BridgeTextures; Effekseer asks it for its white and flat-normal stand-ins.
class BridgeDevice final : public Effekseer::Backend::GraphicsDevice {
public:
    BridgeDevice(Renderer* renderer, TextureGraveyard* graveyard) : m_renderer(renderer), m_graveyard(graveyard) {}
    Effekseer::Backend::TextureRef CreateTexture(
        const Effekseer::Backend::TextureParameter& param,
        const Effekseer::CustomVector<uint8_t>& initialData) override;
    // RGBA8 pixels, rows top to bottom.
    Effekseer::Backend::TextureRef
    createTexture(uint32_t width, uint32_t height, const std::vector<uint8_t>& rgba, bool srgb);
    std::string GetDeviceName() const override { return "Shockwave"; }

private:
    Renderer* m_renderer;
    TextureGraveyard* m_graveyard;
};

// Files an effect pulled in while loading, and what failed: for hot reload and
// validation.
struct LoadReport {
    std::vector<std::filesystem::path> files;
    std::vector<std::string> missing;   // "texture Texture/fire.png", ...
};

// Reads textures with Shockwave's image decoder (PNG, JPEG, TGA...) into the renderer.
class BridgeTextureLoader final : public Effekseer::TextureLoader {
public:
    explicit BridgeTextureLoader(BridgeDevice* device) : m_device(device) {}
    Effekseer::TextureRef Load(const char16_t* path, Effekseer::TextureType textureType) override;
    void Unload(Effekseer::TextureRef) override {}
    LoadReport* report = nullptr;   // set while an effect loads

private:
    BridgeDevice* m_device;
};

// .efkmodel files: Effekseer keeps the vertices on the CPU, which is all the bridge needs.
class BridgeModelLoader final : public Effekseer::ModelLoader {
public:
    Effekseer::ModelRef Load(const char16_t* path) override;
    Effekseer::ModelRef Load(const void* data, int32_t size) override;
    void Unload(Effekseer::ModelRef) override {}
    LoadReport* report = nullptr;
};

// Stands in for Effekseer's StandardRenderer: node renderers ask it for vertex memory
// with the state to draw it with; at each flush the vertices become ParticleVertex
// triangles and a batch. Same duck-typed interface as EffekseerRenderer::StandardRenderer.
class CaptureStandardRenderer {
public:
    explicit CaptureStandardRenderer(CaptureRenderer* renderer) : m_renderer(renderer) {}
    void BeginRenderingAndRenderingIfRequired(
        const EffekseerRenderer::StandardRendererState& state, int32_t count, int& stride, void*& data);
    void ResetAndRenderingIfRequired() { flush(); }
    EffekseerRenderer::StandardRendererState& GetState() { return m_chunks.back().state; }
    // The state of the last BeginRenderingAndRenderingIfRequired, even one asking for no
    // vertices (the sprite renderer's GPU sprite path, PT7).
    const EffekseerRenderer::StandardRendererState& lastState() const { return m_lastState; }
    // Converts every pending chunk into the capture.
    void flush();

private:
    struct Chunk {
        EffekseerRenderer::StandardRendererState state;
        size_t offset;
        int32_t count;
        int32_t stride;
        bool sortable;   // a sprite node's quads (CaptureRenderer::spriteDrawing)
    };
    CaptureRenderer* m_renderer;
    EffekseerRenderer::StandardRendererState m_lastState;
    std::vector<uint8_t> m_scratch;
    size_t m_used = 0;
    std::vector<Chunk> m_chunks;
};

// What a batch is drawn with, taken from a node's parameters.
struct BatchState {
    EffekseerRenderer::RendererShaderType shader = EffekseerRenderer::RendererShaderType::Unlit;
    const EffekseerRenderer::ShaderParameterCollector* collector = nullptr;
    Effekseer::AlphaBlendType blend = Effekseer::AlphaBlendType::Blend;
    Effekseer::CullingType cull = Effekseer::CullingType::Double;
    bool depthTest = true, depthWrite = false;
    float emissive = 1.0f;
    float edgeThreshold = 0.0f, edgeScale = 1.0f;
    uint8_t edgeColor[4] = {0, 0, 0, 0};
    EffekseerRenderer::RendererStateFlipbook flipbook;
    bool materialFile = false;   // a custom .efkmat material
    float softFar = 0.0f, softNear = 0.0f, softNearOffset = 0.0f;   // Effekseer's soft particle distances
    float distortion = 0.0f;   // Effekseer's distortion intensity
    // PT2, Effekseer's advanced texture features.
    float uvDistortion = 0.0f;   // UV distortion intensity
    int32_t textureBlend = -1;   // blend texture mode; -1: none
    float blendUVDistortion = 0.0f;   // the blend texture's own UV distortion intensity
    // Sprite quads and model instances: each one a unit per-particle sorting can move
    // (PT3). Ribbons, rings and tracks are joined strips and keep their order.
    bool sortable = false;
    bool falloff = false;   // model nodes' falloff
    Effekseer::FalloffParameter falloffParam;
};

// The batch state for one of Effekseer's standard renderer states.
BatchState batchStateOf(const EffekseerRenderer::StandardRendererState& s, bool sortable);

// One model instance's uv rectangles, one per texture (Effekseer's ModelRendererBase).
struct ModelUVs {
    Effekseer::RectF color, alpha, distortion, blend, blendAlpha, blendDistortion;
};

class CaptureRenderer final : public EffekseerRenderer::Renderer, public Effekseer::ReferenceObject {
public:
    static constexpr int32_t kSquareMax = 65536;   // quads per node renderer call

    CaptureRenderer(::shockwave::Renderer* renderer, TextureGraveyard* graveyard);
    ~CaptureRenderer() override;

    // The frame's capture: cleared by begin(), filled by Manager::Draw / DrawHandle.
    void begin(const glm::mat4& view, const glm::mat4& projection);
    void end();
    void setDepth(float depth) { m_depth = depth; }
    // What follows is one effect's (setDepth's): its batches never merge with the ones
    // before, so Effects can sort them (batchGroups). softDistance >= 0 replaces the
    // effect's own soft particle distance (ParticleEffect::softDistance).
    void beginGroup(uint32_t group, float softDistance);
    // For each batch of drawList(), the group it was drawn in.
    const std::vector<uint32_t>& batchGroups() const { return m_groups; }
    // Reorders the batches (only their order; indices are kept).
    void reorderBatches(const std::vector<uint32_t>& order);
    // Sets a batch's sort depth.
    void setBatchDepth(size_t batch, float depth) { m_batches[batch].depth = depth; }
    // Per-particle sorting (PT3): inside each Alpha or Multiply batch of a group sorted[]
    // asks for, its sprite quads and model instances are put far to near by the view
    // distance of their middles (a stable radix sort on 16-bit distances). Only indices
    // move. Returns how many units were sorted.
    uint32_t sortParticles(const glm::vec3& eye, const glm::vec3& front, const std::vector<bool>& sorted);
    // Set by the sprite renderer while it reserves vertices: those quads are sortable.
    void setSpriteDrawing(bool drawing) { m_spriteDrawing = drawing; }
    bool spriteDrawing() const { return m_spriteDrawing; }
    // PT7: whether plain sprites in what follows become ParticleSprite records instead of
    // triangles (particle_gpu_sprites, and not in an effect sorted per particle).
    void setGpuSprites(bool on) { m_gpuSprites = on; }
    bool gpuSprites() const { return m_gpuSprites; }
    // PT7b: the group's alpha batches (not distortion) are marked lowRes.
    void setLowRes(bool on) { m_lowRes = on; }
    // Starts a sprite batch for the state, or extends the last one; false when it's
    // skipped. Then addSprite, once per sprite.
    bool beginSprites(const BatchState& state);
    void addSprite(const ParticleSprite& sprite) {
        m_sprites.push_back(sprite);
        ++m_batches.back().spriteCount;
    }
    // Flushes the standard renderer's pending triangles, so a sprite batch keeps its place.
    void flushTriangles() { m_standard.flush(); }
    const glm::mat4& view() const { return m_view; }
    // The frame's unturned sprite axes (particleSpriteAxes with rotation 0).
    const glm::vec3& spriteRight() const { return m_spriteRight; }
    const glm::vec3& spriteUp() const { return m_spriteUp; }
    ParticleDrawList drawList() const;
    uint32_t skippedBatches() const { return m_skipped; }

    // Appends quads (4 vertices each, Effekseer's layout for the shader type) as triangles.
    void addQuads(const BatchState& state, const uint8_t* vertices, int32_t stride, int32_t vertexCount);
    // Appends a model's triangles for one instance.
    void addModel(
        const BatchState& state, const Effekseer::Model& model, int32_t frame, const Effekseer::Matrix44& world,
        const ModelUVs& uvs, float flipbookIndex, float alphaThreshold, const Effekseer::Color& color);

    BridgeDevice& device() { return *m_device.Get(); }

    // ---- What Effekseer's node renderer templates call ----
    CaptureStandardRenderer* GetStandardRenderer() { return &m_standard; }
    int32_t GetSquareMaxCount() const override { return kSquareMax; }
    void OnLostDevice() override {}
    void OnResetDevice() override {}
    void SetRestorationOfStatesFlag(bool) override {}
    bool BeginRendering() override { return true; }
    bool EndRendering() override;
    ::Effekseer::SpriteRendererRef CreateSpriteRenderer() override;
    ::Effekseer::RibbonRendererRef CreateRibbonRenderer() override;
    ::Effekseer::RingRendererRef CreateRingRenderer() override;
    ::Effekseer::ModelRendererRef CreateModelRenderer() override;
    ::Effekseer::TrackRendererRef CreateTrackRenderer() override;
    ::Effekseer::TextureLoaderRef CreateTextureLoader(::Effekseer::FileInterfaceRef) override;
    ::Effekseer::ModelLoaderRef CreateModelLoader(::Effekseer::FileInterfaceRef) override;
    ::Effekseer::MaterialLoaderRef CreateMaterialLoader(::Effekseer::FileInterfaceRef) override { return nullptr; }
    void ResetRenderState() override {}
    EffekseerRenderer::DistortingCallback* GetDistortingCallback() override { return nullptr; }
    void SetDistortingCallback(EffekseerRenderer::DistortingCallback*) override {}
    Effekseer::Backend::GraphicsDeviceRef GetGraphicsDevice() const override;

    int GetRef() override { return ReferenceObject::GetRef(); }
    int AddRef() override { return ReferenceObject::AddRef(); }
    int Release() override { return ReferenceObject::Release(); }

private:
    TextureHandle textureOf(const Effekseer::Backend::TextureRef& texture) const;
    // Starts a batch for the state, or extends the last one; false when it's skipped.
    bool beginBatch(const BatchState& state, uint32_t triangles, bool sprites = false);

    ::shockwave::Renderer* m_renderer;
    Effekseer::RefPtr<BridgeDevice> m_device;
    CaptureStandardRenderer m_standard{this};
    std::vector<ParticleVertex> m_vertices;
    std::vector<uint32_t> m_indices;
    std::vector<ParticleSprite> m_sprites;   // PT7
    bool m_gpuSprites = false;
    bool m_lowRes = false;
    std::vector<ParticleBatch> m_batches;
    std::vector<uint32_t> m_groups;   // parallel to m_batches
    // PT3: each batch's sortable units, a range of m_unitStarts (index offsets where a
    // unit begins); parallel to m_batches.
    struct Units {
        bool sortable = false;
        uint32_t first = 0, count = 0;
    };
    std::vector<Units> m_units;
    std::vector<uint32_t> m_unitStarts;
    bool m_spriteDrawing = false;
    // Scratch for sortParticles, kept between frames.
    std::vector<uint16_t> m_sortKeys;
    std::vector<uint32_t> m_sortOrder, m_sortSwap, m_sortIndices;
    std::vector<float> m_sortDistances;
    glm::mat4 m_view{1.0f};
    glm::vec3 m_spriteRight{1, 0, 0}, m_spriteUp{0, 1, 0};
    float m_depth = 0.0f;
    uint32_t m_group = 0;
    float m_softOverride = -1.0f;
    bool m_newGroup = false;   // the next batch starts a new draw
    uint32_t m_skipped = 0;
};

}   // namespace shockwave::effects
