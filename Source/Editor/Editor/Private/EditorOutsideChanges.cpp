// Outside changes (TW5, docs/TeamWorkflow.md#outside-changes): the editor notices when the open
// scene or prefab changes on disk (a git pull, another program) and never overwrites such a
// change without asking. FileWatch.h does the comparing; this is the editor's side.
#include "Editor.h"

#include <Engine/Components.h>
#include <Engine/Levels.h>
#include <Engine/SceneFile.h>
#include <Engine/SceneMerge.h>
#include <UI/Gui.h>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;
using shockwave::Entity;

namespace {

constexpr const char* kModal = "Changed on disk";

// What keeps an entity's selection across a reload: its identity, else its name.
std::string selectionKey(const shockwave::World& world, Entity e) {
    if (const auto* id = world.get<shockwave::PersistentIdentity>(e); id && !id->id.empty()) return "@" + id->id;
    if (const auto* name = world.get<shockwave::Name>(e)) return name->value;
    return {};
}

std::string fileText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}   // namespace

void Editor::watchOpenScene() {
    m_fileWatch = FileWatch();
    m_outsideChangePending = m_openOutsideChangeModal = m_outsideChangeDeleted = false;
    m_saveAfterOutsideChange = false;
    m_loadedSceneText.clear();
    if (m_scenePath.empty()) return;
    m_fileWatch.remember(m_scenePath);
    // A scene with layers (TW2): each of its files.
    for (const fs::path& file : shockwave::sceneFiles(m_scenePath)) m_fileWatch.remember(file);
    // The merge's base (TW1): the file as loaded or saved. Very large files aren't kept.
    std::error_code ec;
    if (fs::file_size(m_scenePath, ec) < (64u << 20) && !ec) {
        std::ifstream in(m_scenePath, std::ios::binary);
        m_loadedSceneText.assign(std::istreambuf_iterator<char>(in), {});
    }
}

// "Merge" (TW1): the file as it was loaded is the base, what is open here is ours, the disk's
// is theirs. The result opens as unsaved edits (one undo step back to mine); at a conflict
// mine is kept, and the conflicts are listed.
bool Editor::mergeOutsideChange() {
    std::ifstream in(m_scenePath, std::ios::binary);
    if (!in) {
        error("Couldn't read " + sceneDisplayName() + " to merge it");
        return false;
    }
    const std::string theirsText((std::istreambuf_iterator<char>(in)), {});
    shockwave::SceneFileHooks hooks;
    hooks.prefab = m_scenePath.extension() == ".swprefab";
    std::ostringstream mine;
    shockwave::writeScene(mine, m_world, engine().assets(), hooks);
    shockwave::SceneText base, ours, theirs;
    std::string err;
    const std::string shown = m_project.relative(m_scenePath);
    if (!shockwave::parseSceneText(m_loadedSceneText, shown + " (as loaded)", base, err) ||
        !shockwave::parseSceneText(mine.str(), shown + " (yours)", ours, err) ||
        !shockwave::parseSceneText(theirsText, shown, theirs, err)) {
        error("Couldn't merge: " + err);
        return false;
    }
    const shockwave::SceneMergeResult result = shockwave::mergeScenes(base, ours, theirs);
    shockwave::World merged;
    std::vector<std::string> warnings;
    std::istringstream text(shockwave::writeSceneText(result.merged));
    shockwave::SceneFileHooks read;
    read.readHeader = [](const std::string&, std::istream&) {};
    if (!shockwave::readScene(merged, engine().assets(), text, shown + " (merged)", err, read, &warnings)) {
        error("The merged scene doesn't load, so nothing changed: " + err);
        return false;
    }
    for (const std::string& w : warnings) warn(w);
    std::vector<std::string> keys;
    for (Entity e : selection()) keys.push_back(selectionKey(m_world, e));
    pushUndo(m_world);   // back to mine
    m_identityCheckDue = false;
    m_world = std::move(merged);
    select(shockwave::kNullEntity);
    for (const std::string& key : keys) {
        if (key.empty()) continue;
        m_world.forEachEntity([&](Entity e) {
            if (selectionKey(m_world, e) == key && !isSelected(e)) toggleSelected(e);
        });
    }
    m_fileWatch.remember(m_scenePath);   // the disk's version is merged in; the next save replaces it
    m_loadedSceneText = theirsText;
    m_outsideChangePending = false;
    m_mergeConflicts = result.conflicts;
    if (m_mergeConflicts.empty()) {
        log("Merged " + shown + " with the version on disk: no conflicts. Save to keep it.");
    } else {
        warn(
            "Merged " + shown + " with the version on disk: " + std::to_string(m_mergeConflicts.size()) + " conflict" +
            (m_mergeConflicts.size() == 1 ? "" : "s") + ", where your value was kept");
        for (const auto& c : m_mergeConflicts)
            warn("  " + c.entity + " " + c.field + ": base " + c.base + ", yours " + c.ours + ", theirs " + c.theirs);
        m_openMergeConflicts = true;
    }
    if (std::exchange(m_saveAfterOutsideChange, false) && m_mergeConflicts.empty()) saveScene();
    m_saveAfterOutsideChange = false;
    return true;
}

