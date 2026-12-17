#pragma once

// Sequences: .swsequence text files that animate component fields over time during Play,
// fire named events, cut and blend between cameras, and play voice lines with subtitles.
// A SequencePlayer component plays one (SequenceWorld.h). Format: docs/Sequences.md.
//
//     swsequence 1
//     duration 12.5
//     bind hero entity "Hero"
//     track hero Transform.position
//       key 0 0 0 0
//       key 2.5 4 0 0 smooth
//     event 4.0 door_open
//     camera 0 camA
//     camera 5 camB blend 1.5
//     audio 1.2 "Audio/VO/intro_01.ogg" category voice on hero subtitle seq.intro.line1 for 3.5

#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <glm/vec3.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class Assets;
struct ComponentInfo;
struct Field;

inline constexpr float kSequenceMaxDuration = 3600.0f;
inline constexpr size_t kSequenceMaxBindings = 64;
inline constexpr size_t kSequenceMaxTracks = 256;
inline constexpr size_t kSequenceMaxKeys = 4096;   // over all tracks

struct SequenceBinding {
    enum class Kind { Entity, Spawn };
    std::string alias;
    Kind kind = Kind::Entity;
    std::string target;   // the entity's Name, or the prefab's Content path
    bool hasAt = false;   // spawn: placed at `at`; otherwise the prefab's own Transform
    glm::vec3 at{0.0f};
    int line = 0;
};

// How the value moves from the previous key to this one. Default: linear for Float, Vec2,
// Vec3, Color and Rotation fields, step for everything else.
enum class SequenceInterp { Default, Step, Linear, Smooth };

struct SequenceKey {
    float time = 0;
    std::string value;   // as a scene file writes the field ("4 0 0", "\"Walk\"", "false")
    SequenceInterp interp = SequenceInterp::Default;
    int line = 0;
};

struct SequenceTrack {
    std::string alias;
    std::string component;   // "Transform"
    std::string field;   // "position"
    std::vector<SequenceKey> keys;   // times strictly increasing, within 0..duration
    int line = 0;
};

struct SequenceEvent {
    float time = 0;
    std::string name;
    int line = 0;
};

// camera <time> <alias|none> [blend <seconds>] (CN2): the view from `time` on. An empty
// alias is "none": the game's own cameras again.
struct SequenceCamera {
    float time = 0;
    std::string alias;
    float blend = 0;
    int line = 0;
};

// letterbox <time> <on|off> [fade <seconds>] (CN2): black bars to 2.39:1.
struct SequenceLetterbox {
    float time = 0;
    bool on = true;
    float fade = 0;
    int line = 0;
};

// audio <time> "<clip>" [category <name>] [volume <v>] [on <alias>] [subtitle <key> for <s>] (CN3).
struct SequenceAudio {
    float time = 0;
    std::string clip;   // Content path
    std::string category = "effects";   // effects, music, voice or ui
    float volume = 1;
    std::string on;   // alias: played at that entity; empty: not positioned
    std::string subtitle;   // localisation key shown while it plays; empty: none
    float subtitleFor = 0;   // seconds
    int line = 0;
};

// subtitle <time> <key> for <seconds> (CN3): text with no sound.
struct SequenceSubtitle {
    float time = 0;
    std::string key;
    float duration = 0;
    int line = 0;
};

struct SequenceData {
    float duration = 0;
    std::vector<SequenceBinding> bindings;
    std::vector<SequenceTrack> tracks;
    std::vector<SequenceEvent> events;   // in file order; times may repeat
    std::vector<SequenceCamera> cameras;   // times strictly increasing
    std::vector<SequenceLetterbox> letterbox;   // times strictly increasing
    std::vector<SequenceAudio> audio;
    std::vector<SequenceSubtitle> subtitles;

    const SequenceBinding* binding(std::string_view alias) const;
    size_t keyCount() const;
};

// Reads a .swsequence. On failure error names the line; `shown` is the name errors use.
bool parseSequence(std::string_view text, const std::string& shown, SequenceData& out, Diagnostic& error);
bool readSequence(const std::filesystem::path& file, const std::string& shown, SequenceData& out, Diagnostic& error);
// The file text for data: parseSequence(sequenceText(d)) gives d back (without lines).
std::string sequenceText(const SequenceData& data);

// What the interpolation of a track's key resolves to for a field of this type.
SequenceInterp resolvedInterp(SequenceInterp interp, const Field& field);
// Whether a field can be keyed at all (not Entity or MaterialOverrides fields).
bool keyableField(const Field& field);
// The registered component and field a track names, or null.
const ComponentInfo* trackComponent(const SequenceTrack& track);
const Field* trackField(const SequenceTrack& track);

// Problems against a world (the scene that will play it): entity bindings no entity has
// the Name of; tracks naming an unknown component or field, a field that can't be keyed,
// a value that doesn't parse as the field, or smooth/linear on a field that only steps;
// a bound entity without the track's component (a warning: game code may add it).
// assets: for asset names in values; null skips those.
void validateSequence(
    const SequenceData& data, const World& world, const Assets* assets, const std::string& file,
    std::vector<Diagnostic>& problems);

}   // namespace shockwave
