// Sequences in the editor (docs/Sequences.md): the Inspector's notes and Play button under
// a SequencePlayer, and Window > Sequencer (CN4), a timeline that edits a .swsequence:
// bindings and their tracks on the left, a time ruler, keys as diamonds, camera, letterbox,
// sound, subtitle and event rows, and a red playhead. Scrubbing previews the sequence in
// the viewport on the scene; the scene as authored is put back when the preview ends.
// The pure half (keys, snapping, the ruler, the preview) is Sequencer/SequenceEdit.h.
#include "Editor.h"

#include <Core/SafePath.h>
#include <Engine/Components.h>
#include <Engine/SceneFile.h>
#include <Engine/Systems.h>
#include <GameFramework/PlaySession.h>
#include <Sequencer/Sequence.h>
#include <Sequencer/SequenceEdit.h>
#include <Sequencer/SequenceWorld.h>
#include <UI/Gui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace editor {

namespace gui = shockwave::gui;
namespace fs = std::filesystem;
using shockwave::Entity;
using shockwave::kNullEntity;
using shockwave::SequenceData;

void Editor::drawSequencePlayerNotes(Entity e) {
    const auto* player = m_world.get<shockwave::SequencePlayer>(e);
    if (!player) return;
    const auto& theme = gui::currentTheme();
    if (!player->sequence.empty()) {
        shockwave::SequenceData data;
        shockwave::Diagnostic error;
        if (!shockwave::readSequence(m_project.assetFolder / player->sequence, player->sequence, data, error)) {
            ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(theme.error));
            ImGui::TextWrapped("%s", error.text().c_str());
            ImGui::PopStyleColor();
        } else {
            std::vector<shockwave::Diagnostic> problems;
            shockwave::validateSequence(data, m_world, &engine().assets(), player->sequence, problems);
            for (const auto& p : problems) {
                ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(p.error() ? theme.error : theme.warning));
                ImGui::TextWrapped("%s", p.text().c_str());
                ImGui::PopStyleColor();
            }
            ImGui::TextDisabled(
                "%.2f s, %zu bindings, %zu tracks, %zu keys, %zu events", double(data.duration), data.bindings.size(),
                data.tracks.size(), data.keyCount(), data.events.size());
        }
        if (!playing() && ImGui::Button("Edit in Sequencer")) openSequence(player->sequence);
    }
    shockwave::SequenceWorld* sequences = playing() && session() ? session()->sequences() : nullptr;
    if (!sequences) {
        ImGui::TextDisabled("Press Play, then Play sequence to watch it.");
        return;
    }
    if (ImGui::Button("Play sequence")) sequences->play(e);
    ImGui::SameLine();
    ImGui::BeginDisabled(!sequences->playing(e));
    if (ImGui::Button("Stop")) sequences->stop(e);
    ImGui::SameLine();
    if (ImGui::Button("Skip")) sequences->skip(e);
    ImGui::EndDisabled();
    ImGui::Text(
        "%.2f / %.2f s%s", double(sequences->time(e)), double(sequences->duration(e)),
        sequences->playing(e) ? "" : " (stopped)");
}

// ---- Window > Sequencer ---------------------------------------------------------------------

namespace {

// The rows below the bindings, each a list of things at times.
enum Row : int { kCameraRow = -2, kLetterboxRow = -3, kAudioRow = -4, kSubtitleRow = -5, kEventRow = -6 };
constexpr int kSpecialRows[] = {kCameraRow, kLetterboxRow, kAudioRow, kSubtitleRow, kEventRow};

const char* rowName(int row) {
    switch (row) {
    case kCameraRow: return "Camera";
    case kLetterboxRow: return "Letterbox";
    case kAudioRow: return "Audio";
    case kSubtitleRow: return "Subtitles";
    case kEventRow: return "Events";
    default: return "";
    }
}

size_t itemCount(const SequenceData& d, int row) {
    if (row >= 0) return row < int(d.tracks.size()) ? d.tracks[size_t(row)].keys.size() : 0;
    switch (row) {
    case kCameraRow: return d.cameras.size();
    case kLetterboxRow: return d.letterbox.size();
    case kAudioRow: return d.audio.size();
    case kSubtitleRow: return d.subtitles.size();
    case kEventRow: return d.events.size();
    default: return 0;
    }
}

float* itemTime(SequenceData& d, int row, size_t i) {
    if (i >= itemCount(d, row)) return nullptr;
    if (row >= 0) return &d.tracks[size_t(row)].keys[i].time;
    switch (row) {
    case kCameraRow: return &d.cameras[i].time;
    case kLetterboxRow: return &d.letterbox[i].time;
    case kAudioRow: return &d.audio[i].time;
    case kSubtitleRow: return &d.subtitles[i].time;
    case kEventRow: return &d.events[i].time;
    default: return nullptr;
    }
}

// Where an item ends, for the rows drawn as blocks; its own time for markers.
float itemEnd(const SequenceData& d, int row, size_t i) {
    switch (row) {
    case kCameraRow: return i + 1 < d.cameras.size() ? d.cameras[i + 1].time : d.duration;
    case kAudioRow: return d.audio[i].time + std::max(d.audio[i].subtitleFor, 0.0f);
    case kSubtitleRow: return d.subtitles[i].time + d.subtitles[i].duration;
    case kLetterboxRow: return d.letterbox[i].time + d.letterbox[i].fade;
    default: return *itemTime(const_cast<SequenceData&>(d), row, i);
    }
}

std::string itemLabel(const SequenceData& d, int row, size_t i) {
    switch (row) {
    case kCameraRow: {
        const auto& c = d.cameras[i];
        std::string s = c.alias.empty() ? "none" : c.alias;
        if (c.blend > 0) s += " (blend " + std::to_string(c.blend).substr(0, 4) + " s)";
        return s;
    }
    case kLetterboxRow: return d.letterbox[i].on ? "on" : "off";
    case kAudioRow: return fs::path(d.audio[i].clip).filename().string();
    case kSubtitleRow: return d.subtitles[i].key;
    case kEventRow: return d.events[i].name;
    default: return d.tracks[size_t(row)].keys[i].value;
    }
}

// Camera and letterbox lines must have increasing times; the others may share one.
bool strictRow(int row) { return row >= 0 || row == kCameraRow || row == kLetterboxRow; }

template <class T>
void sortByTime(std::vector<T>& items, size_t& index) {
    const float time = items[index].time;
    T moved = items[index];
    items.erase(items.begin() + std::ptrdiff_t(index));
    size_t at = 0;
    while (at < items.size() && items[at].time <= time) ++at;
    items.insert(items.begin() + std::ptrdiff_t(at), std::move(moved));
    index = at;
}

// Moves item i of a row to `time`; false when another item of a strict row is there.
bool moveItem(SequenceData& d, int row, size_t& i, float time) {
    time = std::clamp(time, 0.0f, d.duration);
    if (row >= 0) return shockwave::moveKey(d.tracks[size_t(row)], i, time, d.duration, &i);
    if (strictRow(row))
        for (size_t j = 0; j < itemCount(d, row); ++j)
            if (j != i && std::abs(*itemTime(d, row, j) - time) < shockwave::kSequenceSameTime) return false;
    *itemTime(d, row, i) = time;
    switch (row) {
    case kCameraRow: sortByTime(d.cameras, i); break;
    case kLetterboxRow: sortByTime(d.letterbox, i); break;
    case kAudioRow: sortByTime(d.audio, i); break;
    case kSubtitleRow: sortByTime(d.subtitles, i); break;
    case kEventRow: sortByTime(d.events, i); break;
    default: break;
    }
    return true;
}

void deleteItem(SequenceData& d, int row, size_t i) {
    if (i >= itemCount(d, row)) return;
    if (row >= 0) {
        shockwave::deleteKey(d.tracks[size_t(row)], i);
        // A track with no keys isn't a valid file line: it goes with its last key.
        if (d.tracks[size_t(row)].keys.empty()) d.tracks.erase(d.tracks.begin() + row);
        return;
    }
    auto erase = [&](auto& v) { v.erase(v.begin() + std::ptrdiff_t(i)); };
    switch (row) {
    case kCameraRow: erase(d.cameras); break;
    case kLetterboxRow: erase(d.letterbox); break;
    case kAudioRow: erase(d.audio); break;
    case kSubtitleRow: erase(d.subtitles); break;
    case kEventRow: erase(d.events); break;
    default: break;
    }
}

bool sameData(const SequenceData& a, const SequenceData& b) {
    return a.duration == b.duration && shockwave::sequenceText(a) == shockwave::sequenceText(b);
}

// An identifier from an entity's Name: letters, digits and '_', starting with a letter.
std::string aliasFrom(const std::string& name) {
    std::string out;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)))
            out += char(std::tolower(static_cast<unsigned char>(c)));
        else if (!out.empty() && out.back() != '_')
            out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty() || !std::isalpha(static_cast<unsigned char>(out[0]))) out = "e" + out;
    return out.substr(0, 48);
}

