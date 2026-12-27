// Texture streaming by distance (texture_streaming, docs/Optimisation.md): the arithmetic
// against hand-worked values, then frames on the renderer named on the command line
// ("null" by default; "vulkan" in the gpu-labelled test): a far texture drops levels after
// kStreamingDropFrames frames, a near one keeps what it needs, a pinned one keeps every
// level, moving close brings levels back at once, and turning streaming off restores all.

#include <Engine/Engine.h>
#include <Renderer/TextureStreaming.h>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace shockwave;

namespace {
int failures = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}

void mathChecks() {
    // A unit cube's faces each span 0..1 in UV over 1 m: one UV unit per metre.
    const MeshData cube = makeCube(1.0f);
    check(std::abs(meshUvDensity(cube.vertices, cube.indices) - 1.0f) < 1e-4f, "a unit cube has 1 UV per metre");
    const glm::vec4 sphere = meshBoundingSphere(cube.vertices);
    check(glm::length(glm::vec3(sphere)) < 1e-5f && std::abs(sphere.w - std::sqrt(0.75f)) < 1e-4f,
          "the unit cube's sphere is centred with radius sqrt(3)/2");
    MeshData flat = cube;
    for (Vertex& v : flat.vertices) v.uv = glm::vec2(0.5f);
    check(meshUvDensity(flat.vertices, flat.indices) == 0.0f, "no UV area: density 0");

    // 60 degree vertical field of view, 240 pixels tall: 1.732 * 120 / 100 = 2.08 px per metre at 100 m.
    const float projectionY = 1.0f / std::tan(glm::radians(30.0f));
    const float far = perspectivePixelsPerMetre(projectionY, 240.0f, 100.0f);
    check(std::abs(far - 2.0785f) < 1e-3f, "pixels per metre at 100 m");
    // 512 texels over 2.08 pixels: log2(246) = 7.9, one safety level: 6.
    check(streamingFirstMip(512, 512, 10, streamingLodBias(1.0f, 1.0f, 1.0f, far)) == 6, "a far 512 texture: level 6");
    // Tiling 4 times packs four texels where one was: two levels coarser do. A cube scaled
    // 4 times spreads them out: two levels finer.
    check(streamingFirstMip(512, 512, 10, streamingLodBias(1.0f, 4.0f, 1.0f, far)) == 8, "tiling asks for less detail");
    check(streamingFirstMip(512, 512, 10, streamingLodBias(1.0f, 1.0f, 4.0f, far)) == 4, "a bigger mesh needs more");
    // Close: 97.6 pixels a metre at 2.13 m: log2(5.25) - 1 = 1.4.
    const float near = perspectivePixelsPerMetre(projectionY, 240.0f, 2.134f);
    check(streamingFirstMip(512, 512, 10, streamingLodBias(1.0f, 1.0f, 1.0f, near)) == 1, "a near 512 texture: level 1");
    check(streamingFirstMip(512, 512, 10, streamingLodBias(1.0f, 1.0f, 1.0f, 1e6f)) == 0, "very close: every level");
    check(perspectivePixelsPerMetre(projectionY, 240.0f, -1.0f) > 1e30f, "inside the mesh: infinitely big");
    check(streamingFirstMip(512, 512, 10, streamingLodBias(1.0f, 1.0f, 1.0f, INFINITY)) == 0, "inside: every level");
    check(streamingFirstMip(512, 512, 10, streamingLodBias(0.0f, 1.0f, 1.0f, near)) == 9, "no UVs: the last level");
    check(streamingFirstMip(512, 512, 1, -5.0f) == 0, "a texture with one level keeps it");
}

std::vector<uint8_t> pixels(uint32_t size) {
    std::vector<uint8_t> rgba(size_t(size) * size * 4);
    for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t((i * 37) & 0xFF);
    return rgba;
}

class StreamingApp final : public Application {
public:
    MeshHandle cube;
    TextureHandle farTexture, nearTexture, pinned;
    float farZ = -100.0f;
    int phase = 0, frames = 0;
    std::chrono::steady_clock::time_point phaseStart = std::chrono::steady_clock::now();