void Editor::drawMergeConflicts() {
    constexpr const char* kConflicts = "Merge conflicts";
    if (m_openMergeConflicts) {
        ImGui::OpenPopup(kConflicts);
        m_openMergeConflicts = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kConflicts, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("Both you and the other change edited these. Your value is kept at each; check them, then save.");
    if (ImGui::BeginTable("conflicts", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        for (const char* h : {"Entity", "Field", "Base", "Yours (kept)", "Theirs"}) ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        for (const auto& c : m_mergeConflicts) {
            ImGui::TableNextRow();
            for (const std::string* cell : {&c.entity, &c.field, &c.base, &c.ours, &c.theirs}) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(cell->c_str());
            }
        }
        ImGui::EndTable();
    }
    if (gui::button("OK", ImVec2(130, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void Editor::checkOutsideChanges(double frameDt) {
    if (!m_hasProject || m_scenePath.empty() || m_outsideChangePending) return;
    if (playing()) {   // the authored scene is put aside during Play: look once it stops
        m_watchAfterStop = true;
        return;
    }
    SDL_Window* window = engine().window().handle();
    const bool focused =
        m_options.outsideChangeTest || (window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS));
    const bool regained = focused && !m_hadFocus;
    m_hadFocus = focused;
    if (!focused) return;
    m_watchTimer += frameDt;
    const bool due = regained || m_watchAfterStop || m_watchTimer >= 1.0 || m_options.outsideChangeTest;
    if (!due) return;
    m_watchTimer = 0.0;
    m_watchAfterStop = false;

    // The scene's file, or one of its layers' (TW2).
    FileWatch::Change change = FileWatch::Change::None;
    fs::path changedFile = m_scenePath;
    for (const auto& [file, c] : m_fileWatch.changes())
        if (change == FileWatch::Change::None || file == m_scenePath) {
            change = c;
            changedFile = file;
        }
    if (change == FileWatch::Change::None) return;
    const std::string shown = m_project.relative(changedFile);
    if (change == FileWatch::Change::Deleted) {
        if (!m_outsideChangeDeleted)
            warn(shown + " was deleted on disk. Saving writes it again from what's open here.");
        m_outsideChangeDeleted = true;
        m_fileWatch.remember(changedFile);   // remembered as missing: said once
        return;
    }
    m_outsideChangeDeleted = false;
    if (!m_dirty) {
        if (reloadFromDisk(false)) log(fs::path(shown).filename().string() + " changed on disk and was reloaded.");
        return;
    }
    warn(shown + " changed on disk while you have unsaved edits: choose which to keep");
    m_outsideChangePending = m_openOutsideChangeModal = true;
}

bool Editor::reloadFromDisk(bool keepMine) {
    m_outsideChangeNote.clear();
    if (keepMine && m_dirty) {   // my edits, kept where the dialog says
        fs::path mine = autosavePath();
        mine.replace_filename(mine.stem().string() + ".before-reload.swscene");
        std::error_code ec;
        fs::create_directories(mine.parent_path(), ec);
        std::string err;
        shockwave::SceneFileHooks oneFile;
        oneFile.oneFile = true;   // a scene with layers keeps my edits as one file (TW2)
        if (!shockwave::saveScene(m_world, engine().assets(), mine.string(), err, oneFile)) {
            error("Couldn't keep your edits before reloading, so nothing was reloaded: " + err);
            return false;
        }
        m_outsideChangeNote = mine.string();
    }
    std::vector<std::string> keys;
    for (Entity e : selection()) keys.push_back(selectionKey(m_world, e));
    const fs::path path = m_scenePath;
    if (!openScene(path)) return false;
    for (const std::string& key : keys) {
        if (key.empty()) continue;
        Entity found = shockwave::kNullEntity;
        m_world.forEachEntity([&](Entity e) {
            if (!found.valid() && selectionKey(m_world, e) == key) found = e;
        });
        if (found.valid() && !isSelected(found)) toggleSelected(found);
    }
    return true;
}

bool Editor::outsideChangeStopsSave(const fs::path& path) {
    if (m_scenePath.empty() || fs::absolute(path).lexically_normal() != m_scenePath) return false;
    if (m_outsideChangePending) {
        m_openOutsideChangeModal = m_saveAfterOutsideChange = true;
        return true;
    }
    bool modified = m_fileWatch.changed(path) == FileWatch::Change::Modified;
    for (const auto& [file, c] : m_fileWatch.changes()) modified = modified || c == FileWatch::Change::Modified;
    if (!modified) return false;
    warn(m_project.relative(path) + " changed on disk since it was loaded: not saved yet, choose which to keep");
    m_outsideChangePending = m_openOutsideChangeModal = m_saveAfterOutsideChange = true;
    return true;
}

void Editor::keepMyVersion() {
    m_fileWatch.remember(m_scenePath);
    for (const fs::path& file : shockwave::sceneFiles(m_scenePath))
        m_fileWatch.remember(file);   // the disk's version is seen; the next save replaces it
    m_outsideChangePending = false;
    log("Keeping your version of " + sceneDisplayName() + ": the next save overwrites the file on disk");
    if (std::exchange(m_saveAfterOutsideChange, false)) saveScene();
}

void Editor::drawOutsideChangeModal() {
    if (m_openOutsideChangeModal) {
        ImGui::OpenPopup(kModal);
        m_openOutsideChangeModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kModal, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("%s changed on disk since you opened it (a git pull, or another program),", sceneDisplayName().c_str());
    ImGui::Text("and you have unsaved edits here.");
    ImGui::Spacing();
    if (gui::button("Keep mine", ImVec2(130, 0))) {
        ImGui::CloseCurrentPopup();
        keepMyVersion();
    }
    ImGui::SetItemTooltip("Keep what's open here; the next save overwrites the file on disk");
    ImGui::SameLine();
    if (gui::button("Reload theirs", ImVec2(130, 0))) {
        ImGui::CloseCurrentPopup();
        m_outsideChangePending = m_saveAfterOutsideChange = false;
        if (reloadFromDisk(true))
            log("Reloaded " + sceneDisplayName() + " from disk; your edits were kept in " + m_outsideChangeNote);
    }
    ImGui::SetItemTooltip("Open the file as it is on disk. Your edits are written to an autosave first.");
    ImGui::SameLine();
    // A scene with layers merges file by file with git (docs/TeamWorkflow.md), not here.
    ImGui::BeginDisabled(m_loadedSceneText.empty() || !m_world.sceneLayers().empty());
    if (gui::button("Merge", ImVec2(130, 0))) {
        ImGui::CloseCurrentPopup();
        mergeOutsideChange();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Combine both: changes to different entities and fields are all kept. Where you both "
                          "changed one field, yours is kept and the conflict is listed. Nothing is saved yet.");
    ImGui::EndPopup();
}

// ---- --outside-change-test -------------------------------------------------------------------
// The smoke test (Tests/OutsideChangeCheck.cmake): another program moves an entity in the
// open scene's file; the editor reloads it with the selection kept. Then, with an edit here,
// a second outside change stops Save (the file keeps the other program's version) until
// Keep mine, after which Save writes this one. The editor is drawn every frame meanwhile.
void Editor::runOutsideChangeTest() {
    static int frame = 0;
    static std::vector<std::string> problems;
    static std::string name, outside;
    auto fail = [&](const std::string& why) { problems.push_back(why); };
    auto finish = [&]() {
        for (const auto& p : problems) std::fprintf(stderr, "outside change: %s\n", p.c_str());
        std::printf(
            "outside change: reloaded with the selection kept, an unsaved edit stopped Save, Keep mine saved; %s\n",
            problems.empty() ? "ok" : "FAILED");
        std::fflush(stdout);
        m_options.outsideChangeTest = false;
        m_exitCode = problems.empty() ? 0 : 1;
        engine().quit();
    };
    auto find = [&]() {
        Entity found = shockwave::kNullEntity;
        m_world.forEachEntity([&](Entity e) {
            const auto* n = m_world.get<shockwave::Name>(e);
            if (!found.valid() && n && n->value == name) found = e;
        });
        return found;
    };
    // Another program's save: the file on disk with the entity moved by dx.
    auto rewrite = [&](float dx) {
        shockwave::World other;
        std::string err;
        if (!shockwave::loadScene(other, engine().assets(), m_scenePath.string(), err)) return fail(err);
        other.forEachEntity([&](Entity e) {
            const auto* n = other.get<shockwave::Name>(e);
            if (n && n->value == name)
                if (auto* t = other.get<shockwave::Transform>(e)) t->position.x += dx;
        });
        if (!shockwave::saveScene(other, engine().assets(), m_scenePath.string(), err)) fail(err);
        outside = fileText(m_scenePath);
    };
    ++frame;
    if (frame == 5) {
        if (m_scenePath.empty()) return fail("no scene open: pass one"), finish();
        m_world.forEachEntity([&](Entity e) {
            const auto* n = m_world.get<shockwave::Name>(e);
            if (name.empty() && n && !n->value.empty() && m_world.has<shockwave::Transform>(e)) name = n->value;
        });
        if (name.empty()) return fail("the scene has no named entity with a Transform"), finish();
        select(find());
    } else if (frame == 30) {
        rewrite(1.0f);
    } else if (frame == 33) {
        const Entity e = find();
        const auto* t = e.valid() ? m_world.get<shockwave::Transform>(e) : nullptr;
        shockwave::World disk;
        std::string err;
        shockwave::loadScene(disk, engine().assets(), m_scenePath.string(), err);
        float want = 0;
        disk.forEachEntity([&](Entity d) {
            const auto* n = disk.get<shockwave::Name>(d);
            if (n && n->value == name) want = disk.get<shockwave::Transform>(d)->position.x;
        });
        if (!t || std::abs(t->position.x - want) > 1e-4f) fail("the outside change wasn't reloaded");
        if (selected() != e) fail("the selection wasn't kept across the reload");
        if (m_dirty) fail("a reload left the scene marked unsaved");
        // An edit here, then another outside change: Save must not overwrite it.
        pushUndo(m_world);
        if (t) m_world.get<shockwave::Transform>(e)->position.y += 5.0f;
        m_dirty = true;
        rewrite(2.0f);
    } else if (frame == 36) {
        if (!m_outsideChangePending) fail("an outside change with unsaved edits didn't ask");
        if (saveScene()) fail("Save overwrote an outside change without asking");
        if (fileText(m_scenePath) != outside) fail("the file on disk was changed before the choice");
        keepMyVersion();   // the modal's Keep mine, which saves as asked
        if (m_dirty) fail("Keep mine didn't save");
        if (fileText(m_scenePath) == outside) fail("Keep mine's save didn't write this version");
        finish();
    }
}

}   // namespace editor