bool validIdentifier(const std::string& s) {
    if (s.empty() || s.size() > 64 || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(
        s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

const char* interpName(shockwave::SequenceInterp i) {
    switch (i) {
    case shockwave::SequenceInterp::Step: return "step";
    case shockwave::SequenceInterp::Linear: return "linear";
    case shockwave::SequenceInterp::Smooth: return "smooth";
    default: return "default";
    }
}

}   // namespace

bool Editor::openSequence(const std::string& file) {
    auto& s = m_sequencer;
    s.open = true;
    std::string why;
    if (!shockwave::checkRelativePath(file, why)) {
        s.status = file + ": " + why;
        return false;
    }
    if (s.dirty && file != s.file) {
        s.status = "Save or revert " + s.file + " first";
        return false;
    }
    endSequencePreview();
    SequenceData data;
    shockwave::Diagnostic error;
    s.file = file;
    s.undo.clear();
    s.redo.clear();
    s.row = s.item = -1;
    s.dirty = false;
    if (!shockwave::readSequence(m_project.assetFolder / file, file, data, error)) {
        s.loaded = false;
        s.error = error.text();
        return false;
    }
    s.data = std::move(data);
    s.loaded = true;
    s.error.clear();
    s.playhead = std::clamp(s.playhead, 0.0f, s.data.duration);
    s.status = "Opened " + file;
    return true;
}

bool Editor::saveSequence() {
    auto& s = m_sequencer;
    if (!s.loaded || s.file.empty()) return false;
    // A file the panel can't read back would be lost work: check before writing.
    const std::string text = shockwave::sequenceText(s.data);
    SequenceData again;
    shockwave::Diagnostic error;
    if (!shockwave::parseSequence(text, s.file, again, error)) {
        s.status = "Not saved: " + error.text();
        return false;
    }
    const fs::path path = m_project.assetFolder / s.file;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out) {
        s.status = "Couldn't write " + path.string();
        return false;
    }
    s.dirty = false;
    s.status = "Saved " + s.file;
    log("Saved " + s.file);
    if (session() && session()->sequences()) session()->sequences()->reloadFiles();
    return true;
}

void Editor::sequencerEdit(const SequenceData& before) {
    auto& s = m_sequencer;
    constexpr size_t kMaxUndo = 100;
    s.undo.push_back(before);
    if (s.undo.size() > kMaxUndo) s.undo.erase(s.undo.begin());
    s.redo.clear();
    s.dirty = true;
    s.previewedAt = -1;
}

void Editor::sequencerUndo(bool redo) {
    auto& s = m_sequencer;
    auto& from = redo ? s.redo : s.undo;
    auto& to = redo ? s.undo : s.redo;
    if (from.empty()) return;
    to.push_back(std::move(s.data));
    s.data = std::move(from.back());
    from.pop_back();
    s.dirty = true;
    s.row = s.item = -1;
    s.previewedAt = -1;
}

void Editor::endSequencePreview() {
    auto& s = m_sequencer;
    if (!s.previewing) return;
    if (s.previewBase) m_world = std::move(*s.previewBase);
    s.previewBase.reset();
    s.previewing = false;
    s.playing = false;
    s.previewedAt = -1;
    s.preview = {};
    m_viewThroughCamera = s.viewBefore;
    // Selected entities the preview spawned are gone.
    std::erase_if(m_selection, [&](Entity e) { return !m_world.alive(e); });
}

void Editor::sequencerShow() {
    auto& s = m_sequencer;
    if (!s.loaded || playing()) return;
    if (!s.previewing) {
        s.previewBase = m_world;
        s.previewing = true;
        s.viewBefore = m_viewThroughCamera;
        s.previewedAt = -1;
    }
    if (s.previewedAt == s.playhead) return;
    m_world = *s.previewBase;
    s.preview = shockwave::previewSequence(m_world, s.data, s.playhead, &engine().assets());
    s.previewedAt = s.playhead;
    m_viewThroughCamera = s.lookThrough && s.preview.camera.valid() ? true : s.viewBefore;
}

std::string Editor::sequencerAliasFor(Entity e) const {
    const auto* name = m_world.get<shockwave::Name>(e);
    if (!name) return {};
    for (const auto& b : m_sequencer.data.bindings)
        if (b.kind == shockwave::SequenceBinding::Kind::Entity && b.target == name->value &&
            sequencerBound(b.alias) == e)
            return b.alias;
    return {};
}

Entity Editor::sequencerBound(const std::string& alias) const {
    const auto* b = m_sequencer.data.binding(alias);
    if (!b || b->kind != shockwave::SequenceBinding::Kind::Entity) return kNullEntity;
    Entity found = kNullEntity;
    m_world.forEachEntity([&](Entity e) {
        const auto* n = m_world.get<shockwave::Name>(e);
        if (!found.valid() && n && n->value == b->target) found = e;
    });
    return found;
}

bool Editor::sequencerAddBinding(Entity e) {
    auto& s = m_sequencer;
    const auto* name = m_world.get<shockwave::Name>(e);
    if (!name || name->value.empty()) {
        s.status = "Give the entity a name first: a sequence finds entities by name";
        return false;
    }
    if (!sequencerAliasFor(e).empty()) {
        s.status = name->value + " is bound already";
        return false;
    }
    Entity first = kNullEntity;
    m_world.forEachEntity([&](Entity other) {
        const auto* n = m_world.get<shockwave::Name>(other);
        if (!first.valid() && n && n->value == name->value) first = other;
    });
    if (first != e) {
        s.status = "Another entity is also named \"" + name->value + "\" and comes first: rename one";
        return false;
    }
    if (s.data.bindings.size() >= shockwave::kSequenceMaxBindings) {
        s.status = "A sequence binds at most 64 entities";
        return false;
    }
    std::string alias = aliasFrom(name->value);
    for (int n = 2; s.data.binding(alias); ++n) alias = aliasFrom(name->value) + "_" + std::to_string(n);
    const SequenceData before = s.data;
    shockwave::SequenceBinding b;
    b.alias = alias;
    b.target = name->value;
    s.data.bindings.push_back(b);
    sequencerEdit(before);
    s.status = "Bound " + name->value + " as " + alias;
    return true;
}

bool Editor::sequencerAddTrack(const std::string& alias, const std::string& component, const std::string& field) {
    auto& s = m_sequencer;
    for (const auto& t : s.data.tracks)
        if (t.alias == alias && t.component == component && t.field == field) {
            s.status = alias + " " + component + "." + field + " has a track already";
            return false;
        }
    if (s.data.tracks.size() >= shockwave::kSequenceMaxTracks) {
        s.status = "A sequence has at most 256 tracks";
        return false;
    }
    const SequenceData before = s.data;
    shockwave::SequenceTrack track;
    track.alias = alias;
    track.component = component;
    track.field = field;
    s.data.tracks.push_back(track);
    // A track needs a key: the first one is the field's value now, at the playhead.
    if (!sequencerKey(s.data.tracks.size() - 1)) {
        s.data = before;
        return false;
    }
    s.undo.pop_back();   // sequencerKey's step; this is one edit
    sequencerEdit(before);
    s.row = int(s.data.tracks.size()) - 1;
    return true;
}

bool Editor::sequencerKey(size_t index) {
    auto& s = m_sequencer;
    if (index >= s.data.tracks.size()) return false;
    const auto& track = s.data.tracks[index];
    const Entity e = sequencerBound(track.alias);
    const shockwave::ComponentInfo* info = shockwave::trackComponent(track);
    const shockwave::Field* field = shockwave::trackField(track);
    if (!e.valid() || !info || !field || !info->has(m_world, e)) {
        s.status = "Can't key " + track.alias + " " + track.component + "." + track.field +
                   ": its entity isn't in the scene (spawned ones are keyed by hand)";
        return false;
    }
    if (s.data.keyCount() >= shockwave::kSequenceMaxKeys) {
        s.status = "A sequence has at most 4,096 keys";
        return false;
    }
    const char* component = static_cast<const char*>(info->getConst(m_world, e));
    shockwave::SequenceKey key;
    key.time = s.snap ? shockwave::snapTime(s.playhead) : s.playhead;
    key.time = std::clamp(key.time, 0.0f, s.data.duration);
    key.value = shockwave::fieldValueText(*field, component + field->offset, &engine().assets());
    const SequenceData before = s.data;
    s.item = int(shockwave::insertKey(s.data.tracks[index], key));
    s.row = int(index);
    sequencerEdit(before);
    return true;
}

void Editor::sequencerAutoKey(Entity e) {
    auto& s = m_sequencer;
    if (!s.autoKey || !s.loaded) return;
    const std::string alias = sequencerAliasFor(e);
    if (alias.empty()) {
        s.status = "Auto-key: " + displayName(e) + " isn't bound to the sequence; the move is lost when preview ends";
        return;
    }
    const SequenceData before = s.data;
    const size_t undoDepth = s.undo.size();
    for (const char* field : {"position", "rotation", "scale"}) {
        // Position and rotation always; scale when a track for it already exists.
        size_t index = s.data.tracks.size();
        for (size_t i = 0; i < s.data.tracks.size(); ++i)
            if (s.data.tracks[i].alias == alias && s.data.tracks[i].component == "Transform" &&
                s.data.tracks[i].field == field)
                index = i;
        if (index == s.data.tracks.size()) {
            if (std::string_view(field) == "scale") continue;
            shockwave::SequenceTrack track;
            track.alias = alias;
            track.component = "Transform";
            track.field = field;
            s.data.tracks.push_back(track);
        }
        if (!sequencerKey(index)) {
            s.data = before;
            s.undo.resize(undoDepth);
            return;
        }
    }
    s.undo.resize(undoDepth);   // one undo step for the whole move
    sequencerEdit(before);
    s.status = "Auto-keyed " + alias + " at " + std::to_string(s.playhead).substr(0, 5) + " s";
}

void Editor::drawSequencerWindow() {
    auto& s = m_sequencer;
    ImGui::SetNextWindowSize(ImVec2(900, 360), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Sequencer", &s.open)) {
        s.focused = false;
        ImGui::End();
        return;
    }
    s.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const auto& theme = gui::currentTheme();
    if (!m_hasProject) {
        ImGui::TextDisabled("Open a project to edit its sequences.");
        ImGui::End();
        return;
    }

    // ---- File ----
    ImGui::SetNextItemWidth(260);
    ImGui::InputText("##file", s.newFile, sizeof(s.newFile));
    ImGui::SetItemTooltip("A .swsequence in Content, such as Sequences/intro.swsequence");
    ImGui::SameLine();
    if (gui::button("Open")) openSequence(s.newFile);
    ImGui::SameLine();
    if (gui::button("New")) {
        std::string why;
        const std::string file = s.newFile;
        if (!shockwave::checkRelativePath(file, why) || fs::path(file).extension() != ".swsequence") {
            s.status = "A new sequence needs a Content path ending .swsequence";
        } else if (fs::exists(m_project.assetFolder / file)) {
            s.status = file + " exists: Open it instead";
        } else if (s.dirty) {
            s.status = "Save or revert " + s.file + " first";
        } else {
            endSequencePreview();
            s.file = file;
            s.data = SequenceData{};
            s.data.duration = 10;
            s.loaded = true;
            s.dirty = true;
            s.error.clear();
            s.undo.clear();
            s.redo.clear();
            s.playhead = 0;
            s.status = "New sequence: bind entities from the selection, then add tracks";
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!s.loaded || playing());
    if (gui::button(s.dirty ? "Save*" : "Save")) saveSequence();
    ImGui::SameLine();
    if (gui::button("Revert") && !s.file.empty()) {
        s.dirty = false;
        openSequence(s.file);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(s.undo.empty());
    if (gui::button("Undo")) sequencerUndo(false);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(s.redo.empty());
    if (gui::button("Redo")) sequencerUndo(true);
    ImGui::EndDisabled();
    if (!s.file.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s%s", s.file.c_str(), s.dirty ? " (changed)" : "");
    }
    if (!s.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(theme.error));
        ImGui::TextWrapped("%s", s.error.c_str());
        ImGui::PopStyleColor();
    }
    if (!s.loaded) {
        ImGui::TextDisabled("Open a sequence, or type a new path and press New. Inspector: Edit in Sequencer.");
        ImGui::End();
        return;
    }
    if (playing()) {
        endSequencePreview();
        ImGui::TextDisabled("Playing: the Inspector's Play sequence button plays it in the game. Stop to edit.");
        ImGui::End();
        return;
    }

    // ---- Transport and options ----
    const float frame = shockwave::kSequenceSnap;
    if (gui::button("|<")) s.playhead = 0;
    ImGui::SameLine();
    if (gui::button(s.playing ? "Pause" : "Play")) {
        s.playing = !s.playing;
        if (s.playing && s.playhead >= s.data.duration) s.playhead = 0;
    }
    ImGui::SetItemTooltip("Plays the preview in the viewport (no events or sound)");
    ImGui::SameLine();
    if (gui::button(">|")) s.playhead = s.data.duration;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::DragFloat("##time", &s.playhead, 0.01f, 0.0f, s.data.duration, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    float duration = s.data.duration;
    ImGui::DragFloat("##duration", &duration, 0.05f, frame, shockwave::kSequenceMaxDuration, "of %.2f s");
    if (ImGui::IsItemActivated()) s.dragStart = s.data;
    if (duration != s.data.duration) {
        // Not shorter than the last thing in it.
        float last = frame;
        for (int row = 0; row < int(s.data.tracks.size()); ++row)
            for (size_t i = 0; i < itemCount(s.data, row); ++i) last = std::max(last, *itemTime(s.data, row, i));
        for (const int row : kSpecialRows)
            for (size_t i = 0; i < itemCount(s.data, row); ++i) last = std::max(last, *itemTime(s.data, row, i));
        s.data.duration = std::clamp(duration, last, shockwave::kSequenceMaxDuration);
        s.previewedAt = -1;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && s.dragStart) {
        sequencerEdit(*s.dragStart);
        s.dragStart.reset();
    }
    ImGui::SetItemTooltip("The sequence's duration");
    ImGui::SameLine();
    ImGui::Checkbox("Snap", &s.snap);
    ImGui::SetItemTooltip("Keys and the playhead snap to 1/30 s");
    ImGui::SameLine();
    ImGui::Checkbox("Auto-key", &s.autoKey);
    ImGui::SetItemTooltip("While previewing, moving a bound entity with the gizmo keys its position and rotation\n"
                          "(and scale, when it has a scale track) at the playhead");
    ImGui::SameLine();
    if (ImGui::Checkbox("Look through", &s.lookThrough)) s.previewedAt = -1;
    ImGui::SetItemTooltip("While previewing, the viewport shows the sequence's camera and letterbox");
    ImGui::SameLine();
    bool preview = s.previewing;
    if (ImGui::Checkbox("Preview", &preview)) {
        if (preview)
            sequencerShow();
        else
            endSequencePreview();
    }
    ImGui::SetItemTooltip("Shows the sequence at the playhead in the viewport. The scene as authored comes back\n"
                          "when the preview ends, and before saving, Play or undo. Scene edits made while\n"
                          "previewing are thrown away, except gizmo moves Auto-key records.");
    ImGui::SameLine();
    ImGui::BeginDisabled(!selected().valid());
    if (gui::button("Bind selected")) sequencerAddBinding(selected());
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Adds the selected entity to the sequence, found by its Name (B)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::SliderFloat("##zoom", &s.pixelsPerSecond, 10, 800, "%.0f px/s", ImGuiSliderFlags_Logarithmic);

    if (s.playing) {
        s.playhead += float(m_frameDt);
        if (s.playhead >= s.data.duration) {
            s.playhead = s.data.duration;
            s.playing = false;
        }
        if (!s.previewing) sequencerShow();
    }
    if (s.previewing) sequencerShow();

    // ---- Problems and status ----
    {
        std::vector<shockwave::Diagnostic> problems;
        shockwave::validateSequence(
            s.data, s.previewBase ? *s.previewBase : m_world, &engine().assets(), s.file, problems);
        for (const auto& p : problems) {
            ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(p.error() ? theme.error : theme.warning));
            ImGui::TextWrapped("%s", p.text().c_str());
            ImGui::PopStyleColor();
        }
    }
    if (!s.status.empty()) ImGui::TextDisabled("%s", s.status.c_str());

    drawSequencerTimeline();
    drawSequencerKeyPopup();
    ImGui::End();
}

void Editor::drawSequencerTimeline() {
    auto& s = m_sequencer;
    auto& d = s.data;
    const auto& theme = gui::currentTheme();
    const float rowH = ImGui::GetFrameHeight();
    const float rulerH = rowH;
    const float leftW = 240;

    // Rows: each binding, then its tracks; tracks naming no binding; then the special rows.
    struct Line {
        int row;   // >= 0 track, < 0 special, kBinding with binding index
        int binding = -1;
    };
    constexpr int kBinding = -100;
    std::vector<Line> lines;
    std::vector<bool> placed(d.tracks.size(), false);
    for (size_t b = 0; b < d.bindings.size(); ++b) {
        lines.push_back({kBinding, int(b)});
        for (size_t t = 0; t < d.tracks.size(); ++t)
            if (d.tracks[t].alias == d.bindings[b].alias) {
                lines.push_back({int(t)});
                placed[t] = true;
            }
    }
    for (size_t t = 0; t < d.tracks.size(); ++t)
        if (!placed[t]) lines.push_back({int(t)});
    for (const int row : kSpecialRows) lines.push_back({row});

    ImGui::BeginChild("##timeline", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, leftW + 100);
    const float timelineW = width - leftW;
    shockwave::SequenceView view{origin.x + leftW, s.scroll, std::max(s.pixelsPerSecond, 1.0f)};
    // Keep the scroll within the sequence.
    const float visible = timelineW / view.pixelsPerSecond;
    s.scroll = std::clamp(s.scroll, 0.0f, std::max(0.0f, d.duration - visible));
    view.start = s.scroll;

    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
    const ImU32 key = gui::semanticColorU32(theme.accent);
    const ImU32 selectedColor = gui::semanticColorU32(theme.secondary);
    const ImU32 playheadColor = gui::semanticColorU32(theme.error);
    const ImU32 rowShade = ImGui::GetColorU32(ImGuiCol_FrameBg);
    const float totalH = rulerH + rowH * float(lines.size());
    const float right = origin.x + width;

    // ---- Ruler ----
    const float step = shockwave::rulerStep(view.pixelsPerSecond);
    for (float t = std::floor(view.start / step) * step; t <= d.duration + 1e-4f; t += step) {
        const float x = shockwave::timeToPixel(view, t);
        if (x < view.left - 1 || x > right) continue;
        draw->AddLine(ImVec2(x, origin.y + rulerH * 0.5f), ImVec2(x, origin.y + totalH), border);
        char label[32];
        std::snprintf(label, sizeof(label), step < 1 ? "%.1f" : "%.0f", double(t));
        draw->AddText(ImVec2(x + 3, origin.y), dim, label);
    }
    const float endX = shockwave::timeToPixel(view, d.duration);
    if (endX <= right) draw->AddLine(ImVec2(endX, origin.y), ImVec2(endX, origin.y + totalH), dim, 2);

    // ---- Left column ----
    for (size_t li = 0; li < lines.size(); ++li) {
        const Line& line = lines[li];
        const float y = origin.y + rulerH + rowH * float(li);
        if (li % 2 == 1) draw->AddRectFilled(ImVec2(origin.x, y), ImVec2(right, y + rowH), rowShade);
        ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
        ImGui::PushID(int(li));
        if (line.row == kBinding) {
            const auto& b = d.bindings[size_t(line.binding)];
            const Entity e = sequencerBound(b.alias);
            std::string label = b.alias + "  (" + b.target + ")";
            if (b.kind == shockwave::SequenceBinding::Kind::Spawn) label = b.alias + "  spawns " + b.target;
            if (ImGui::Selectable(label.c_str(), e.valid() && e == selected(), 0, ImVec2(leftW - 4, rowH)) && e.valid())
                select(e);
            if (ImGui::BeginPopupContextItem("binding")) {
                if (ImGui::BeginMenu("Add track", e.valid())) {
                    for (const auto& info : shockwave::registeredComponents()) {
                        if (!info.has(s.previewBase ? *s.previewBase : m_world, e)) continue;
                        if (!ImGui::BeginMenu(info.name.c_str())) continue;
                        for (const auto& f : info.fields)
                            if (shockwave::keyableField(f) && ImGui::MenuItem(f.name.c_str()))
                                sequencerAddTrack(b.alias, info.name, f.name);
                        ImGui::EndMenu();
                    }
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem("Remove binding and its tracks")) {
                    const SequenceData before = d;
                    const std::string alias = b.alias;
                    std::erase_if(d.tracks, [&](const auto& t) { return t.alias == alias; });
                    for (auto& c : d.cameras)
                        if (c.alias == alias) c.alias.clear();
                    for (auto& a : d.audio)
                        if (a.on == alias) a.on.clear();
                    d.bindings.erase(d.bindings.begin() + line.binding);
                    s.row = s.item = -1;
                    sequencerEdit(before);
                }
                ImGui::EndPopup();
            }
        } else if (line.row >= 0) {
            const auto& t = d.tracks[size_t(line.row)];
            const std::string label = "    " + t.component + "." + t.field + (d.binding(t.alias) ? "" : "  (unbound)");
            if (ImGui::Selectable(label.c_str(), s.row == line.row, 0, ImVec2(leftW - 4, rowH))) {
                s.row = line.row;
                s.item = -1;
            }
            if (ImGui::BeginPopupContextItem("track")) {
                if (ImGui::MenuItem("Key at playhead", "K")) sequencerKey(size_t(line.row));
                if (ImGui::MenuItem("Delete track")) {
                    const SequenceData before = d;
                    d.tracks.erase(d.tracks.begin() + line.row);
                    s.row = s.item = -1;
                    sequencerEdit(before);
                }
                ImGui::EndPopup();
            }
        } else {
            if (ImGui::Selectable(rowName(line.row), s.row == line.row, 0, ImVec2(leftW - 4, rowH))) {
                s.row = line.row;
                s.item = -1;
            }
            if (ImGui::BeginPopupContextItem("special")) {
                const float at = std::clamp(s.snap ? shockwave::snapTime(s.playhead) : s.playhead, 0.0f, d.duration);
                const SequenceData before = d;
                bool added = false;
                if (line.row == kCameraRow) {
                    if (ImGui::MenuItem("Cut to none (the game's camera)")) {
                        d.cameras.push_back({at, ""});
                        added = true;
                    }
                    for (const auto& b : d.bindings) {
                        const Entity e = sequencerBound(b.alias);
                        const bool camera =
                            e.valid() && (s.previewBase ? *s.previewBase : m_world).has<shockwave::Camera>(e);
                        if (camera && ImGui::MenuItem(("Cut to " + b.alias).c_str())) {
                            d.cameras.push_back({at, b.alias});
                            added = true;
                        }
                        if (camera && ImGui::MenuItem(("Blend to " + b.alias + " over 1 s").c_str())) {
                            d.cameras.push_back({at, b.alias, 1.0f});
                            added = true;
                        }
                    }
                } else if (line.row == kLetterboxRow) {
                    if (ImGui::MenuItem("Bars in (fade 1 s)")) {
                        d.letterbox.push_back({at, true, 1.0f});
                        added = true;
                    }
                    if (ImGui::MenuItem("Bars out (fade 1 s)")) {
                        d.letterbox.push_back({at, false, 1.0f});
                        added = true;
                    }
                } else if (line.row == kAudioRow) {
                    ImGui::TextDisabled("A clip in Content:");
                    ImGui::SetNextItemWidth(240);
                    ImGui::InputText("##clip", s.text, sizeof(s.text));
                    if (ImGui::MenuItem("Add sound here") && s.text[0]) {
                        shockwave::SequenceAudio a;
                        a.time = at;
                        a.clip = s.text;
                        d.audio.push_back(a);
                        added = true;
                    }
                } else if (line.row == kSubtitleRow || line.row == kEventRow) {
                    ImGui::TextDisabled(line.row == kEventRow ? "Event name:" : "Text key:");
                    ImGui::SetNextItemWidth(240);
                    ImGui::InputText("##name", s.text, sizeof(s.text));
                    const std::string name = s.text;
                    const bool ok = line.row == kEventRow ? validIdentifier(name) : !name.empty();
                    if (ImGui::MenuItem(
                            line.row == kEventRow ? "Add event here" : "Add subtitle here (2 s)", nullptr, false, ok)) {
                        if (line.row == kEventRow)
                            d.events.push_back({at, name});
                        else
                            d.subtitles.push_back({at, name, 2.0f});
                        added = true;
                    }
                }
                if (added) {
                    // The new line goes in time order; a camera or letterbox line at a taken time is refused.
                    const int row = line.row;
                    size_t i = itemCount(d, row) - 1;
                    bool clash = false;
                    if (strictRow(row))
                        for (size_t j = 0; j + 1 < itemCount(d, row); ++j)
                            clash |= std::abs(*itemTime(d, row, j) - at) < shockwave::kSequenceSameTime;
                    if (clash) {
                        d = before;
                        s.status = std::string(rowName(row)) + ": a line is at that time already";
                    } else {
                        moveItem(d, row, i, at);
                        s.row = row;
                        s.item = int(i);
                        sequencerEdit(before);
                    }
                }
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }

    // ---- Items ----
    auto rowY = [&](size_t li) { return origin.y + rulerH + rowH * float(li); };
    auto itemRect = [&](int row, size_t i, float y, ImVec2& a, ImVec2& b) {
        const float x0 = shockwave::timeToPixel(view, *itemTime(d, row, i));
        const float x1 = shockwave::timeToPixel(view, itemEnd(d, row, i));
        if (x1 - x0 < 8) {   // a marker
            a = ImVec2(x0 - 5, y + 2);
            b = ImVec2(x0 + 5, y + rowH - 2);
        } else {
            a = ImVec2(x0, y + 2);
            b = ImVec2(x1, y + rowH - 2);
        }
    };
    draw->PushClipRect(ImVec2(view.left, origin.y), ImVec2(right, origin.y + totalH), true);
    for (size_t li = 0; li < lines.size(); ++li) {
        const int row = lines[li].row;
        if (row == kBinding) continue;
        const float y = rowY(li);
        const float mid = y + rowH * 0.5f;
        for (size_t i = 0; i < itemCount(d, row); ++i) {
            const bool sel = s.row == row && s.item == int(i);
            const ImU32 color = sel ? selectedColor : key;
            if (row >= 0) {   // a key: a diamond
                const float x = shockwave::timeToPixel(view, *itemTime(d, row, i));
                const float r = rowH * 0.3f;
                const ImVec2 p[4] = {{x, mid - r}, {x + r, mid}, {x, mid + r}, {x - r, mid}};
                draw->AddConvexPolyFilled(p, 4, color);
                if (i + 1 < itemCount(d, row)) {   // the segment to the next key, by interpolation
                    const float x2 = shockwave::timeToPixel(view, *itemTime(d, row, i + 1));
                    draw->AddLine(ImVec2(x + r, mid), ImVec2(x2 - r, mid), dim);
                }
                continue;
            }
            ImVec2 a, b;
            itemRect(row, i, y, a, b);
            if (b.x - a.x <= 10) {
                draw->AddRectFilled(a, b, color);
            } else {
                draw->AddRectFilled(a, b, (color & 0x00ffffffu) | 0x60000000u);
                draw->AddRect(a, b, color);
                if (row == kCameraRow && d.cameras[i].blend > 0) {   // the blend's ramp
                    const float bx = shockwave::timeToPixel(view, d.cameras[i].time + d.cameras[i].blend);
                    draw->AddTriangleFilled(
                        ImVec2(a.x, b.y), ImVec2(std::min(bx, b.x), a.y), ImVec2(std::min(bx, b.x), b.y), color);
                }
            }
            const std::string label = itemLabel(d, row, i);
            draw->AddText(
                ImVec2(std::max(a.x, view.left) + 6, y + (rowH - ImGui::GetTextLineHeight()) * 0.5f), textColor,
                label.c_str());
        }
    }
    // The playhead
    const float px = shockwave::timeToPixel(view, s.playhead);
    draw->AddLine(ImVec2(px, origin.y), ImVec2(px, origin.y + totalH), playheadColor, 2);
    draw->AddTriangleFilled(
        ImVec2(px - 6, origin.y), ImVec2(px + 6, origin.y), ImVec2(px, origin.y + 8), playheadColor);
    draw->PopClipRect();

    // ---- Mouse on the timeline ----
    ImGui::SetCursorScreenPos(ImVec2(view.left, origin.y));
    ImGui::InvisibleButton(
        "##area", ImVec2(std::max(timelineW, 1.0f), std::max(totalH, 1.0f)),
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImVec2 mouse = ImGui::GetMousePos();
    auto timeAt = [&](float x) {
        const float t = shockwave::pixelToTime(view, x);
        return std::clamp(s.snap ? shockwave::snapTime(t) : t, 0.0f, d.duration);
    };
    auto hit = [&](int& row, int& item) {
        row = item = -1;
        const int li = int(std::floor((mouse.y - origin.y - rulerH) / rowH));
        if (mouse.y < origin.y + rulerH || li < 0 || li >= int(lines.size()) || lines[size_t(li)].row == kBinding)
            return false;
        row = lines[size_t(li)].row;
        // The nearest marker or key within 6 px wins over a block it sits in.
        float best = 7;
        for (size_t i = 0; i < itemCount(d, row); ++i) {
            const float dx = std::abs(shockwave::timeToPixel(view, *itemTime(d, row, i)) - mouse.x);
            if (dx < best) best = dx, item = int(i);
        }
        if (item < 0 && row < 0)
            for (size_t i = 0; i < itemCount(d, row); ++i) {
                ImVec2 a, b;
                itemRect(row, i, rowY(size_t(li)), a, b);
                if (mouse.x >= a.x && mouse.x <= b.x) item = int(i);
            }
        return item >= 0;
    };
    if (ImGui::IsItemHovered()) {
        // Wheel: scroll in time; Ctrl+wheel: zoom about the mouse.
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0) {
            if (ImGui::GetIO().KeyCtrl) {
                const float at = shockwave::pixelToTime(view, mouse.x);
                s.pixelsPerSecond = std::clamp(s.pixelsPerSecond * (wheel > 0 ? 1.2f : 1 / 1.2f), 10.0f, 800.0f);
                s.scroll = at - (mouse.x - view.left) / s.pixelsPerSecond;
            } else {
                s.scroll -= wheel * 40 / s.pixelsPerSecond;
            }
        }
        int row, item;
        if (hit(row, item))
            ImGui::SetTooltip(
                "%s at %.3f s", itemLabel(d, row, size_t(item)).c_str(), double(*itemTime(d, row, size_t(item))));
    }
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        int row, item;
        if (hit(row, item)) {
            s.row = row;
            s.item = item;
            s.dragging = true;
            s.dragStart = d;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                s.dragging = false;
                s.dragStart.reset();
                ImGui::OpenPopup("Sequencer item");
            }
        } else {
            s.scrubbing = true;
        }
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (s.scrubbing) {
            s.playhead = timeAt(mouse.x);
            s.playing = false;
            sequencerShow();   // scrubbing previews
        } else if (s.dragging && s.item >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2)) {
            size_t i = size_t(s.item);
            if (moveItem(d, s.row, i, timeAt(mouse.x))) {
                s.item = int(i);
                s.previewedAt = -1;
            }
        }
    }
    if (ImGui::IsItemDeactivated()) {
        if (s.dragging && s.dragStart && !sameData(*s.dragStart, d)) sequencerEdit(*s.dragStart);
        s.dragging = s.scrubbing = false;
        s.dragStart.reset();
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        int row, item;
        if (hit(row, item)) {
            s.row = row;
            s.item = item;
            ImGui::OpenPopup("Sequencer item menu");
        }
    }
    if (ImGui::BeginPopup("Sequencer item menu")) {
        if (s.item >= 0 && size_t(s.item) < itemCount(d, s.row)) {
            if (s.row >= 0) {
                auto& k = d.tracks[size_t(s.row)].keys[size_t(s.item)];
                ImGui::TextDisabled("Into this key:");
                for (const auto interp :
                     {shockwave::SequenceInterp::Default, shockwave::SequenceInterp::Step,
                      shockwave::SequenceInterp::Linear, shockwave::SequenceInterp::Smooth}) {
                    if (ImGui::MenuItem(interpName(interp), nullptr, k.interp == interp) && k.interp != interp) {
                        const SequenceData before = d;
                        k.interp = interp;
                        sequencerEdit(before);
                    }
                }
                ImGui::Separator();
            }
            bool openEdit = false;
            if (ImGui::MenuItem("Edit...")) openEdit = true;
            if (ImGui::MenuItem("Move to playhead")) {
                const SequenceData before = d;
                size_t i = size_t(s.item);
                if (moveItem(d, s.row, i, timeAt(px))) {
                    s.item = int(i);
                    sequencerEdit(before);
                }
            }
            if (ImGui::MenuItem("Delete", "Del")) {
                const SequenceData before = d;
                deleteItem(d, s.row, size_t(s.item));
                s.item = -1;
                sequencerEdit(before);
            }
            ImGui::EndPopup();
            if (openEdit) ImGui::OpenPopup("Sequencer item");
        } else {
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();

    // Keys while the panel is focused and nothing is being typed.
    if (m_sequencer.focused && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_K, false)) {
            if (s.row >= 0) {
                sequencerKey(size_t(s.row));
            } else {   // every track of the selected entity
                const std::string alias = sequencerAliasFor(selected());
                const SequenceData before = d;
                const size_t depth = s.undo.size();
                for (size_t t = 0; t < d.tracks.size(); ++t)
                    if (!alias.empty() && d.tracks[t].alias == alias) sequencerKey(t);
                if (s.undo.size() > depth) {
                    s.undo.resize(depth);
                    sequencerEdit(before);
                }
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && s.item >= 0 && size_t(s.item) < itemCount(d, s.row)) {
            const SequenceData before = d;
            deleteItem(d, s.row, size_t(s.item));
            s.item = -1;
            sequencerEdit(before);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) s.playing = !s.playing;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) s.playhead = std::max(0.0f, s.playhead - shockwave::kSequenceSnap);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
            s.playhead = std::min(d.duration, s.playhead + shockwave::kSequenceSnap);
        if (ImGui::IsKeyPressed(ImGuiKey_B, false) && selected().valid()) sequencerAddBinding(selected());
    }
}

// The value of a key (with the Inspector's own widget for its field), or the details of a
// camera, letterbox, sound, subtitle or event line.
void Editor::drawSequencerKeyPopup() {
    auto& s = m_sequencer;
    auto& d = s.data;
    auto& before = s.popupBefore;
    auto& scratch = s.keyScratch;
    auto& scratchEntity = s.keyEntity;
    if (!ImGui::BeginPopup("Sequencer item")) {
        if (before) {   // closed: one undo step for whatever changed
            if (!sameData(*before, d)) sequencerEdit(*before);
            before.reset();
        }
        return;
    }
    if (!before) {
        before = d;
        scratch = shockwave::World{};
        scratchEntity = kNullEntity;
        s.keyTrack = s.row;
    }
    if (s.item < 0 || size_t(s.item) >= itemCount(d, s.row)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const size_t i = size_t(s.item);
    float time = *itemTime(d, s.row, i);
    ImGui::SetNextItemWidth(120);
    if (ImGui::DragFloat("Time", &time, 0.01f, 0.0f, d.duration, "%.3f s", ImGuiSliderFlags_AlwaysClamp)) {
        size_t moved = i;
        if (moveItem(d, s.row, moved, s.snap ? shockwave::snapTime(time) : time)) s.item = int(moved);
    }
    const size_t at = size_t(s.item);
    if (s.row >= 0) {
        auto& track = d.tracks[size_t(s.row)];
        auto& k = track.keys[at];
        const shockwave::ComponentInfo* info = shockwave::trackComponent(track);
        const shockwave::Field* field = shockwave::trackField(track);
        if (!info || !field) {
            ImGui::TextDisabled("%s.%s isn't a registered field", track.component.c_str(), track.field.c_str());
        } else {
            // The value in a component of a scratch world, edited with the Inspector's widget.
            if (!scratchEntity.valid() || s.keyTrack != s.row) {
                scratch = shockwave::World{};
                s.keyTrack = s.row;
                scratchEntity = scratch.create();
                info->add(scratch, scratchEntity);
            }
            char* component = static_cast<char*>(info->get(scratch, scratchEntity));
            std::vector<std::string> warnings;
            shockwave::parseFieldValue(*field, k.value, component + field->offset, engine().assets(), warnings);
            m_sequencer.noSceneUndo = true;
            if (gui::beginPropertyGrid("##key")) {
                drawField(*field, component + field->offset, scratchEntity);
                ImGui::EndTable();
            }
            m_sequencer.noSceneUndo = false;
            const std::string value = shockwave::fieldValueText(*field, component + field->offset, &engine().assets());
            if (value != k.value) {
                k.value = value;
                s.previewedAt = -1;
            }
            ImGui::TextDisabled("%s", k.value.c_str());
        }
    } else if (s.row == kCameraRow) {
        auto& c = d.cameras[at];
        if (ImGui::BeginCombo("Camera", c.alias.empty() ? "none" : c.alias.c_str())) {
            if (ImGui::Selectable("none", c.alias.empty())) c.alias.clear();
            for (const auto& b : d.bindings)
                if (ImGui::Selectable(b.alias.c_str(), c.alias == b.alias)) c.alias = b.alias;
            ImGui::EndCombo();
        }
        ImGui::DragFloat("Blend", &c.blend, 0.01f, 0.0f, 60.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("0: a cut");
    } else if (s.row == kLetterboxRow) {
        auto& l = d.letterbox[at];
        ImGui::Checkbox("Bars on", &l.on);
        ImGui::DragFloat("Fade", &l.fade, 0.01f, 0.0f, 60.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
    } else if (s.row == kAudioRow) {
        auto& a = d.audio[at];
        char clip[256];
        std::snprintf(clip, sizeof(clip), "%s", a.clip.c_str());
        if (ImGui::InputText("Clip", clip, sizeof(clip))) a.clip = clip;
        if (ImGui::BeginCombo("Category", a.category.c_str())) {
            for (const char* c : {"effects", "music", "voice", "ui"})
                if (ImGui::Selectable(c, a.category == c)) a.category = c;
            ImGui::EndCombo();
        }
        ImGui::SliderFloat("Volume", &a.volume, 0.0f, 1.0f);
        if (ImGui::BeginCombo("On", a.on.empty() ? "(not positioned)" : a.on.c_str())) {
            if (ImGui::Selectable("(not positioned)", a.on.empty())) a.on.clear();
            for (const auto& b : d.bindings)
                if (ImGui::Selectable(b.alias.c_str(), a.on == b.alias)) a.on = b.alias;
            ImGui::EndCombo();
        }
        char key[128];
        std::snprintf(key, sizeof(key), "%s", a.subtitle.c_str());
        if (ImGui::InputText("Subtitle key", key, sizeof(key))) a.subtitle = key;
        ImGui::DragFloat("Subtitle for", &a.subtitleFor, 0.05f, 0.0f, 600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        if (!a.subtitle.empty() && a.subtitleFor <= 0) a.subtitleFor = 1;
    } else if (s.row == kSubtitleRow) {
        auto& t = d.subtitles[at];
        char key[128];
        std::snprintf(key, sizeof(key), "%s", t.key.c_str());
        if (ImGui::InputText("Text key", key, sizeof(key)) && key[0]) t.key = key;
        ImGui::DragFloat("For", &t.duration, 0.05f, 0.05f, 600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
    } else if (s.row == kEventRow) {
        auto& e = d.events[at];
        char name[128];
        std::snprintf(name, sizeof(name), "%s", e.name.c_str());
        if (ImGui::InputText("Name", name, sizeof(name)) && validIdentifier(name)) e.name = name;
        ImGui::TextDisabled("Game code and Sequence.OnEvent circuits react to it by name");
    }
    if (ImGui::Button("Done")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ---- --sequencer-test ------------------------------------------------------------------------
// The smoke test (Tests/SequencerEditorCheck.cmake): with the panel's own code, on the
// sequence --sequencer opened, scrub (the bound entity moves in the viewport's world), bind
// the selected entity, add a track and a key at the playhead, an event and a camera cut,
// undo and redo, end the preview (the scene must be exactly as before) and save; the file
// must read back with the edits. The panel is drawn every frame meanwhile. Prints one line;
// exit 1 on any problem.
void Editor::runSequencerTest() {
    static int frame = 0;
    static std::vector<std::string> problems;
    static std::string sceneBefore;
    static size_t undoBefore = 0;
    auto& s = m_sequencer;
    if (++frame < 3) return;
    auto fail = [&](const std::string& why) { problems.push_back(why); };
    auto sceneText = [&](const shockwave::World& w) {
        std::ostringstream out;
        shockwave::writeScene(out, w, engine().assets());
        return out.str();
    };
    auto finish = [&]() {
        for (const auto& p : problems) std::fprintf(stderr, "sequencer: %s\n", p.c_str());
        std::printf(
            "sequencer: scrubbed, bound, keyed, undone and redone, preview restored, saved %s; %s\n", s.file.c_str(),
            problems.empty() ? "ok" : "FAILED");
        std::fflush(stdout);
        m_options.sequencerTest = false;
        m_exitCode = problems.empty() ? 0 : 1;
        engine().quit();
    };
    if (frame == 3) {
        if (!s.open || !s.loaded) return fail("--sequencer didn't open a sequence: " + s.error + s.status), finish();
        if (s.data.tracks.empty() || s.data.bindings.empty())
            return fail("the sequence has no tracks to scrub"), finish();
        sceneBefore = sceneText(m_world);
        undoBefore = m_undo.size();
        // Scrub to the middle: the first track's entity takes the sequence's value.
        const auto& track = s.data.tracks[0];
        const Entity e = sequencerBound(track.alias);
        const auto* info = shockwave::trackComponent(track);
        const auto* field = shockwave::trackField(track);
        if (!e.valid() || !info || !field) return fail("the first track's entity isn't in the scene"), finish();
        const std::string authored =
            shockwave::fieldValueText(*field, static_cast<const char*>(info->getConst(m_world, e)) + field->offset);
        s.playhead = s.data.duration * 0.5f;
        sequencerShow();
        if (!s.previewing || s.preview.tracks == 0) fail("scrubbing didn't preview");
        const std::string shown =
            shockwave::fieldValueText(*field, static_cast<const char*>(info->getConst(m_world, e)) + field->offset);
        if (shown == authored) fail("scrubbing to the middle left " + track.alias + " " + track.field + " as authored");
        if (m_undo.size() != undoBefore) fail("the preview made a scene undo step");
        return;
    }
    if (frame == 5) {
        // Bind an entity that isn't bound yet, add a scale track (it keys at the playhead),
        // then K on the first track at another time, an event and a cut.
        Entity unbound = kNullEntity;
        m_world.forEachEntity([&](Entity e) {
            if (!unbound.valid() && m_world.has<shockwave::Name>(e) && m_world.has<shockwave::Transform>(e) &&
                sequencerAliasFor(e).empty() && !m_world.has<shockwave::SequencePlayer>(e))
                unbound = e;
        });
        if (!unbound.valid()) return fail("no unbound entity to bind"), finish();
        select(unbound);
        const size_t bindings = s.data.bindings.size(), tracks = s.data.tracks.size(), keys = s.data.keyCount();
        if (!sequencerAddBinding(unbound)) fail("binding failed: " + s.status);
        const std::string alias = sequencerAliasFor(unbound);
        if (!sequencerAddTrack(alias, "Transform", "scale")) fail("adding a track failed: " + s.status);
        s.playhead = 0.25f;
        sequencerShow();
        if (!sequencerKey(0)) fail("K failed: " + s.status);
        const SequenceData before = s.data;
        s.data.events.push_back({0.5f, "panel_event"});
        sequencerEdit(before);
        if (s.data.bindings.size() != bindings + 1 || s.data.tracks.size() != tracks + 1 ||
            s.data.keyCount() != keys + 2)
            fail("the edits didn't add a binding, a track and two keys");
        // Undo all four, redo all four.
        const std::string edited = shockwave::sequenceText(s.data);
        for (int n = 0; n < 4; ++n) sequencerUndo(false);
        if (s.data.bindings.size() != bindings || s.data.keyCount() != keys) fail("undo didn't take the edits back");
        for (int n = 0; n < 4; ++n) sequencerUndo(true);
        if (shockwave::sequenceText(s.data) != edited) fail("redo didn't give the edits back");
        // A key moved by the pure helper, as a drag does, and snapped.
        size_t moved = 0;
        if (!shockwave::moveKey(s.data.tracks[0], 0, shockwave::snapTime(0.01f), s.data.duration, &moved))
            fail("moving the first key to 0 failed");
        return;
    }
    if (frame == 8) {
        endSequencePreview();
        if (s.previewing) fail("the preview didn't end");
        if (sceneText(m_world) != sceneBefore) fail("ending the preview didn't put the scene back as it was");
        if (m_undo.size() != undoBefore) fail("the panel's edits made scene undo steps");
        if (!saveSequence()) fail("saving failed: " + s.status);
        SequenceData saved;
        shockwave::Diagnostic error;
        if (!shockwave::readSequence(m_project.assetFolder / s.file, s.file, saved, error))
            fail("the saved file doesn't read: " + error.text());
        else if (shockwave::sequenceText(saved) != shockwave::sequenceText(s.data))
            fail("the saved file isn't what the panel holds");
        bool event = false;
        for (const auto& e : saved.events) event |= e.name == "panel_event";
        if (!event) fail("the saved file lacks the panel's event");
        return finish();
    }
}

}   // namespace editor