    uint32_t firstMip(TextureHandle t) {
        uint32_t w = 0, h = 0, first = 99;
        engine().renderer().textureResidency(t, w, h, first);
        return first;
    }
    void onStart() override {
        Renderer& r = engine().renderer();
        r.setViewport(320, 240);   // the arithmetic below assumes 240 pixels tall, whatever the display's scale
        cube = r.createMesh(makeCube(1.0f));
        const auto big = pixels(512);
        farTexture = r.createTexture(512, 512, big, true, TextureUsage::Material);
        nearTexture = r.createTexture(512, 512, big, true, TextureUsage::Material);
        pinned = r.createTexture(512, 512, big, true, TextureUsage::Material);
        r.setTextureStreams(pinned, false);
        check(!r.textureStreaming(), "streaming starts off");
        r.setTextureStreaming(true);
    }
    void onRender(Renderer& r, double) override {
        r.setCamera(glm::mat4(1.0f), glm::perspective(glm::radians(60.0f), 320.0f / 240.0f, 0.1f, 1000.0f));
        r.drawMesh(cube, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, farZ)), farTexture);
        r.drawMesh(cube, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -3)), nearTexture);
        r.drawMesh(cube, glm::translate(glm::mat4(1.0f), glm::vec3(2, 0, -100)), pinned);
    }
    void onFrame(double) override {
        Renderer& r = engine().renderer();
        ++frames;
        const bool settled = r.textureResidency().pending == 0;
        if (std::chrono::steady_clock::now() - phaseStart > std::chrono::seconds(20)) {
            check(false, "phase " + std::to_string(phase) + " never finished");
            engine().quit();
            return;
        }
        switch (phase) {
        case 0:   // far away: its levels go after kStreamingDropFrames frames
            if (frames < int(kStreamingDropFrames) / 2) {
                check(firstMip(farTexture) == 0, "levels aren't dropped before kStreamingDropFrames");
                return;
            }
            if (!settled || firstMip(farTexture) == 0) return;
            check(firstMip(farTexture) == 4, "the far texture keeps 32 pixels and up (level " +
                                                 std::to_string(firstMip(farTexture)) + ")");
            check(firstMip(nearTexture) == 1, "the near texture keeps what 3 m needs (level " +
                                                  std::to_string(firstMip(nearTexture)) + ")");
            check(firstMip(pinned) == 0, "a texture that doesn't stream keeps every level");
            check(r.textureResidency().streamed == 2, "the report counts two streamed textures");
            farZ = -3.0f;   // move it close
            break;
        case 1:   // close again: back within a few frames, no waiting
            if (!settled || firstMip(farTexture) != 1) return;
            // By the clock: the null renderer runs thousands of frames while a worker
            // rebuilds the texture. No kStreamingDropFrames wait, though.
            check(std::chrono::steady_clock::now() - phaseStart < std::chrono::seconds(2),
                  "levels came back within 2 s");
            r.setTextureStreaming(false);
            break;
        case 2:   // off: every level back
            if (!settled) return;
            check(firstMip(farTexture) == 0 && firstMip(nearTexture) == 0 && r.textureResidency().streamed == 0,
                  "streaming off restores every level");
            engine().quit();
            break;
        }
        ++phase;
        frames = 0;
        phaseStart = std::chrono::steady_clock::now();
    }
};
}   // namespace

int main(int argc, char** argv) {
    mathChecks();
    EngineConfig config;
    config.window = {"texture streaming test", 320, 240, false, true};
    config.renderer = argc > 1 ? argv[1] : "null";
    config.maxFrames = 0;
    config.showFpsInTitle = false;
    Engine engine(config);
    StreamingApp app;
    engine.run(app);
    check(app.phase == 3, "every phase ran (stopped at " + std::to_string(app.phase) + ")");
    if (failures) return 1;
    std::printf("texture streaming: all checks passed on %s\n", config.renderer.c_str());
    return 0;
}
