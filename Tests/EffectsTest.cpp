// Particle effects without a GPU: the sample effects load with their textures, simulate
// on the CPU, and build valid triangles for a camera; ParticleEffect starts, stops,
// loops and follows its entity; one-shots, problems and hot reload work; and
// EffectsWorld (game.effects()) drives it all. A04: the graphics fixture's effects carry
// soft particle distances, distortion and lighting into their batches, the support report
// reads them (and Effekseer's own distortion example), and effects sort back to front,
// whole or in parts.
#include <Effects/Effects.h>
#include <Effects/EffectsWorld.h>
#include <Engine/Camera.h>
#include <Engine/Components.h>
#include <Engine/World.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

void touch(const fs::path& file, int seconds) {
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(seconds));
}

void run(Effects& effects, World& world, int frames) {
    for (int i = 0; i < frames; ++i) effects.update(world, 1.0 / 60.0);
}

// Every index points at a vertex, every batch covers whole triangles inside the list.
void checkList(const ParticleDrawList& list, const std::string& what) {
    check(list.indices.size() % 3 == 0, what + ": indices aren't whole triangles");
    for (uint32_t index : list.indices) check(index < list.vertices.size(), what + ": index out of range");
    for (const ParticleBatch& batch : list.batches)
        check(
            batch.indexCount > 0 && batch.indexCount % 3 == 0 &&
                batch.firstIndex + batch.indexCount <= list.indices.size(),
            what + ": batch out of range");
}

const ParticleBatch* firstBatch(const ParticleDrawList& list, uint32_t flag) {
    for (const ParticleBatch& b : list.batches)
        if ((b.flags & flag) == flag) return &b;
    return nullptr;
}

