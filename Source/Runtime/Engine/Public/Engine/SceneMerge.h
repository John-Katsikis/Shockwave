#pragma once

// Scene diff and three-way merge (TW1, docs/TeamWorkflow.md#scene-diff-and-merge): what
// `player --diff-scene` and `player --merge-scene` (a git merge driver) run.
//
// Both work on a scene file's structure: its entities, their components and each field's
// value, never on lines of text, so reordered blocks and changed spacing aren't
// differences, and numbers compare as numbers ("1" equals "1.0"). They don't load assets or
// game code: every component, field and asset name is kept as written, which is what lets
// git run the merge in any folder. Entity link fields are known from the registered
// components; a link by block position is followed to its block.
//
// Entities match by PersistentIdentity; without one, by name when the name is unique in
// both files; the rest by position among what is left, marked "(by position)".

#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct SceneTextField {
    std::string name, value;   // value: the words after the name, as written
};
struct SceneTextComponent {
    std::string name;
    std::vector<SceneTextField> fields;
};
struct SceneTextEntity {
    std::string name;   // unquoted; empty when the block has none
    bool named = false;   // the block line had a quoted name
    std::vector<std::string> comments;   // # lines inside the block, kept in front of it
    std::vector<SceneTextComponent> components;
    int line = 0;
    std::string identity() const;   // its PersistentIdentity id, or empty
};
struct SceneText {
    bool prefab = false;   // shockwave_prefab 1 instead of shockwave_scene N
    int version = 3;
    std::vector<std::string> header;   // other top-level lines before the first entity
    std::vector<SceneTextEntity> entities;
};

// false with error ("file:line: why") when it isn't a scene this can read (version 1 files:
// save them again in the editor first).
bool parseSceneText(std::string_view text, const std::string& path, SceneText& out, std::string& error);
std::string writeSceneText(const SceneText& scene);

struct SceneFieldChange {
    std::string component, field;   // field empty: the component was added or removed
    std::string before, after;   // "(none)" for absent
};
struct SceneEntityDiff {
    char kind = '~';   // '+' added, '-' removed, '~' changed
    std::string label;   // "\"Blast door\"" or "entity 3"
    std::string match;   // "@c41d0a12...", "by name" or "by position"
    std::vector<SceneFieldChange> changes;   // '~' only
};
struct SceneDiff {
    std::vector<SceneEntityDiff> entities;
    int added = 0, removed = 0, changed = 0;
    bool equal() const { return entities.empty(); }
};
SceneDiff diffScenes(const SceneText& before, const SceneText& after);
std::string sceneDiffText(const std::string& shownName, const SceneDiff& diff);
std::string sceneDiffJson(const std::string& before, const std::string& after, const SceneDiff& diff);

struct SceneMergeConflict {
    std::string entity, field;   // field "Component.field", "(entity)" or "Component"
    std::string base, ours, theirs;
};
struct SceneMergeResult {
    SceneText merged;   // ours' value at each conflict
    std::vector<SceneMergeConflict> conflicts;
};
SceneMergeResult mergeScenes(const SceneText& base, const SceneText& ours, const SceneText& theirs);
std::string sceneConflictsText(const std::string& oursName, const std::vector<SceneMergeConflict>& conflicts);

}   // namespace shockwave
