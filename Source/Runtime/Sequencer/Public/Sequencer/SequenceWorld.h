#pragma once

// Plays sequences (Sequence.h) during Play: a SequencePlayer entity per sequence,
// advanced on the fixed tick by SequenceWorld, which PlaySession owns (game.sequences()).
// A sequence writes component fields and fires named events; it never calls game code.
// Offline and host only: on a network client it plays locally and isn't synchronised.
// docs/Sequences.md.

#include <Engine/Subsystem.h>
#include <Engine/World.h>
#include <Sequencer/Sequence.h>

#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace shockwave {

class Assets;

// Plays a .swsequence in this scene. One entity per sequence.
struct SequencePlayer {
    std::string sequence;   // Content path
    bool playOnStart = false;
    bool loop = false;
    bool skippable = true;
    bool lockInput = true;   // gameplay input stops while it plays (CN3)
    // State. Saved, so a save made mid-sequence resumes there:
    bool playing = false;
    int tick = 0;   // fixed ticks since it started
};

// On an entity a sequence spawned (bind ... spawn), so a save made mid-sequence finds it
// again after loading. Destroyed with it when the sequence ends.
struct SequenceSpawned {
    Entity player;
    std::string alias;
};

// Registers SequencePlayer and SequenceSpawned (and the asset reader for .swsequence).
void registerSequencerComponents();

class SequenceWorld final : public Subsystem {
public:
    SequenceWorld(World& world, const Assets* assets);
    ~SequenceWorld() override;
    SequenceWorld(const SequenceWorld&) = delete;
    SequenceWorld& operator=(const SequenceWorld&) = delete;

    // One fixed tick: starts playOnStart players, advances every playing one by dt and
    // writes its fields. PlaySession calls it after storing previous transforms.
    void fixedTick(double dt);
    bool play(Entity player);   // from the start
    bool stop(Entity player);   // stops where it is; fields keep their values
    bool skip(Entity player);   // jumps to the end: applies final values, fires remaining events
    bool playing(Entity player) const;
    float time(Entity player) const;   // seconds since it started
    float duration(Entity player) const;   // 0 when the file can't be read

    // Events that fired during the last fixedTick (or play/skip call), in time order.
    struct Fired {
        Entity player;
        std::string name;
    };
    std::span<const Fired> events() const { return m_fired; }

    // The world was replaced (a save was loaded): forget what's playing and pick up each
    // player from its saved tick on the next fixedTick.
    void afterLoad();
    // Forget cached files, so changed ones are read again on the next play.
    void reloadFiles();

    // The fixed step the sequences advance by: the last fixedTick's dt (1/60 before any).
    double fixedDt() const { return m_dt; }

    // Problems met while playing (an unknown binding, a missing file), once per start.
    const std::vector<std::string>& warnings() const { return m_warnings; }

    struct Compiled;
    struct Instance;

private:
    std::shared_ptr<const Compiled> load(const std::string& path);
    Instance* instanceFor(Entity player, bool create);
    bool begin(Entity player, SequencePlayer& component, int tick);
    void advance(Entity player, SequencePlayer& component, Instance& instance, int tick, bool fireEvents);
    void finish(Entity player, SequencePlayer& component, Instance& instance);
    void evaluate(Instance& instance, float from, float to, bool fireEvents, Entity player);
    void warn(std::string message);
    // What a sequence does besides writing fields (cameras, sound, input): SequencePresentation.cpp.
    void onBegin(Entity player, const SequencePlayer& component, Instance& instance, bool fromStart);
    void onEvaluate(Entity player, Instance& instance, float from, float to);
    void onEnd(Entity player, Instance& instance);

    World& m_world;
    const Assets* m_assets;
    double m_dt = 1.0 / 60.0;
    std::unordered_map<std::string, std::shared_ptr<const Compiled>> m_files;
    std::unordered_map<uint32_t, std::unique_ptr<Instance>> m_instances;   // by player entity index
    std::unordered_set<uint32_t> m_started;   // playOnStart players already started, by entity index
    std::vector<Fired> m_fired;
    std::vector<std::string> m_warnings;
};

}   // namespace shockwave
