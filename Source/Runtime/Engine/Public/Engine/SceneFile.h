#pragma once

#include <Assets/Assets.h>
#include <Engine/World.h>

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct Field;

// Scenes are plain text (.swscene) so they diff and merge cleanly in version control:
//
//   shockwave_scene 3
//
//   entity "Crate"
//     Transform
//       position 0 0.5 0
//       rotation 0 20 0
//       scale 1 1 1
//     MeshRenderer
//       mesh cube
//       ...
//   end
//
// Every registered component (see Components.h) is saved with its fields. Meshes and
// textures are saved by their name in Assets, enums by their option name. Entity fields
// (a Parent, say) are saved as "@" and the target's PersistentIdentity id when it has a
// unique one (version 3, TW1), else as its name when that's unique, otherwise as the
// position of its block in the file counting from 0 (which --check warns about in version
// 3: it breaks when blocks move); "none" when empty. All load; version 2 files still read.
// "entity" and "end" start at the left edge; component names and fields are indented.
// Unknown components and fields are skipped on load with a warning, so newer files
// still open in older builds.
//
// Entities with a Prefab component are copies of a prefab (Prefab.h): only what differs
// from the prefab is written, and loading makes the copy again.
//
// The format is meant to be written by people, tools and AI alike: writeSceneSchema
// documents every component, and `player --check` validates files.
// Scene layers (TW2, docs/TeamWorkflow.md#scene-layers): one level in several files, so
// people each save their own. The scene file lists them after its version line:
//
//   shockwave_scene 3
//   layer "Lighting" factory.lighting.swscene
//
// and each layer file starts "shockwave_scene 3" then "layer_of factory.swscene" (paths are
// relative to the scene's folder). loadScene reads the layers' entities into the same world
// and tags every entity with SceneLayer; saveScene writes each entity back to its file, and
// only the files whose text changed. Links by name or block position stay inside a file;
// across layers they use identities (@id). Layers are one level deep. A scene without layer
// lines has no SceneLayer anywhere. writeScene and readScene (one stream) never split or
// follow layers: a save game is one file of every entity.
struct SceneLayer {   // runtime only: written by exact round trips alone
    int index = 0;   // 0: the scene file; n: World::sceneLayers()[n - 1]
};
// The scene a layer file belongs to ("layer_of"), or empty when it isn't a layer.
std::filesystem::path sceneLayerParent(const std::filesystem::path& file);
// A scene's files: itself, then each layer's, as its layer lines name them.
std::vector<std::filesystem::path> sceneFiles(const std::filesystem::path& scene);

struct SceneFileHooks {
    // Extra top-level lines to write after the version line (an editor camera, say).
    std::function<void(std::ostream&)> writeHeader;
    // Called for top-level keys the loader doesn't know, with the rest of the line.
    std::function<void(const std::string& key, std::istream& rest)> readHeader;
    // Load into these entities instead of creating new ones: the nth block fills the nth
    // live entity. A scene written from a world with the same entities comes back with
    // the same handles (World::withoutComponents gives such a world).
    const World* entities = nullptr;
    // Write the prefab header (shockwave_prefab) instead of the scene one. See Prefab.h.
    bool prefab = false;
    // Write every entity in full, prefab parts included, and read them back without
    // remaking prefab copies: an exact round trip in memory (game code hot reload).
    bool exact = false;
    // saveScene: one file of every entity even for a scene with layers (an autosave).
    bool oneFile = false;
    // saveScene: the files it wrote (a scene with layers writes only those that changed).
    std::vector<std::string>* written = nullptr;
};

bool saveScene(
    const World& world, const Assets& assets, const std::string& path, std::string& error,
    const SceneFileHooks& hooks = {});

// Replaces world with the file's contents on success. warnings collects things that
// loaded with a problem (an unknown mesh name, say).
bool loadScene(
    World& world, const Assets& assets, const std::string& path, std::string& error, const SceneFileHooks& hooks = {},
    std::vector<std::string>* warnings = nullptr);

// The same, to and from a stream: a scene held in memory (the editor keeps its undo
// history as scene text while game code reloads). `path` only names the source in errors.
void writeScene(std::ostream& out, const World& world, const Assets& assets, const SceneFileHooks& hooks = {});
bool readScene(
    World& world, const Assets& assets, std::istream& in, const std::string& path, std::string& error,
    const SceneFileHooks& hooks = {}, std::vector<std::string>* warnings = nullptr);

// Writes a Markdown reference for authoring scenes: the file layout, every registered
// component with its fields, value syntax and defaults, and the asset names available.
// Main thread, after the game's types and assets are registered.
void writeSceneSchema(std::ostream& out, const Assets& assets);

// One field's value as a scene file writes it, and back: what tools that key fields by
// text use (sequences, docs/Sequences.md). fieldValueText gives the words after the
// field's name ("0 90 0" for a rotation, "\"Walk\"" for a string), without the leading
// space. parseFieldValue reads all of text as f's value into data (a component's field):
// false when it doesn't parse or words are left over; an unknown asset name still loads
// as the default, with a warning. Entity fields need a whole file and never parse here.
std::string fieldValueText(const Field& f, const void* data, const Assets* assets = nullptr);
bool parseFieldValue(
    const Field& f, std::string_view text, void* data, const Assets& assets, std::vector<std::string>& warnings);
// Copies f's value between two components of the same type.
void copyFieldValue(const Field& f, void* to, const void* from);

}   // namespace shockwave
