#pragma once

// What the editor's Sequencer panel (Source/Editor/Editor/Private/SequencerPanel.cpp) does
// to a sequence, kept free of ImGui so the tests can check it: keys added, moved and
// deleted, times snapped, times turned into pixels and back, and a sequence shown in a
// world at one time for scrubbing. docs/Sequences.md#the-sequencer-panel.

#include <Engine/World.h>
#include <Sequencer/Sequence.h>

#include <string>
#include <vector>

namespace shockwave {

class Assets;

// Keys snap to frames of a 30 fps film.
inline constexpr float kSequenceSnap = 1.0f / 30.0f;
// Two keys of a track closer than this are at the same time.
inline constexpr float kSequenceSameTime = 1e-4f;

// t rounded to the nearest multiple of step (step <= 0: t as it is).
float snapTime(float t, float step = kSequenceSnap);

// The time ruler: `left` is the pixel x of time `start`, `pixelsPerSecond` its zoom.
struct SequenceView {
    float left = 0;
    float start = 0;
    float pixelsPerSecond = 100;
};
float timeToPixel(const SequenceView& view, float time);
float pixelToTime(const SequenceView& view, float x);
// Seconds between labelled ruler marks at this zoom: 1, 2 or 5 times a power of ten, at
// least minPixels apart.
float rulerStep(float pixelsPerSecond, float minPixels = 60);

// Adds key to track, keeping times increasing. A key already at that time (within
// kSequenceSameTime) is replaced. Returns the key's index.
size_t insertKey(SequenceTrack& track, SequenceKey key);
// Moves key `index` to `time`, clamped to 0..duration. False (nothing moves) when the
// index is out of range or another key is at that time. newIndex: where the key ends up,
// since moving past a neighbour reorders the keys.
bool moveKey(SequenceTrack& track, size_t index, float time, float duration, size_t* newIndex = nullptr);
// Removes key `index`. False when it's out of range. A track left with no keys stays
// (the file then fails to parse until it has one: the panel deletes empty tracks).
bool deleteKey(SequenceTrack& track, size_t index);

// What previewSequence did.
struct SequencePreview {
    int tracks = 0;   // tracks written
    Entity camera;   // the camera the sequence shows at that time (made primary), or null
    float letterbox = 0;   // how far the bars are in, 0..1
    std::vector<std::string> warnings;   // tracks that couldn't be shown, once each
};

// Shows data at `time` in world, for scrubbing in the editor: each track's value at that
// time is written to its bound entity (found by Name; spawn bindings are spawned), and the
// camera line in force is made the primary camera (a blend moves that camera from the
// previous one's view). No events fire and no sound plays. String and asset fields take
// the value of their last key at or before `time`. The world is changed for good: the
// editor previews on a copy and puts the scene back after. assets: for asset values.
SequencePreview previewSequence(World& world, const SequenceData& data, float time, const Assets* assets);

}   // namespace shockwave
