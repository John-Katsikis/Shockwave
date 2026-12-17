#pragma once

// SequenceWorld's insides, shared by its .cpp files and the tests' helpers.

#include <Engine/Components.h>
#include <Engine/World.h>
#include <Sequencer/Sequence.h>
#include <Sequencer/SequenceWorld.h>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec4.hpp>

#include <memory>
#include <string>
#include <vector>

namespace shockwave {

class Assets;

// A .swsequence read once and made ready to play: every key's value is parsed into a
// component in a scratch world, so nothing is parsed while it plays.
struct SequenceWorld::Compiled {
    SequenceData data;
    World scratch;
    struct Key {
        float time = 0;
        SequenceInterp interp = SequenceInterp::Linear;
        Entity scratch;
        glm::vec4 numbers{0.0f};
        glm::quat rotation{1, 0, 0, 0};
    };
    struct Track {
        std::string component;
        Field field;
        int binding = -1;   // index into data.bindings
        std::vector<Key> keys;
    };
    std::vector<Track> tracks;
    std::vector<SequenceEvent> events;   // by time
};

// One playing sequence.
struct SequenceWorld::Instance {
    Entity player;
    std::shared_ptr<const Compiled> sequence;
    std::vector<Entity> bound;   // by binding
    std::vector<Entity> spawned;   // destroyed when it ends
    std::vector<const ComponentInfo*> infos;   // by track
    float time = 0;
    size_t nextEvent = 0;
    bool skipping = false;
    std::vector<uint64_t> voices;   // sounds it started, so stop and skip can stop them
    int cameraCue = -1;   // the camera line in force (index into data.cameras), -1: none yet
};

// A camera's view in world space, without scale.
struct SequencePose {
    glm::vec3 position{0.0f};
    glm::quat rotation{1, 0, 0, 0};
    float fov = 60.0f;
};
SequencePose sequencePoseOf(const World& world, Entity camera);

// The letterbox (0..1) a sequence asks for at `time`.
float letterboxAt(const SequenceData& data, float time);
// The camera line in force at `time`, or -1.
int cameraCueAt(const SequenceData& data, float time);

std::shared_ptr<const SequenceWorld::Compiled>
compileSequence(SequenceData data, const Assets* assets, std::vector<std::string>& warnings);

// Writes a track's value at time `to` (the last write was at `from`) into the target.
void writeTrack(
    World& world, Entity target, const ComponentInfo& info, const SequenceWorld::Compiled& compiled,
    const SequenceWorld::Compiled::Track& track, float from, float to);

}   // namespace shockwave