// A04 (docs/Effects.md): soft particles, distortion, lighting, sorting, the support report.
void testParticleFeatures(const fs::path& content) {
    Effects effects(nullptr);
    effects.setContentFolder(content);
    const glm::mat4 view = glm::lookAt(glm::vec3(0, 1, 8), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
    const glm::mat4 projection = perspectiveReverseZ(glm::radians(60.0f), 16.0f / 9.0f, 0.1f);

    // The support report, from the decoded nodes.
    const EffectInfo haze = effects.info("effects/heat-haze.efkefc");
    check(haze.loaded && haze.nodes == 1 && haze.features.size() == 1, "heat-haze report");
    check(
        haze.features[0].feature == "sprite (distortion)" && haze.features[0].status == "supported" &&
            haze.features[0].setting == "particle_distortion",
        "heat-haze's distortion isn't reported supported");
    const EffectInfo soft = effects.info("effects/soft-alpha.efkefc");
    check(
        std::count_if(
            soft.features.begin(), soft.features.end(),
            [](const EffectFeature& f) { return f.feature == "soft particles" && f.setting == "soft_particles"; }) == 2,
        "soft-alpha's two soft nodes aren't reported");
    check(effects.validate("effects/soft-alpha.efkefc").empty(), "soft-alpha has problems");
    // Flipbook motion vectors (Effekseer patch 0001): reported supported with its setting
    // and strength; asked for without a texture, a warning that it's cross-faded.
    const EffectInfo motion = effects.info("effects/flipbook-motion.efkefc");
    check(
        std::any_of(
            motion.features.begin(), motion.features.end(),
            [](const EffectFeature& f) {
                return f.feature == "flipbook motion vectors" && f.status == "supported" &&
                       f.setting == "particle_motion_vectors" && f.detail.find("1 cells") != std::string::npos;
            }),
        "flipbook-motion's motion vectors aren't reported");
    check(effects.validate("effects/flipbook-motion.efkefc").empty(), "flipbook-motion has problems");
    check(effects.validate("effects/flipbook-lerp.efkefc").empty(), "flipbook-lerp has problems");
    const std::vector<EffectProblem> missing = effects.validate("effects/flipbook-motion-missing.efkefc");
    check(
        missing.size() == 1 && missing[0].warning &&
            missing[0].message.find("no motion vector texture") != std::string::npos,
        "motion vectors without a texture aren't a warning");
    // Effekseer's own distortion example (made in its editor; no textures here): its third
    // node, a ring, is a distortion one.
    const EffectInfo upstream = effects.info("effects/upstream/distortion.efk");
    check(upstream.loaded && upstream.nodes >= 4, "Effekseer's distortion example didn't load");
    check(
        std::any_of(
            upstream.features.begin(), upstream.features.end(),
            [](const EffectFeature& f) {
                return f.node == "2" && f.feature == "ring (distortion)" && f.status == "supported";
            }),
        "Effekseer's distortion ring isn't reported");

    World world;
    auto show = [&](const char* file, glm::vec3 at, ParticleEffect pe = {}) {
        const Entity e = world.create();
        world.add<Transform>(e, {at});
        pe.effect = file;
        world.add<ParticleEffect>(e, pe);
        return e;
    };
    auto frame = [&] {
        run(effects, world, 3);
        return effects.build(view, projection);
    };

    // Distortion batches carry their flag, strength and a tangent; lit ones their flag.
    Entity e = show("effects/heat-haze.efkefc", {0, 1, 0});
    ParticleDrawList list = frame();
    checkList(list, "heat-haze");
    const ParticleBatch* d = firstBatch(list, kParticleDistortion);
    check(d && std::abs(d->distortion - 0.25f) < 1e-6f && list.batches.size() == 1, "heat-haze's distortion batch");
    for (const ParticleVertex& v : list.vertices) check(v.tangent != 0, "a distortion vertex has no tangent");
    world.destroy(e);
    e = show("effects/lit-smoke.efkefc", {0, 1, 0});
    list = frame();
    check(firstBatch(list, kParticleLit) && list.batches.size() == 1, "lit-smoke isn't lit");
    world.destroy(e);

    // A flipbook with motion vectors: blended, with its strength in uv (a cell is half the
    // texture wide). No renderer here, so no texture, so no motion flag: a cross-fade.
    e = show("effects/flipbook-motion.efkefc", {0, 1, 0});
    list = frame();
    const ParticleBatch* f = firstBatch(list, kParticleFlipbookBlend);
    check(f && f->motionScale == glm::vec2(0.5f, 1.0f), "flipbook-motion's motion scale isn't a cell");
    check(f && !(f->flags & kParticleFlipbookMotion), "motion vectors flagged without a texture");
    world.destroy(e);

    // UV distortion (PT2): reported supported under particle_detail, and its uvs reach the
    // vertices (Effekseer's advanced layout), covering the card like the colour's. No
    // renderer here, so no texture, so no flag: drawn plain.
    const EffectInfo waves = effects.info("effects/uv-distortion.efkefc");
    check(
        std::any_of(
            waves.features.begin(), waves.features.end(),
            [](const EffectFeature& f) {
                return f.feature == "UV distortion" && f.status == "supported" && f.setting == "particle_detail";
            }),
        "uv-distortion's UV distortion isn't reported supported");
    check(effects.validate("effects/uv-distortion.efkefc").empty(), "uv-distortion has problems");
    e = show("effects/uv-distortion.efkefc", {0, 1, 0});
    list = frame();
    checkList(list, "uv-distortion");
    check(
        list.vertices.size() == 4 && !firstBatch(list, kParticleUVDistortion), "uv-distortion flagged with no texture");
    for (const ParticleVertex& v : list.vertices)
        check(v.distortionUV == v.uv, "the UV distortion uv isn't the colour uv on a plain card");
    world.destroy(e);

    // Blend texture (PT2): flagged with its mode (Effekseer draws it even with white).
    e = show("effects/blend-texture.efkefc", {0, 1, 0});
    list = frame();
    const ParticleBatch* bt = firstBatch(list, kParticleBlendTexture);
    check(bt && bt->blendMode == ParticleTextureBlend::Alpha, "blend-texture's blend batch");
    for (const ParticleVertex& v : list.vertices) check(v.blendUV == v.uv, "the blend uv isn't the colour uv");
    world.destroy(e);
    const EffectInfo blendInfo = effects.info("effects/blend-texture.efkefc");
    check(
        std::any_of(
            blendInfo.features.begin(), blendInfo.features.end(),
            [](const EffectFeature& f) { return f.feature == "blend texture" && f.status == "supported"; }),
        "blend-texture isn't reported supported");

    // Falloff (PT2): model particles only. A sphere model's triangles, flagged with the
    // node's colours (linear), power and mode; the plain one isn't.
    e = show("effects/falloff.efkefc", {0, 1, 0});
    list = frame();
    checkList(list, "falloff");
    const ParticleBatch* fo = firstBatch(list, kParticleFalloff);
    check(list.indices.size() == 16 * 32 * 2 * 3, "falloff's sphere isn't 1024 triangles");
    check(
        fo && fo->falloffMode == ParticleFalloffBlend::Add && fo->falloffPower == 2.0f &&
            fo->falloffBegin == glm::vec4(0, 0, 0, 1) && std::abs(fo->falloffEnd.y - 0.6038f) < 0.01f &&
            fo->falloffEnd.z == 1.0f,
        "falloff's batch");
    world.destroy(e);
    e = show("effects/falloff-plain.efkefc", {0, 1, 0});
    list = frame();
    check(!list.batches.empty() && !firstBatch(list, kParticleFalloff), "falloff-plain flagged falloff");
    world.destroy(e);
    const EffectInfo falloffInfo = effects.info("effects/falloff.efkefc");
    check(
        std::any_of(
            falloffInfo.features.begin(), falloffInfo.features.end(),
            [](const EffectFeature& f) {
                return f.feature == "falloff" && f.status == "supported" && f.setting == "particle_detail";
            }),
        "falloff isn't reported supported");
    check(effects.validate("effects/falloff.efkefc").empty(), "falloff has problems");

    // Soft distances: the effect's own, or ParticleEffect's soft_distance (0 turns it off).
    e = show("effects/soft-alpha.efkefc", {0, 0, 0});
    list = frame();
    check(
        !list.batches.empty() && list.batches[0].softDistance == 1.0f && list.batches[0].softNear == 0.0f,
        "soft-alpha's soft distance isn't 1 m");
    world.get<ParticleEffect>(e)->softDistance = 0.0f;
    list = frame();
    check(!list.batches.empty() && list.batches[0].softDistance == 0.0f, "soft_distance 0 didn't turn the fade off");
    world.get<ParticleEffect>(e)->softDistance = 0.4f;
    list = frame();
    check(!list.batches.empty() && list.batches[0].softDistance == 0.4f, "soft_distance 0.4 didn't replace it");
    world.destroy(e);
    e = show("effects/soft-near.efkefc", {0, 0, 0});
    list = frame();
    check(
        !list.batches.empty() && list.batches[0].softNear == 2.0f && list.batches[0].softNearOffset == 0.5f,
        "soft-near's near fade isn't 2 m from 0.5 m");
    world.destroy(e);

    // Sorting: two effects come back to front whatever order they're in.
    const Entity nearFx = show("effects/soft-add.efkefc", {0, 0, 4});
    const Entity farFx = show("effects/soft-alpha.efkefc", {0, 0, -6});
    list = frame();
    check(
        list.batches.size() >= 2 && list.batches.front().blend == ParticleBlend::Alpha &&
            list.batches.back().blend == ParticleBlend::Add && list.batches.front().depth > list.batches.back().depth,
        "effects aren't drawn back to front");
    world.destroy(nearFx);
    world.destroy(farFx);
    // Sorted whole, an effect keeps the order its parts were made in (the near alpha puff,
    // then the far glow); sorted in parts, the far glow goes first.
    e = show("effects/two-layers.efkefc", {0, 0, 0});
    list = frame();
    check(
        list.batches.size() == 2 && list.batches[0].blend == ParticleBlend::Alpha &&
            list.batches[1].blend == ParticleBlend::Add && list.batches[0].depth == list.batches[1].depth,
        "two-layers sorted whole lost its order");
    world.get<ParticleEffect>(e)->sorting = ParticleEffect::Sorting::Parts;
    list = frame();
    checkList(list, "two-layers in parts");
    check(
        list.batches.size() == 2 && list.batches[0].blend == ParticleBlend::Add &&
            list.batches[1].blend == ParticleBlend::Alpha && list.batches[0].depth > list.batches[1].depth,
        "two-layers sorted in parts didn't put the far glow first");
    world.destroy(e);

    // Per-particle sorting (PT3): two crossing sheets of alpha sprites, one batch. Sorted
    // whole, the indices are exactly the order they were made in (each quad's vertices
    // after the last's); per_particle, the quads' middles go far to near, from in front and
    // from the side.
    e = show("effects/crossing-sheets.efkefc", {0, 1, 0});
    list = frame();
    checkList(list, "crossing-sheets");
    check(list.batches.size() == 1 && list.indices.size() == 12 * 6, "crossing-sheets isn't one batch of 12 quads");
    bool made = true;
    for (size_t q = 1; q < list.indices.size() / 6; ++q)
        made = made && list.indices[q * 6 + 2] == list.indices[(q - 1) * 6 + 2] + 4;
    check(made, "sorted whole, crossing-sheets' quads aren't in the order they were made");
    check(effects.stats().sortedParticles == 0, "sorted whole, crossing-sheets was sorted per particle");
    world.get<ParticleEffect>(e)->sorting = ParticleEffect::Sorting::PerParticle;
    frame();   // the component's change reaches the running effect
    for (const glm::vec3 eye : {glm::vec3(0, 2, 8), glm::vec3(8, 2, 1), glm::vec3(-3, 1.5, -6)}) {
        const glm::mat4 v = glm::lookAt(eye, glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
        const glm::vec3 front = glm::normalize(glm::vec3(0, 1, 0) - eye);
        list = effects.build(v, projection);
        checkList(list, "crossing-sheets per particle");
        float last = std::numeric_limits<float>::max();
        bool ordered = list.indices.size() == 12 * 6;
        for (size_t q = 0; q < list.indices.size() / 6; ++q) {
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (size_t k = q * 6; k < q * 6 + 6; ++k) {
                lo = glm::min(lo, list.vertices[list.indices[k]].position);
                hi = glm::max(hi, list.vertices[list.indices[k]].position);
            }
            const float d = glm::dot((lo + hi) * 0.5f - eye, front);
            ordered = ordered && d <= last + 1e-3f;
            last = d;
        }
        check(ordered, "per_particle didn't put crossing-sheets' quads far to near");
        check(effects.stats().sortedParticles == 12, "per_particle didn't count 12 sorted particles");
    }
    world.destroy(e);
    check(effects.info("effects/crossing-sheets.efkefc").sortableNodes == 12, "crossing-sheets' sortable nodes");
    check(effects.info("effects/two-layers.efkefc").sortableNodes == 1, "two-layers' glow is additive: one sortable");
}

}   // namespace

int main(int argc, char** argv) {
    try {
        check(argc > 1, "usage: effects_test <source dir>");
        const fs::path source = argv[1];
        const fs::path content = fs::temp_directory_path() / "shockwave_effects_test";
        fs::remove_all(content);
        fs::create_directories(content);
        fs::copy(source / "Games/Sample/Content/Effects", content / "Effects", fs::copy_options::recursive);

        registerEffectsComponents();
        const ComponentInfo* info = findComponent("ParticleEffect");
        check(info && info->fields.size() == 11, "ParticleEffect isn't registered with its 11 fields");

        Effects effects(nullptr);
        effects.setContentFolder(content);
        const std::vector<std::string> firefight = {
            "Effects/firefight-grenade.efkefc", "Effects/firefight-impact.efkefc", "Effects/firefight-rifle.efkefc",
            "Effects/firefight-smoke.efkefc"};
        // The effect library (PT5, Effects/Library), then the sample's own, sorted.
        std::vector<std::string> files;
        for (const auto& entry : fs::directory_iterator(content / "Effects/Library"))
            if (entry.path().extension() == ".efkefc")
                files.push_back("Effects/Library/" + entry.path().filename().string());
        std::sort(files.begin(), files.end());
        check(files.size() == 21, "the sample doesn't have the effect library");
        files.insert(files.end(), firefight.begin(), firefight.end());
        files.push_back("Effects/laser.efkefc");
        check(effects.effectFiles() == files, "effectFiles");

        // Loading: the sample is clean; mistakes are reported, not thrown.
        for (const EffectProblem& p : effects.validate("Effects/laser.efkefc"))
            check(p.warning, "laser.efkefc: " + p.message);
        check(!effects.validate("Effects/missing.efkefc").empty(), "a missing file isn't reported");
        check(!effects.validate("").empty(), "an empty path isn't reported");
        check(!effects.validate("Effects/old.efkproj").empty(), "an .efkproj isn't reported");
        const float duration = effects.duration("Effects/laser.efkefc");
        check(duration > 0.5f && duration < 30.0f, "laser duration " + std::to_string(duration));

        // The particle stress test's effects (written by Tools/MakeParticleStress.py, not the
        // Effekseer editor) load cleanly, run until stopped and build valid triangles.
        {
            World fight;
            for (const std::string& file : firefight) {
                check(effects.validate(file).empty(), file + " has problems");
                check(effects.duration(file) < 0.0f, file + " should run until stopped");
                const Entity rifle = fight.create();
                fight.add<Transform>(rifle, {glm::vec3(0, 1, 0)});
                fight.add<ParticleEffect>(rifle, {file});
            }
            run(effects, fight, 300);   // past every first-shot delay
            const ParticleDrawList list = effects.build(
                glm::lookAt(glm::vec3(0, 3, 10), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0)),
                perspectiveReverseZ(glm::radians(60.0f), 16.0f / 9.0f, 0.1f));
            checkList(list, "firefight");
            check(effects.stats().particles > 100 && !list.batches.empty(), "the firefight made too few particles");
            std::cout << "firefight: " << effects.stats().particles << " particles, " << list.batches.size()
                      << " batches\n";
            fight.each<ParticleEffect>([&](Entity entity, ParticleEffect&) {
                check(effects.particleCount(entity) > 0, "a firefight effect made no particles");
            });
            effects.restart();   // forget this world's effects
        }

        // A ParticleEffect plays at its entity and follows it.
        World world;
        const Entity e = world.create();
        world.add<Transform>(e, {glm::vec3(0, 1, 0)});
        world.add<ParticleEffect>(e, {"Effects/laser.efkefc"});
        run(effects, world, 30);
        check(effects.handleOf(e) >= 0, "the entity's effect isn't running");
        check(effects.particleCount(e) > 0, "no particles after half a second");

        const glm::mat4 view = glm::lookAt(glm::vec3(0, 2, 8), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
        const glm::mat4 projection = perspectiveReverseZ(glm::radians(60.0f), 16.0f / 9.0f, 0.1f);
        const ParticleDrawList list = effects.build(view, projection);
        checkList(list, "laser");
        check(!list.batches.empty() && !list.vertices.empty(), "the laser built no triangles");
        glm::vec3 centre(0.0f);
        for (const ParticleVertex& v : list.vertices) centre += v.position;
        centre /= static_cast<float>(list.vertices.size());
        const EffectsStats stats = effects.stats();
        std::cout << "laser: " << stats.particles << " particles, " << stats.batches << " batches, " << stats.vertices
                  << " vertices, " << stats.updateMs << " ms update, " << stats.buildMs << " ms build\n";

        // Moving the entity moves the effect (particles already let go of stay put).
        world.get<Transform>(e)->position = glm::vec3(50, 1, 0);
        run(effects, world, 2);
        glm::vec3 moved(0.0f);
        // Looking at where it went: off screen it wouldn't be built (PT6).
        const ParticleDrawList list2 =
            effects.build(glm::lookAt(glm::vec3(25, 2, 30), glm::vec3(25, 1, 0), glm::vec3(0, 1, 0)), projection);
        for (const ParticleVertex& v : list2.vertices) moved += v.position;
        moved /= static_cast<float>(std::max<size_t>(list2.vertices.size(), 1));
        check(moved.x > centre.x + 5.0f, "the effect didn't follow its entity");

        // Turning playing off lets it finish; a looping effect restarts, a one-time one doesn't.
        world.get<ParticleEffect>(e)->playing = false;
        run(effects, world, static_cast<int>(duration * 60.0f) + 120);
        check(effects.handleOf(e) < 0 && effects.particleCount(e) == 0, "stopping didn't finish the effect");
        world.get<ParticleEffect>(e)->playing = true;
        world.get<ParticleEffect>(e)->loop = false;
        run(effects, world, 2);
        check(effects.handleOf(e) >= 0, "turning playing on didn't start it again");
        run(effects, world, static_cast<int>(duration * 60.0f) + 120);
        check(effects.handleOf(e) < 0, "a non-looping effect started again");
        effects.restart(e);
        run(effects, world, 2);
        check(effects.handleOf(e) >= 0, "restart(entity) didn't start it");
        world.get<ParticleEffect>(e)->loop = true;
        run(effects, world, static_cast<int>(duration * 60.0f) + 120);
        check(effects.handleOf(e) >= 0, "a looping effect didn't start again");

        // Removing the component removes the effect.
        world.remove<ParticleEffect>(e);
        run(effects, world, 1);
        check(effects.handleOf(e) < 0, "the effect outlived its component");

        // PT6: culling, max distance, the budget and particle_quality.
        {
            World none;
            const glm::mat4 lookAtIt = glm::lookAt(glm::vec3(0, 2, 8), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
            const glm::mat4 lookAway = glm::lookAt(glm::vec3(0, 2, 8), glm::vec3(0, 2, 20), glm::vec3(0, 1, 0));
            auto at = [](float x, float y, float z) { return glm::translate(glm::mat4(1.0f), glm::vec3(x, y, z)); };
            Effects a(nullptr);
            a.setContentFolder(content);
            // Behind the camera: no vertices, and it still runs (it ends on time).
            const std::string flesh = "Effects/Library/impact_flesh.efkefc";
            const Effects::Handle shot = a.play(flesh, at(0, 1, 0));
            run(a, none, 2);
            check(!a.build(lookAtIt, projection).vertices.empty(), "impact_flesh built nothing on screen");
            run(a, none, 2);
            const ParticleDrawList away = a.build(lookAway, projection);
            check(away.vertices.empty() && a.stats().culled == 1, "an effect behind the camera was built");
            for (int i = 0; i < 90 && a.exists(shot); ++i) {
                run(a, none, 1);
                a.build(lookAway, projection);
            }
            check(!a.exists(shot), "an effect off screen stopped running: it outlived its 0.5 s");
            // Beyond max distance a one-shot isn't started; particle_quality shortens it.
            Effects::PlayOptions near;
            near.maxDistance = 20.0f;
            check(a.play(flesh, at(0, 1, -40), near) == -1, "a one-shot beyond its max distance started");
            a.build(lookAtIt, projection);
            check(a.stats().culledFar == 1, "the far one-shot isn't counted");
            const Effects::Handle mid = a.play(flesh, at(0, 1, -7), near);   // 15 m away
            check(mid >= 0, "a one-shot within its max distance didn't start");
            a.setQuality(ParticleQuality::Low);   // 20 m * 0.6 = 12 m
            check(a.play(flesh, at(0, 1, -7), near) == -1, "particle_quality low didn't shorten the distance");
            a.stop(mid, true);
            // An entity's effect beyond its distance waits, starts when near, pauses when far.
            a.setQuality(ParticleQuality::High);
            World w;
            const Entity fx = w.create();
            w.add<Transform>(fx, {glm::vec3(0, 1, -40)});
            ParticleEffect far{"Effects/Library/fire_small.efkefc"};
            far.maxDistance = 20.0f;
            w.add<ParticleEffect>(fx, far);
            run(a, w, 3);
            check(a.handleOf(fx) < 0, "an entity effect beyond its max distance started");
            w.get<Transform>(fx)->position = glm::vec3(0, 1, 0);
            run(a, w, 30);
            check(a.handleOf(fx) >= 0 && !a.build(lookAtIt, projection).vertices.empty(), "it didn't start when near");
            w.get<Transform>(fx)->position = glm::vec3(0, 1, -40);
            run(a, w, 2);
            check(
                a.handleOf(fx) >= 0 && a.build(lookAtIt, projection).vertices.empty() && a.stats().culledFar == 1,
                "a running effect beyond its max distance wasn't paused and hidden");
        }
        {
            // The budget: a small pool filled with background explosions refuses priority 0
            // and 1; an important one still plays, stopping the oldest background one.
            World none;
            Effects small(nullptr, 1000);
            small.setContentFolder(content);
            check(small.maxParticles() == 1000, "max_particles isn't the pool");
            Effects::PlayOptions background;
            background.priority = 0;
            std::vector<Effects::Handle> fills;
            for (int i = 0; i < 4; ++i)
                fills.push_back(small.play(
                    "Effects/Library/explosion_large.efkefc", glm::translate(glm::mat4(1.0f), glm::vec3(i, 1, 0)),
                    background));
            check(std::count(fills.begin(), fills.end(), -1) == 0, "an empty pool refused a background effect");
            // Up to the frame it's 95% full (the next update would start stopping).
            for (int i = 0; i < 60 && small.stats().particles < 950; ++i) run(small, none, 1);
            std::cout << "pool: " << small.stats().particles << " of 1000\n";
            check(small.stats().particles >= 950, "the explosions didn't fill the pool");
            const uint64_t refused = small.stats().refused;
            check(
                small.play("Effects/Library/impact_flesh.efkefc", glm::mat4(1.0f), background) == -1 &&
                    small.play("Effects/Library/impact_flesh.efkefc", glm::mat4(1.0f)) == -1 &&
                    small.stats().refused == refused + 2,
                "a full pool played a background or normal effect");
            const uint64_t stopped = small.stats().stoppedForBudget;
            Effects::PlayOptions important;
            important.priority = 2;
            check(
                small.play("Effects/Library/impact_flesh.efkefc", glm::mat4(1.0f), important) >= 0,
                "an important effect didn't play in a full pool");
            check(small.stats().stoppedForBudget == stopped + 1, "it didn't stop the oldest background effect");
            run(small, none, 1);
            check(small.stats().stoppedForBudget == stopped + 2, "a nearly full pool didn't stop the next one itself");
        }
        {
            // particle_quality high with the default fields: what's on screen is built exactly
            // as before culling (a fresh Effects, never culled, builds the same bytes).
            const glm::mat4 v = glm::lookAt(glm::vec3(0, 3, 10), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
            auto fight = [&](World& w) {
                for (const std::string& file : firefight) {
                    const Entity f = w.create();
                    w.add<Transform>(f, {glm::vec3(0, 1, 0)});
                    w.add<ParticleEffect>(f, {file});
                }
            };
            // Effekseer draws from the shared rand(): run one after the other from one seed.
            World w1, w2;
            fight(w1);
            fight(w2);
            Effects once(nullptr), every(nullptr);
            once.setContentFolder(content);
            every.setContentFolder(content);
            std::srand(7);
            for (int i = 0; i < 120; ++i) once.update(w1, 1.0 / 60.0);
            std::srand(7);
            for (int i = 0; i < 120; ++i) {
                every.update(w2, 1.0 / 60.0);
                every.build(v, projection);   // measures bounds and culls every frame
            }
            const ParticleDrawList l1 = once.build(v, projection), l2 = every.build(v, projection);
            check(every.quality() == ParticleQuality::High && every.stats().culled == 0, "the firefight was culled");
            check(
                l1.vertices.size() == l2.vertices.size() && l1.indices.size() == l2.indices.size() &&
                    l1.batches.size() == l2.batches.size() && !l1.vertices.empty() &&
                    std::memcmp(l1.vertices.data(), l2.vertices.data(), l1.vertices.size_bytes()) == 0 &&
                    std::memcmp(l1.indices.data(), l2.indices.data(), l1.indices.size_bytes()) == 0,
                "culling changed what's built on screen");
        }

        {
            // PT7: GPU sprites. The same firefight built both ways, from one seed: each sprite,
            // expanded on the CPU, is the quad the triangle path makes (positions within 1e-4,
            // everything else equal).
            const glm::mat4 v = glm::lookAt(glm::vec3(1, 3, 10), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
            auto fight = [&](World& w) {
                for (const std::string& file : firefight) {
                    const Entity f = w.create();
                    w.add<Transform>(f, {glm::vec3(0, 1, 0)});
                    w.add<ParticleEffect>(f, {file});
                }
            };
            World w1, w2;
            fight(w1);
            fight(w2);
            Effects tri(nullptr), spr(nullptr);
            tri.setContentFolder(content);
            spr.setContentFolder(content);
            spr.setGpuSprites(true);
            std::srand(11);
            for (int i = 0; i < 90; ++i) tri.update(w1, 1.0 / 60.0);
            std::srand(11);
            for (int i = 0; i < 90; ++i) spr.update(w2, 1.0 / 60.0);
            const ParticleDrawList a = tri.build(v, projection), b = spr.build(v, projection);
            std::cout << "gpu sprites: " << b.sprites.size() << " sprites, " << b.vertices.size()
                      << " vertices left of " << a.vertices.size() << "\n";
            check(a.sprites.empty() && !b.sprites.empty(), "no sprites with GPU sprites off, some with it on");
            check(a.batches.size() == b.batches.size(), "the same batches either way");
            size_t compared = 0;
            float worst = 0.0f;
            bool same = true;
            for (size_t k = 0; k < a.batches.size() && k < b.batches.size(); ++k) {
                const ParticleBatch &ta = a.batches[k], &sb = b.batches[k];
                if (sb.spriteCount == 0) continue;
                same = same && ta.indexCount == sb.spriteCount * 6 && ta.texture.id == sb.texture.id &&
                       ta.blend == sb.blend && ta.flags == sb.flags;
                for (uint32_t s = 0; s < sb.spriteCount && ta.indexCount == sb.spriteCount * 6; ++s) {
                    ParticleVertex quad[4];
                    expandParticleSprite(b.sprites[sb.firstSprite + s], b.view, quad);
                    const uint32_t base = a.indices[ta.firstIndex + s * 6 + 2];   // the quad's lower left
                    for (int c = 0; c < 4; ++c) {
                        const ParticleVertex& want = a.vertices[base + c];
                        worst = std::max(worst, glm::length(quad[c].position - want.position));
                        same = same && quad[c].uv == want.uv && quad[c].nextUV == want.nextUV &&
                               quad[c].color == want.color && quad[c].params == want.params &&
                               quad[c].normal == want.normal && quad[c].tangent == want.tangent &&
                               quad[c].alphaUV == want.alphaUV;
                    }
                    ++compared;
                }
            }
            std::cout << "gpu sprites: " << compared << " compared, worst position " << worst << " m\n";
            check(compared > 0 && same, "an expanded sprite differs from the triangle path's quad");
            check(worst < 1e-4f, "an expanded sprite's corner is more than 1e-4 m from the triangle path's");
            check(spr.stats().sprites == b.sprites.size(), "stats count the sprites");
        }

        // One-shots and EffectsWorld.
        {
            EffectsWorld game(world, &effects);
            const auto shot = game.play("Effects/laser.efkefc", glm::vec3(0, 0, -3));
            check(shot >= 0 && game.playing(shot), "one-shot didn't play");
            check(game.move(shot, glm::vec3(1, 0, -3)) && game.setSpeed(shot, 2.0f), "one-shot control failed");
            check(game.play("Effects/missing.efkefc", glm::vec3(0)) < 0, "a missing effect played");
            check(!game.stop(-1) && !game.trigger(-1, 0), "an unknown handle did something");
            run(effects, world, 10);
            check(game.particleCount() > 0, "one-shot made no particles");
            checkList(effects.build(view, projection), "one-shot");

            const Entity ship = world.create();
            world.add<Transform>(ship, {});
            world.add<ParticleEffect>(ship, {"Effects/laser.efkefc", false});
            run(effects, world, 2);
            check(effects.handleOf(ship) < 0, "a ParticleEffect with playing off started");
            check(game.play(ship) && world.get<ParticleEffect>(ship)->playing, "game.effects().play(entity)");
            run(effects, world, 2);
            check(effects.handleOf(ship) >= 0, "play(entity) didn't start it");
            check(game.stop(ship, true), "stop(entity)");
            run(effects, world, 2);
            check(effects.handleOf(ship) < 0, "stop(entity, immediately) left it running");
        }
        run(effects, world, 2);
        effects.build(view, projection);
        check(effects.stats().playing == 0, "one-shots outlived their EffectsWorld");

        // Hot reload: a changed texture reloads the effect and running ones start again.
        const Entity again = world.create();
        world.add<Transform>(again, {});
        world.add<ParticleEffect>(again, {"Effects/laser.efkefc"});
        run(effects, world, 5);
        const auto before = effects.handleOf(again);
        touch(content / "Effects/Texture/Particle01.png", 5);
        run(effects, world, 40);
        check(effects.handleOf(again) >= 0 && effects.handleOf(again) != before, "a texture change didn't reload");

        // Off: nothing simulates or draws.
        effects.setEnabled(false);
        run(effects, world, 2);
        check(effects.build(view, projection).batches.empty(), "disabled effects still draw");

        fs::remove_all(content);
        testParticleFeatures(source / "Tests/fixtures/graphics/Content");
        std::cout << "effects test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "effects test failed: " << e.what() << "\n";
        return 1;
    }
}
