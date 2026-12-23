// Window > Procedural graphs (PG2, docs/Procedural.md): a node editor for .swpcg files, with
// a live preview in the viewport and a look at the points on any node's wires. What an edit
// does to the graph is PcgEdit.h's; this draws it.
//
// The preview runs the graph in the background on a copy of the scene and only draws the
// result: Generate, here or in the Inspector, is what puts things in the scene.
#include "Editor.h"
#include "GraphEditor.h"
#include "PcgEdit.h"

#include <Engine/Hierarchy.h>
#include <Engine/Prefab.h>
#include <GameFramework/PcgBake.h>
#include <Procedural/PcgComponents.h>
#include <UI/Gui.h>

#include <imgui_node_editor.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <sstream>

namespace ed = ax::NodeEditor;

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;
using shockwave::Entity;
using shockwave::PcgPinDesc;
using shockwave::PcgPointSet;
using shockwave::PcgType;
using shockwave::PcgVolume;

struct PcgEditorState {
    PcgEdit edit;
    std::string pendingOpen;   // opening another graph with unsaved changes asks first

    // The canvas. Nodes keep their ids by name, so undo and renames don't lose the selection.
    ed::EditorContext* context = nullptr;
    std::map<std::string, uint32_t> ids;
    uint32_t nextId = 1;
    bool placeNodes = false;   // move the canvas' nodes to the document's positions next frame
    bool navigate = false;   // and show them all
    GraphAddMenu add;
    std::string selected;   // the one selected node
    std::string focusNode;
    std::string renaming, renameText;
    std::string clipboard;
    std::string newParam, newInput, newOutput;

    // The preview.
    bool preview = true;
    PcgPreviewClock clock;
    uint64_t revision = 0;   // of edit, when the clock last heard
    uint64_t nodeVersion = shockwave::pcgNodeVersion();   // that edit was compiled with
    struct Target {   // the volume it runs for, as it was
        Entity volume;
        glm::mat4 matrix{1.0f};
        glm::vec3 halfExtents{0.0f};
        int seed = 0;
        std::string params;
        bool operator==(const Target&) const = default;
    } target;
    std::unique_ptr<shockwave::PcgSource> source;   // the scene it reads
    Entity sourceVolume;
    double sourceAt = -1.0e9, sourceTook = 0.0;
    std::atomic<bool> stop{false};
    std::future<shockwave::PcgResult> run;
    shockwave::PcgResult result;   // the last one that finished
    bool finished = false;
    size_t runs = 0;
    std::map<std::string, shockwave::Bounds> sizes;   // of each prefab and model it places
    std::string colorBy = "density";

    void stopRun() {
        stop = true;
        if (run.valid()) run.wait();
        run = {};
        source.reset();
    }
    void forgetResult() {
        result = {};
        finished = false;
        sizes.clear();
    }
    ~PcgEditorState() {
        stopRun();
        if (context) ed::DestroyEditor(context);
    }
};

namespace {

constexpr size_t kMaxBoxes = 1500, kMaxCrosses = 4000;   // more is a blur, and slow

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ImVec4 typeColor(PcgType type) {
    const gui::Theme& t = gui::currentTheme();
    switch (type) {
    case PcgType::Points: return gui::semanticColor(t.circuitEntity);
    case PcgType::Spline: return gui::semanticColor(t.circuitRotation);
    case PcgType::Float:
    case PcgType::Int: return gui::semanticColor(t.circuitNumber);
    case PcgType::Bool: return gui::semanticColor(t.circuitBool);
    case PcgType::Vec3: return gui::semanticColor(t.circuitVector);
    case PcgType::String: return gui::semanticColor(t.circuitText);
    case PcgType::Asset: return gui::semanticColor(t.circuitAsset);
    }
    return gui::semanticColor(t.text);
}

// Descriptions are wrapped in the source; here the window wraps them.
std::string oneLine(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    return text;
}

class PcgGraphHost : public GraphEditorHost {
public:
    explicit PcgGraphHost(std::vector<std::string> graphs) : m_graphs(std::move(graphs)) {}
    std::vector<GraphNodeCategory> categories() const override {
        std::vector<GraphNodeCategory> categories{{"Source", true}, {"Sample", true}, {"Output", true}};
        std::set<std::string> seen{"Source", "Sample", "Output"};
        for (const auto& node : shockwave::allPcgNodes())
            if (seen.insert(node->category).second) categories.insert(categories.end() - 1, {node->category, true});
        if (!m_graphs.empty()) categories.push_back({"Graphs", true});
        return categories;
    }
    std::vector<GraphNodeCatalogEntry> catalog() const override {
        std::vector<GraphNodeCatalogEntry> entries;
        for (const auto& node : shockwave::allPcgNodes())
            entries.push_back({node->id, node->category, oneLine(node->description)});
        for (const std::string& graph : m_graphs)
            entries.push_back({"Graph " + graph, "Graphs", "The whole graph as one node"});
        return entries;
    }

private:
    std::vector<std::string> m_graphs;   // .swpcg files it could use
};

uint32_t idOf(PcgEditorState& s, const std::string& node) {
    auto [it, added] = s.ids.try_emplace(node, s.nextId);
    if (added) ++s.nextId;
    return it->second;
}

const std::string* nodeOf(const PcgEditorState& s, uint32_t id) {
    for (const auto& [name, each] : s.ids)
        if (each == id && s.edit.find(name) >= 0) return &name;
    return nullptr;
}

std::shared_ptr<const shockwave::PcgNodeDesc> descOf(const PcgEditorState& s, const std::string& node) {
    return s.edit.desc(node);
}

// A canvas pin as the graph knows it.
bool pinAt(const PcgEditorState& s, ed::PinId id, PcgEdit::Pin& pin) {
    const GraphPinRef ref = decodeGraphPin(id.Get());
    const std::string* node = nodeOf(s, ref.node);
    const auto desc = node ? descOf(s, *node) : nullptr;
    if (!desc) return false;
    const auto& pins = ref.output ? desc->outputs : desc->inputs;
    if (ref.index >= pins.size()) return false;
    pin = {*node, pins[ref.index].name, ref.output};
    return true;
}

int pinIndex(const std::vector<PcgPinDesc>& pins, const std::string& name) {
    for (size_t i = 0; i < pins.size(); ++i)
        if (pins[i].name == name) return static_cast<int>(i);
    return -1;
}

void resetCanvas(PcgEditorState& s) {
    if (s.context) ed::DestroyEditor(s.context);
    ed::Config config;
    config.SettingsFile = nullptr;   // positions live in the .swpcg's editor block
    s.context = ed::CreateEditor(&config);
    s.ids.clear();
    s.selected.clear();
    s.placeNodes = s.navigate = true;
}

const shockwave::PcgNodeRun* runOf(const PcgEditorState& s, const std::string& node) {
    for (const auto& run : s.result.nodes)
        if (run.name == node) return &run;
    return nullptr;
}

// What a node did, or for one that is a graph, all the nodes in that together.
struct NodeSummary {
    double ms = 0.0;
    size_t points = 0;
};
std::optional<NodeSummary> summaryOf(const PcgEditorState& s, const std::string& node) {
    if (!s.finished) return std::nullopt;
    if (const auto* run = runOf(s, node)) return NodeSummary{run->ms, run->points};
    std::optional<NodeSummary> sum;
    for (const auto& run : s.result.nodes) {
        if (!run.name.starts_with(node + "/")) continue;
        if (!sum) sum.emplace();
        sum->ms += run.ms;
    }
    if (!sum || !s.edit.program()) return sum;
    for (const auto& group : s.edit.program()->groups) {
        if (group.name != node) continue;
        for (const auto& [step, pin] : group.outputs)
            if (const auto* run = runOf(s, step); run && pin < run->outputs.size() && run->outputs[pin].points)
                sum->points += run->outputs[pin].points->size();
    }
    return sum;
}

const PcgPointSet* pointsOut(const PcgEditorState& s, const std::string& node) {
    if (s.edit.program())
        for (const auto& group : s.edit.program()->groups) {
            if (group.name != node) continue;
            for (const auto& [step, pin] : group.outputs)
                if (const auto* run = runOf(s, step); run && pin < run->outputs.size() && run->outputs[pin].points)
                    return run->outputs[pin].points.get();
        }
    if (const auto* run = runOf(s, node))
        for (const auto& value : run->outputs)
            if (value.points) return value.points.get();
    return nullptr;
}

// The points to look at for a node: what it made, or for one that only places things, what
// it was given.
const PcgPointSet* pointsAt(const PcgEditorState& s, const std::string& node, bool& given) {
    given = false;
    if (const auto* points = pointsOut(s, node)) return points;
    given = true;
    for (const auto& link : s.edit.links())
        if (link.to.node == node && link.type == PcgType::Points) return pointsOut(s, link.from.node);
    return nullptr;
}

// A value from 0 to 1 as a colour, from the theme's blue to its amber.
ImU32 rampColor(float t) {
    const gui::Theme& theme = gui::currentTheme();
    const ImVec4 low = theme.circuitEntity, high = theme.circuitVector;
    t = std::clamp(t, 0.0f, 1.0f);
    return gui::semanticColorU32(
        ImVec4(low.x + (high.x - low.x) * t, low.y + (high.y - low.y) * t, low.z + (high.z - low.z) * t, 1.0f));
}

// How big a prefab or model is, placed by a point with no turn or scale.
shockwave::Bounds sizeOf(const shockwave::PcgSpawn& spawn, const shockwave::Assets& assets) {
    shockwave::Bounds bounds;
    bool any = false;
    const auto include = [&](const shockwave::Bounds& box, const glm::mat4& matrix) {
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 corner(
                (i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y, (i & 4) ? box.max.z : box.min.z);
            const glm::vec3 at(matrix * glm::vec4(corner, 1.0f));
            bounds.min = any ? glm::min(bounds.min, at) : at;
            bounds.max = any ? glm::max(bounds.max, at) : at;
            any = true;
        }
    };
    if (!spawn.model.empty()) {
        if (const auto model = assets.model(assets.findModel(spawn.model)))
            include(model->data.bounds, glm::mat4(1.0f));
    } else if (const auto prefab = shockwave::prefabs().load(spawn.prefab)) {
        shockwave::World world;   // as bakePcgVolume places it: its root's turn and scale stay
        shockwave::Transform at;
        if (const auto* own = prefab->world.get<shockwave::Transform>(prefab->root)) at = *own;
        at.position = glm::vec3(0.0f);
        shockwave::spawnPrefab(world, prefab, &at);
        world.each<const shockwave::ModelRenderer>([&](Entity e, const shockwave::ModelRenderer& renderer) {
            if (const auto model = assets.model(renderer.model))
                include(model->data.bounds, shockwave::worldMatrix(world, e));
        });
        world.each<const shockwave::MeshRenderer>([&](Entity e, const shockwave::MeshRenderer& renderer) {
            if (const auto mesh = assets.meshData(renderer.mesh))
                include(shockwave::computeBounds(*mesh), shockwave::worldMatrix(world, e));
        });
    }
    if (!any) bounds = {glm::vec3(-0.25f), glm::vec3(0.25f)};   // nothing to see: a small box
    return bounds;
}

// Whether an asset can go in this pin or param.
bool assetFits(shockwave::AssetKind want, const std::string& name) {
    return want == shockwave::AssetKind::Other || shockwave::assetKindOf(name) == want;
}

}   // namespace

// ---- Opening and saving ------------------------------------------------------------------

void Editor::openPcgGraph(const std::string& path) {
    if (!m_pcgEditor) m_pcgEditor = std::make_shared<PcgEditorState>();
    PcgEditorState& s = *m_pcgEditor;
    m_showPcgGraphs = true;
    if (s.edit.dirty() && path != s.edit.path()) {
        s.pendingOpen = path;
        return;
    }
    if (path == s.edit.path() && s.edit.dirty()) return;   // already here, being edited
    std::ifstream in(m_project.assetFolder / fs::path(path), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    std::string err;
    if (!in || !s.edit.open(path, text.str(), m_project.assetFolder, err)) {
        error("Couldn't open " + path + ": " + (err.empty() ? "can't read the file" : err));
        return;
    }
    s.pendingOpen.clear();
    s.forgetResult();
    resetCanvas(s);
    m_pcgGraphsChanged = true;
}

std::string Editor::newPcgGraph(const std::string& folder) {
    const std::string base = folder.empty() ? "Procedural/" : folder + "/";
    std::string path = base + "New graph.swpcg";
    for (int n = 2; fs::exists(m_project.assetFolder / path); ++n)
        path = base + "New graph " + std::to_string(n) + ".swpcg";
    std::error_code ec;
    fs::create_directories((m_project.assetFolder / path).parent_path(), ec);
    std::ofstream out(m_project.assetFolder / path, std::ios::binary);
    out << "shockwave_pcg 1\n# What this graph makes.\n\nparam spacing Float 2   # metres between points, at "
           "least\n\nnode area Source.Volume\n\nnode scatter Sample.Poisson\n  in points = area.points\n  in "
           "spacing = spacing\n\neditor\n  area 0 0\n  scatter 260 0\nend\n";
    if (!out.flush()) {
        error("Couldn't create " + path);
        return {};
    }
    out.close();
    log("Created " + path);
    openPcgGraph(path);
    return path;
}

bool Editor::savePcgGraph() {
    if (!m_pcgEditor || m_pcgEditor->edit.path().empty()) return false;
    PcgEdit& edit = m_pcgEditor->edit;
    const fs::path file = m_project.assetFolder / fs::path(edit.path());
    const fs::path temp = file.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!(out << edit.text()) || !out.flush()) {
            error("Couldn't write " + temp.string());
            return false;
        }
    }
    std::error_code ec;
    fs::rename(temp, file, ec);
    if (ec) {
        error("Couldn't save " + edit.path() + ": " + ec.message());
        return false;
    }
    edit.saved();
    shockwave::pcgLibrary().poll(1.0);   // the Inspector and Generate read this version
    m_pcgGraphsChanged = true;
    m_pcgStatus = {};
    const auto errors = std::count_if(
        edit.problems().begin(), edit.problems().end(), [](const auto& problem) { return !problem.warning; });
    if (errors)
        warn(std::format("Saved {} with {} problem(s); it won't run until they're fixed", edit.path(), errors));
    else
        log("Saved " + edit.path());
    return true;
}

// ---- The preview -------------------------------------------------------------------------

// The volume the open graph is previewed for: the selected one that uses it, or the first.
Entity Editor::pcgPreviewVolume() {
    if (!m_pcgEditor || m_pcgEditor->edit.path().empty()) return shockwave::kNullEntity;
    const std::string& path = m_pcgEditor->edit.path();
    const auto uses = [&](Entity e) {
        const auto* volume = m_world.get<PcgVolume>(e);
        return volume && volume->graph == path && m_world.has<shockwave::Transform>(e);
    };
    for (Entity e : selection())
        if (uses(e)) return e;
    Entity first;
    m_world.each<const PcgVolume>([&](Entity e, const PcgVolume&) {
        if (!first.valid() && uses(e)) first = e;
    });
    return first;
}

void Editor::updatePcgPreview() {
    if (!m_pcgEditor) return;
    PcgEditorState& s = *m_pcgEditor;
    const double now = nowSeconds();
    // A graph this one uses may have been saved, or a game's nodes reloaded.
    if (m_pcgGraphsChanged || s.nodeVersion != shockwave::pcgNodeVersion()) {
        m_pcgGraphsChanged = false;
        s.nodeVersion = shockwave::pcgNodeVersion();
        s.edit.refresh();
        for (const auto& node : s.edit.document().nodes)   // the library watches the files it has loaded
            if (!node.graph.empty()) shockwave::pcgLibrary().load(node.graph);
    }
    if (s.run.valid() && s.run.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        shockwave::PcgResult result = s.run.get();
        if (!result.cancelled) {
            s.result = std::move(result);
            s.finished = true;
            ++s.runs;
            s.sizes.clear();
            for (const auto& spawn : s.result.spawns) {
                const std::string& path = spawn.prefab.empty() ? spawn.model : spawn.prefab;
                if (!s.sizes.contains(path)) s.sizes[path] = sizeOf(spawn, engine().assets());
            }
        }
    }
    const Entity e = m_showPcgGraphs && s.preview && !playing() ? pcgPreviewVolume() : shockwave::kNullEntity;
    if (!e.valid()) {
        s.stop = true;   // whatever runs is for nothing now
        if (!s.run.valid()) s.source.reset();
        if (s.target.volume.valid()) s.forgetResult();
        s.target = {};
        return;
    }
    const auto& volume = *m_world.get<PcgVolume>(e);
    const PcgEditorState::Target target{
        e, shockwave::worldMatrix(m_world, e), volume.halfExtents, volume.seed, volume.params};
    if (!(target == s.target) || s.revision != s.edit.revision()) {
        s.target = target;
        s.revision = s.edit.revision();
        s.clock.change();
    }
    if (s.clock.cancel(now, s.run.valid())) s.stop = true;
    if (!s.edit.program()) return;   // the last good one stays until the graph compiles again
    if (!s.clock.start(now, s.run.valid())) return;
    // The scene as it is now. In a big one that takes a while, so then not for every edit.
    if (!s.source || !(s.sourceVolume == e) || s.sourceTook < 0.02 || now - s.sourceAt > 2.0) {
        s.source = std::make_unique<shockwave::PcgSource>(m_world, engine().assets(), engine().jobs());
        s.sourceVolume = e;
        s.sourceAt = nowSeconds();
        s.sourceTook = s.sourceAt - now;
    }
    shockwave::PcgContext context = s.source->context(e);
    context.volumeTransform = target.matrix;   // of this moment, whatever the copy is of
    context.volumeHalfExtents = target.halfExtents;
    context.seed = static_cast<uint32_t>(target.seed);
    s.stop = false;
    s.run = std::async(
        std::launch::async,
        [program = s.edit.program(), context = std::move(context), params = target.params, stop = &s.stop] {
            shockwave::PcgExecuteOptions options;
            options.cancel = stop;
            options.keepOutputs = options.runUnused = true;   // any node can be looked at
            return shockwave::executePcg(*program, context, shockwave::parsePcgParams(params), options);
        });
}

// Before anything the run reads goes: the scene's assets, or a game's nodes.
void Editor::stopPcgPreview() {
    if (!m_pcgEditor) return;
    m_pcgEditor->stopRun();
    m_pcgEditor->edit.release();
    m_pcgEditor->nodeVersion = 0;   // compile again
    m_pcgEditor->clock.change();
}

void Editor::pcgSceneEdited(bool copyAgain) {
    if (!m_pcgEditor) return;
    if (copyAgain) m_pcgEditor->sourceAt = -1.0e9;
    m_pcgEditor->clock.change();
}

// In the viewport: a box where each thing would be placed, and the selected node's points.
void Editor::drawPcgPreview(const ImVec2& pos, const ImVec2& size) {
    if (!m_showPcgGraphs || !m_pcgEditor || !m_pcgEditor->finished || !m_pcgEditor->preview) return;
    const PcgEditorState& s = *m_pcgEditor;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const float cross = 3.0f * dpi;
    const auto drawCross = [&](const glm::vec3& at, ImU32 color) {
        ImVec2 c;
        if (!worldToScreen(at, pos, size, c)) return;
        draw->AddLine(ImVec2(c.x - cross, c.y), ImVec2(c.x + cross, c.y), color, 1.5f * dpi);
        draw->AddLine(ImVec2(c.x, c.y - cross), ImVec2(c.x, c.y + cross), color, 1.5f * dpi);
    };
    bool given = false;
    const PcgPointSet* looking = s.selected.empty() ? nullptr : pointsAt(s, s.selected, given);

    ImVec4 boxColor = gui::currentTheme().accent;
    boxColor.w *= looking ? 0.25f : 0.8f;
    const ImU32 color = gui::semanticColorU32(boxColor);
    const size_t boxStep = std::max<size_t>(1, (s.result.spawns.size() + kMaxBoxes - 1) / kMaxBoxes);
    bool someShown = boxStep > 1;
    for (size_t n = 0; n < s.result.spawns.size(); n += boxStep) {
        const auto& spawn = s.result.spawns[n];
        const auto found = s.sizes.find(spawn.prefab.empty() ? spawn.model : spawn.prefab);
        if (found == s.sizes.end()) continue;
        const shockwave::Bounds& box = found->second;
        ImVec2 screen[8];
        bool visible[8];
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 corner(
                (i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y, (i & 4) ? box.max.z : box.min.z);
            visible[i] = worldToScreen(glm::vec3(spawn.transform * glm::vec4(corner, 1.0f)), pos, size, screen[i]);
        }
        for (int i = 0; i < 8; ++i)
            for (const int bit : {1, 2, 4})
                if (const int j = i | bit; j != i && visible[i] && visible[j])
                    draw->AddLine(screen[i], screen[j], color, 1.0f);
    }
    for (const auto& made : s.result.instances) {
        if (looking) break;
        const size_t step = std::max<size_t>(1, (made.instances.size() + kMaxCrosses - 1) / kMaxCrosses);
        someShown = someShown || step > 1;
        for (size_t i = 0; i < made.instances.size(); i += step) drawCross(made.instances[i].position, color);
    }
    for (const auto& debug : s.result.debug) {
        if (!debug.points || looking) continue;
        const ImU32 own = ImGui::GetColorU32(ImVec4(debug.color.x, debug.color.y, debug.color.z, 1.0f));
        const size_t step = std::max<size_t>(1, (debug.points->size() + kMaxCrosses - 1) / kMaxCrosses);
        for (size_t i = 0; i < debug.points->size(); i += step) drawCross(debug.points->points[i].position, own);
    }
    size_t pointStep = 1;
    if (looking && looking->size() > 0) {
        const float* values = looking->attribute(s.colorBy);
        float low = 0.0f, high = 1.0f;   // density's own range
        if (values) {
            const auto [a, b] = std::minmax_element(values, values + looking->size());
            low = *a;
            high = *b;
        }
        const float range = high > low ? high - low : 1.0f;
        pointStep = std::max<size_t>(1, (looking->size() + kMaxCrosses - 1) / kMaxCrosses);
        for (size_t i = 0; i < looking->size(); i += pointStep)
            drawCross(
                looking->points[i].position,
                rampColor(((values ? values[i] : looking->points[i].density) - low) / range));
    }

    std::string line = looking ? std::format("{}: {} points{}", s.selected, looking->size(), given ? " given" : "")
                               : std::format("Preview: {} to place", s.result.placed());
    if (looking ? pointStep > 1 : someShown) line += ", some shown";
    if (!s.edit.program()) line += " (before the last edits, which have problems)";
    const ImVec2 at(pos.x + 10.0f * dpi, pos.y + size.y - ImGui::GetTextLineHeight() - 12.0f * dpi);
    const ImVec2 text = ImGui::CalcTextSize(line.c_str());
    draw->AddRectFilled(
        ImVec2(at.x - 4, at.y - 2), ImVec2(at.x + text.x + 4, at.y + text.y + 2),
        ImGui::GetColorU32(ImGuiCol_WindowBg, 0.85f));
    draw->AddText(at, ImGui::GetColorU32(ImGuiCol_Text), line.c_str());
}

// ---- Values ------------------------------------------------------------------------------

// A field for a literal of this type. Pickers open popups, which a node can't hold, so on
// the canvas those types show as text. True when text changed.
bool Editor::pcgValueField(const PcgPinDesc& pin, std::string& text, bool canvas, float width) {
    shockwave::PcgValue value;
    std::string why;
    const std::string shown = text.empty() ? pin.defaultValue : text;
    const bool literal = !shown.empty() && shockwave::parsePcgValue(shown, pin.type, pin.range, value, why);
    if (shown.empty()) value.type = pin.type;
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (!literal && !shown.empty()) {   // a mistake from a text editor: fix it as text
        changed = ImGui::InputText("##v", &text);
        return changed;
    }
    switch (pin.type) {
    case PcgType::Float: {
        const float speed = std::max(0.01f, std::abs(value.high.x) * 0.01f);
        if (pin.range) {
            float ends[2] = {value.low.x, value.high.x};
            changed = ImGui::DragFloat2("##v", ends, speed, 0.0f, 0.0f, "%.6g");
            value.low.x = ends[0];
            value.high.x = ends[1];
        } else {
            changed = ImGui::DragFloat("##v", &value.low.x, speed, 0.0f, 0.0f, "%.6g");
            value.high.x = value.low.x;
        }
        break;
    }
    case PcgType::Int: changed = ImGui::DragInt("##v", &value.i, 0.1f); break;
    case PcgType::Bool: {
        bool on = value.i != 0;
        changed = ImGui::Checkbox("##v", &on);
        value.i = on ? 1 : 0;
        break;
    }
    case PcgType::Vec3:
        changed = ImGui::DragFloat3("##v", &value.low.x, 0.05f, 0.0f, 0.0f, "%.4g");
        if (pin.range) {
            ImGui::SetNextItemWidth(width);
            changed = ImGui::DragFloat3("##high", &value.high.x, 0.05f, 0.0f, 0.0f, "%.4g") || changed;
        } else
            value.high = value.low;
        break;
    case PcgType::String:
        if (pin.options.empty() || canvas) {
            if (canvas && !pin.options.empty()) {
                ImGui::TextUnformatted(value.text.c_str());
                break;
            }
            changed = ImGui::InputTextWithHint("##v", pin.required ? "needed" : "", &value.text);
        } else if (ImGui::BeginCombo("##v", value.text.c_str())) {
            for (const std::string& option : pin.options)
                if (ImGui::Selectable(option.c_str(), option == value.text)) {
                    value.text = option;
                    changed = true;
                }
            ImGui::EndCombo();
        }
        break;
    case PcgType::Asset:
        if (canvas) {
            ImGui::TextUnformatted(
                value.text.empty() ? (pin.required ? "needed" : "none") : fs::path(value.text).stem().string().c_str());
        } else if (ImGui::BeginCombo("##v", value.text.empty() ? "Pick..." : value.text.c_str())) {
            if (!pin.required && ImGui::Selectable("none", value.text.empty()) && !text.empty()) {
                text.clear();
                ImGui::EndCombo();
                return true;
            }
            if (m_assetFolder)
                for (const auto& file : m_assetFolder->files())
                    if (assetFits(pin.asset, file.name) &&
                        ImGui::Selectable(file.name.c_str(), file.name == value.text)) {
                        value.text = file.name;
                        changed = true;
                    }
            ImGui::EndCombo();
        }
        break;
    case PcgType::Points:
    case PcgType::Spline: ImGui::TextDisabled("a wire"); break;
    }
    if (changed) text = shockwave::formatPcgValue(value, pin.range);
    return changed;
}

// The side panel's row for one pin of the selected node.
void Editor::drawPcgPinRow(const std::string& node, const PcgPinDesc& pin) {
    PcgEdit& edit = m_pcgEditor->edit;
    ImGui::PushID(pin.name.c_str());
    const std::string* given = edit.input(node, pin.name);
    std::string text = given ? *given : std::string();
    ImGui::AlignTextToFramePadding();
    if (given)
        ImGui::TextUnformatted(pin.name.c_str());
    else
        ImGui::TextDisabled("%s", pin.name.c_str());
    ImGui::SetItemTooltip(
        "%s%s%s", shockwave::pcgTypeName(pin.type), pin.range ? " range" : "",
        pin.required               ? ", needed"
        : pin.defaultValue.empty() ? ""
                                   : (", " + pin.defaultValue + " if not given").c_str());
    const float menu = ImGui::CalcTextSize("...").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    const float column = ImGui::GetContentRegionAvail().x * 0.4f;
    ImGui::SameLine(column);
    const float width = ImGui::GetContentRegionAvail().x - menu - ImGui::GetStyle().ItemSpacing.x;
    const bool wired = given && std::ranges::any_of(edit.links(), [&](const auto& link) {
                           return link.to.node == node && link.to.pin == pin.name;
                       });
    if (wired || (given && edit.named(text))) {
        ImGui::TextColored(
            typeColor(pin.type), "%s %s",
            wired              ? "from"
            : edit.param(text) ? "param"
                               : "input",
            text.c_str());
    } else if (pcgValueField(pin, text, false, width))
        edit.setInput(node, pin.name, text);
    if (ImGui::IsItemDeactivated()) edit.endStep();
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - menu);
    if (ImGui::Button("...", ImVec2(menu, 0))) ImGui::OpenPopup("pin menu");
    if (ImGui::BeginPopup("pin menu")) {
        bool any = false;
        for (const auto& param : edit.document().params) {
            const bool fits = param.type == pin.type || (param.type == PcgType::Int && pin.type == PcgType::Float);
            if (!fits) continue;
            any = true;
            if (ImGui::MenuItem(("Use param " + param.name).c_str(), nullptr, text == param.name)) {
                edit.setInput(node, pin.name, param.name);
                edit.endStep();
            }
        }
        for (const auto& input : edit.document().inputs) {
            if (input.type != pin.type && !(input.type == PcgType::Int && pin.type == PcgType::Float)) continue;
            any = true;
            if (ImGui::MenuItem(("Use input " + input.name).c_str(), nullptr, text == input.name)) {
                edit.setInput(node, pin.name, input.name);
                edit.endStep();
            }
        }
        if (!any && shockwave::pcgLiteral(pin.type))
            ImGui::TextDisabled("No %s params to use here", shockwave::pcgTypeName(pin.type));
        ImGui::Separator();
        if (ImGui::MenuItem(wired ? "Disconnect" : "Back to its default", nullptr, false, given != nullptr)) {
            edit.setInput(node, pin.name, {});
            edit.endStep();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

// ---- The side panel ----------------------------------------------------------------------

void Editor::drawPcgSidePanel() {
    PcgEditorState& s = *m_pcgEditor;
    PcgEdit& edit = s.edit;
    const gui::Theme& theme = gui::currentTheme();
    const float dpi = ImGui::GetFontSize() / 14.0f;

    ImGui::SeparatorText("Volume");
    const Entity volume = pcgPreviewVolume();
    if (volume.valid()) {
        if (ImGui::Selectable(displayName(volume).c_str())) select(volume);
        ImGui::SetItemTooltip("Previewed here. Select another volume that uses this graph to see it there");
        const bool ready = edit.program() && !playing() && m_world.get<PcgVolume>(volume)->enabled;
        ImGui::BeginDisabled(!ready);
        const bool generate = gui::button(edit.dirty() ? "Save and generate" : "Generate");
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Put what the preview shows in the scene, instead of what this volume made before");
        if (generate && (!edit.dirty() || savePcgGraph())) generateProcedural(volume);
    } else {
        ImGui::TextWrapped("No volume in this scene uses this graph.");
        ImGui::BeginDisabled(playing());
        if (gui::button("Add a volume")) createProceduralVolume(edit.path(), placementPoint());
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("A box to fill, in front of the camera");
    }
    ImGui::Checkbox("Preview in the viewport", &s.preview);
    ImGui::SetItemTooltip("Boxes where things would go, as you edit. Only Generate changes the scene");
    if (s.preview && volume.valid()) {
        gui::toolbarNext(gui::buttonWidth("Refresh"));
        if (gui::button("Refresh")) {
            s.sourceAt = -1.0e9;
            s.clock.change();
        }
        ImGui::SetItemTooltip("Run it again, after a mesh or a prefab it uses changed on disk");
    }

    if (const int index = edit.find(s.selected); index >= 0) {
        const auto node = edit.document().nodes[size_t(index)];   // a copy: the fields below change it
        ImGui::SeparatorText(node.name.c_str());
        const auto desc = edit.desc(node.name);
        ImGui::TextDisabled("%s", (node.graph.empty() ? node.type : node.graph).c_str());
        if (!node.graph.empty()) {
            if (gui::button("Open graph")) openPcgGraph(node.graph);
            ImGui::SetItemTooltip("Edit that graph; every graph that uses it changes");
        }
        if (desc) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", oneLine(desc->description).c_str());
            ImGui::PopTextWrapPos();
            for (const PcgPinDesc& pin : desc->inputs) drawPcgPinRow(node.name, pin);
        }
        std::string note = node.note;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##note", "Add a note...", &note)) edit.setNote(node.name, note);
        if (ImGui::IsItemDeactivated()) edit.endStep();
        drawPcgInspection();
    } else {
        ImGui::SeparatorText("Node");
        ImGui::TextWrapped("Click a node to change it and see its points in the viewport.");
    }

    ImGui::SeparatorText("Params");
    std::string remove;
    const auto params = edit.document().params;   // a copy: the fields below change them
    for (const auto& param : params) {
        ImGui::PushID(param.name.c_str());
        const float button = ImGui::GetFrameHeight();
        std::string name = param.name;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::InputText("##name", &name, ImGuiInputTextFlags_EnterReturnsTrue)) edit.renameParam(param.name, name);
        ImGui::SetItemTooltip(
            "%s", param.comment.empty() ? "Press Enter to rename; uses are renamed too" : param.comment.c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::BeginCombo("##type", shockwave::pcgTypeName(param.type))) {
            for (const PcgType type :
                 {PcgType::Float, PcgType::Int, PcgType::Bool, PcgType::Vec3, PcgType::String, PcgType::Asset})
                if (ImGui::Selectable(shockwave::pcgTypeName(type), type == param.type))
                    edit.setParamType(param.name, type);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(button, 0))) remove = param.name;
        ImGui::SetItemTooltip("Remove the param; pins using it keep its value");
        PcgPinDesc pin;
        pin.type = param.type;
        if (edit.program())
            if (const auto* compiled = edit.program()->findParam(param.name)) pin.asset = compiled->asset;
        std::string value = param.value;
        if (pcgValueField(pin, value, false, -FLT_MIN)) edit.setParam(param.name, value, param.comment);
        if (ImGui::IsItemDeactivated()) edit.endStep();
        if (param.type == PcgType::Float || param.type == PcgType::Int) {
            bool slider = param.hasRange;
            glm::vec2 range = param.range;
            if (ImGui::Checkbox("Slider", &slider)) edit.setParamRange(param.name, slider, range);
            ImGui::SetItemTooltip("On volumes, the Inspector shows a slider with these ends");
            if (param.hasRange) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::DragFloat2("##range", &range.x, 0.05f, 0.0f, 0.0f, "%.4g"))
                    edit.setParamRange(param.name, true, range);
                if (ImGui::IsItemDeactivated()) edit.endStep();
            }
        }
        std::string comment = param.comment;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##comment", "what it's for", &comment))
            edit.setParam(param.name, param.value, comment);
        if (ImGui::IsItemDeactivated()) edit.endStep();
        ImGui::PopID();
    }
    if (!remove.empty()) edit.removeParam(remove);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - gui::buttonWidth("Add") - 4.0f * dpi);
    ImGui::InputTextWithHint("##newparam", "new param", &s.newParam);
    ImGui::SameLine();
    ImGui::BeginDisabled(!graphIdentifier(s.newParam) || edit.named(s.newParam));
    if (gui::button("Add") && edit.addParam(s.newParam, PcgType::Float)) s.newParam.clear();
    ImGui::EndDisabled();

    drawPcgPorts();

    ImGui::SeparatorText("Problems");
    if (edit.problems().empty()) ImGui::TextDisabled("None: the graph compiles.");
    ImGui::PushTextWrapPos(0.0f);
    const auto problems = edit.problems();
    for (size_t i = 0; i < problems.size(); ++i) {
        ImGui::TextColored(
            gui::semanticColor(problems[i].warning ? theme.warning : theme.error), "%s", problems[i].message.c_str());
        if (problems[i].node.empty()) continue;
        ImGui::PushID(static_cast<int>(i));
        if (gui::button("Locate node")) s.focusNode = problems[i].node;
        ImGui::PopID();
    }
    if (s.finished && !s.result.ok)
        for (const auto& problem : s.result.problems)
            ImGui::TextColored(gui::semanticColor(theme.error), "Running it: %s", problem.message.c_str());
    ImGui::PopTextWrapPos();

    // Where the time goes, longest first.
    ImGui::SeparatorText("Time");
    if (!s.finished) {
        ImGui::TextDisabled("Runs with the preview.");
        return;
    }
    ImGui::Text("%.1f ms, at most %zu points at once", s.result.ms, s.result.peakPoints);
    std::vector<const shockwave::PcgNodeRun*> slowest;
    for (const auto& run : s.result.nodes) slowest.push_back(&run);
    std::stable_sort(slowest.begin(), slowest.end(), [](const auto* a, const auto* b) { return a->ms > b->ms; });
    if (!ImGui::BeginTable("time", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
    for (const auto* run : slowest) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::Selectable(run->name.c_str(), run->name == s.selected, ImGuiSelectableFlags_SpanAllColumns))
            s.focusNode = run->name.substr(0, run->name.find('/'));
        ImGui::TableNextColumn();
        ImGui::Text("%.2f ms", run->ms);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%zu", run->points);
    }
    ImGui::EndTable();
}

// The graph's own inputs and outputs: what makes it a node other graphs can use.
void Editor::drawPcgPorts() {
    PcgEditorState& s = *m_pcgEditor;
    PcgEdit& edit = s.edit;
    const bool any = !edit.document().inputs.empty() || !edit.document().outputs.empty();
    if (!ImGui::CollapsingHeader("Inputs and outputs", any ? ImGuiTreeNodeFlags_DefaultOpen : 0)) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled(
        "For using this graph as a node in another one: right-click there and look under Graphs. Its params are pins "
        "too. With an input it only runs that way.");
    ImGui::PopTextWrapPos();
    const float button = ImGui::GetFrameHeight();
    for (const bool output : {false, true}) {
        ImGui::PushID(output ? "outputs" : "inputs");
        const auto ports = output ? edit.document().outputs : edit.document().inputs;   // copies: changed below
        std::string remove;
        for (const auto& port : ports) {
            ImGui::PushID(port.name.c_str());
            std::string name = port.name;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
            if (ImGui::InputText("##name", &name, ImGuiInputTextFlags_EnterReturnsTrue))
                edit.renamePort(output, port.name, name);
            ImGui::SetItemTooltip("%s. Press Enter to rename", output ? "Output" : "Input");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x);
            if (output) {   // where it comes from, and so its type
                if (ImGui::BeginCombo("##source", port.source.empty() ? "from..." : port.source.c_str())) {
                    for (const auto& node : edit.document().nodes) {
                        const auto desc = edit.desc(node.name);
                        for (size_t k = 0; desc && k < desc->outputs.size(); ++k) {
                            const std::string source = node.name + "." + desc->outputs[k].name;
                            if (!ImGui::Selectable(source.c_str(), source == port.source)) continue;
                            edit.setOutputSource(port.name, source);
                            break;   // the document just changed
                        }
                        if (edit.document().outputs != ports) break;
                    }
                    ImGui::EndCombo();
                }
            } else if (ImGui::BeginCombo("##type", shockwave::pcgTypeName(port.type))) {
                for (const PcgType type :
                     {PcgType::Points, PcgType::Spline, PcgType::Float, PcgType::Int, PcgType::Bool, PcgType::Vec3,
                      PcgType::String, PcgType::Asset})
                    if (ImGui::Selectable(shockwave::pcgTypeName(type), type == port.type)) {
                        edit.setPort(false, port.name, type, port.comment);
                        edit.endStep();
                    }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("x", ImVec2(button, 0))) remove = port.name;
            ImGui::SetItemTooltip("Remove it; graphs that connect it will say so");
            ImGui::PopID();
        }
        if (!remove.empty()) edit.removePort(output, remove);
        std::string& fresh = output ? s.newOutput : s.newInput;
        ImGui::SetNextItemWidth(
            ImGui::GetContentRegionAvail().x - gui::buttonWidth("Add") - ImGui::GetStyle().ItemSpacing.x);
        ImGui::InputTextWithHint("##new", output ? "new output" : "new input", &fresh);
        ImGui::SameLine();
        const bool taken = output ? std::ranges::any_of(ports, [&](const auto& port) { return port.name == fresh; })
                                  : edit.named(fresh) != nullptr;
        ImGui::BeginDisabled(!graphIdentifier(fresh) || taken);
        if (gui::button("Add") && edit.addPort(output, fresh, PcgType::Points)) fresh.clear();
        ImGui::EndDisabled();
        ImGui::PopID();
    }
}

// The selected node's points in numbers, and what colours them in the viewport.
void Editor::drawPcgInspection() {
    PcgEditorState& s = *m_pcgEditor;
    const auto run = summaryOf(s, s.selected);
    if (!run) {
        ImGui::TextDisabled("%s", s.finished ? "It hasn't run yet." : "Runs with the preview.");
        return;
    }
    bool given = false;
    const PcgPointSet* points = pointsAt(s, s.selected, given);
    ImGui::Text("%zu points%s, %.2f ms", points ? points->size() : run->points, given ? " given" : "", run->ms);
    if (!points || points->size() == 0) return;
    const auto stats = pcgAttributeStats(*points);
    if (!points->attribute(s.colorBy)) s.colorBy = "density";
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##color", ("Colour by " + s.colorBy).c_str())) {
        for (const auto& each : stats)
            if (ImGui::Selectable(each.name.c_str(), each.name == s.colorBy)) s.colorBy = each.name;
        ImGui::EndCombo();
    }
    if (!ImGui::BeginTable("stats", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
    for (const char* heading : {"", "min", "mean", "max"}) ImGui::TableSetupColumn(heading);
    ImGui::TableHeadersRow();
    for (const auto& each : stats) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(each.name.c_str());
        for (const float value : {each.min, each.mean, each.max}) {
            ImGui::TableNextColumn();
            ImGui::Text("%.3g", static_cast<double>(value));
        }
    }
    ImGui::EndTable();
}

// ---- The canvas --------------------------------------------------------------------------

void Editor::drawPcgCanvas(bool focused, bool fit) {
    PcgEditorState& s = *m_pcgEditor;
    PcgEdit& edit = s.edit;
    const gui::Theme& theme = gui::currentTheme();
    const float dpi = ImGui::GetFontSize() / 14.0f;
    ed::SetCurrentEditor(s.context);
    applyGraphStyle(dpi);
    ed::Begin("procedural graph");

    const auto selectedNodes = [&] {
        std::vector<ed::NodeId> ids(static_cast<size_t>(ed::GetSelectedObjectCount()));
        ids.resize(size_t(ed::GetSelectedNodes(ids.data(), int(ids.size()))));
        std::set<std::string> names;
        for (const ed::NodeId id : ids)
            if (const std::string* name = nodeOf(s, uint32_t(id.Get()))) names.insert(*name);
        return names;
    };
    if (focused && !ImGui::GetIO().WantTextInput) {
        std::string pasting;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) {
            if (std::string text = edit.copy(selectedNodes()); !text.empty()) s.clipboard = std::move(text);
        } else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D))
            pasting = edit.copy(selectedNodes());
        else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V))
            pasting = s.clipboard;
        if (!pasting.empty()) {
            edit.paste(pasting, {40, 40});
            s.placeNodes = true;
        }
    }
    const auto& nodes = edit.document().nodes;
    if (s.placeNodes) {
        float x = 0.0f;
        for (const auto& node : nodes) {
            // A graph written by hand has no positions: in a row, in the file's order.
            const ImVec2 at = node.placed ? ImVec2(node.position.x, node.position.y) : ImVec2(x, 0.0f);
            x = std::max(x, at.x + 240.0f);
            ed::SetNodePosition(idOf(s, node.name), at);
        }
    }

    // Wires, and which pins have one.
    struct Wire {
        uint64_t from, to;
        PcgType type;
    };
    std::vector<Wire> wires;
    std::set<uint64_t> connected;
    for (const auto& link : edit.links()) {
        const auto source = descOf(s, link.from.node), target = descOf(s, link.to.node);
        const int output = source ? pinIndex(source->outputs, link.from.pin) : -1;
        const int input = target ? pinIndex(target->inputs, link.to.pin) : -1;
        if (output < 0 || input < 0) continue;
        const uint64_t from = graphPinId(idOf(s, link.from.node), true, false, uint32_t(output));
        const uint64_t to = graphPinId(idOf(s, link.to.node), false, false, uint32_t(input));
        wires.push_back({from, to, link.type});
        connected.insert(from);
        connected.insert(to);
    }

    struct Edit {
        std::string node, pin, text;
    };
    std::vector<Edit> edits;   // made after the loop, which reads the document
    std::map<std::string, bool> troubled;   // node, and whether it's an error
    for (const auto& problem : edit.problems()) troubled[problem.node] |= !problem.warning;
    for (const auto& node : nodes) {
        const auto desc = edit.desc(node.name);
        const uint32_t id = idOf(s, node.name);
        const auto trouble = troubled.find(node.name);
        if (trouble != troubled.end())
            ed::PushStyleColor(
                ed::StyleColor_NodeBorder, gui::semanticColor(trouble->second ? theme.error : theme.warning));
        ed::BeginNode(id);
        ImGui::PushID(static_cast<int>(id));
        ImGui::TextUnformatted(node.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled(
            "%s", (node.graph.empty() ? node.type : fs::path(node.graph).stem().generic_string()).c_str());
        if (!node.note.empty()) ImGui::TextDisabled("%s", node.note.c_str());
        if (!desc)
            ImGui::TextColored(
                gui::semanticColor(theme.error), "%s", node.graph.empty() ? "Unknown node type" : "Can't read it");
        ImGui::BeginGroup();
        for (size_t k = 0; desc && k < desc->inputs.size(); ++k) {
            const PcgPinDesc& pin = desc->inputs[k];
            const std::string* given = edit.input(node.name, pin.name);
            const uint64_t pid = graphPinId(id, false, false, uint32_t(k));
            const bool wired = connected.contains(pid);
            ed::BeginPin(pid, ed::PinKind::Input);
            drawGraphPin({typeColor(pin.type)}, wired);
            ImGui::SameLine();
            if (given || pin.required)
                ImGui::TextUnformatted(pin.name.c_str());
            else
                ImGui::TextDisabled("%s", pin.name.c_str());
            ed::EndPin();
            std::string text = given ? *given : std::string();
            const bool byName = given && edit.named(text);
            if (wired || (!byName && !shockwave::pcgLiteral(pin.type))) continue;
            ImGui::SameLine();
            ImGui::PushID(static_cast<int>(k));
            if (byName)
                ImGui::TextColored(typeColor(pin.type), "%s", text.c_str());
            else if (pcgValueField(pin, text, true, (pin.range || pin.type == PcgType::Vec3 ? 130.0f : 80.0f) * dpi))
                edits.push_back({node.name, pin.name, text});
            if (ImGui::IsItemDeactivated()) edit.endStep();
            ImGui::PopID();
        }
        ImGui::EndGroup();
        ImGui::SameLine(0.0f, 16.0f * dpi);
        ImGui::BeginGroup();
        for (size_t k = 0; desc && k < desc->outputs.size(); ++k) {
            const uint64_t pid = graphPinId(id, true, false, uint32_t(k));
            ed::BeginPin(pid, ed::PinKind::Output);
            ImGui::TextUnformatted(desc->outputs[k].name.c_str());
            ImGui::SameLine();
            drawGraphPin({typeColor(desc->outputs[k].type)}, connected.contains(pid));
            ed::EndPin();
        }
        const bool givesPoints = desc && std::ranges::any_of(desc->outputs, [](const PcgPinDesc& pin) {
                                     return pin.type == PcgType::Points;
                                 });
        const auto run = summaryOf(s, node.name);
        if (run && (givesPoints || (desc && desc->outputs.empty()))) ImGui::TextDisabled("%zu", run->points);
        ImGui::EndGroup();
        ImGui::PopID();
        ed::EndNode();
        if (trouble != troubled.end()) ed::PopStyleColor();
    }
    // Points wires are the graph's body, so they're drawn thicker than values'. A wire is
    // named by the pin it goes into, which has only one.
    for (const Wire& wire : wires)
        ed::Link(wire.to, wire.from, wire.to, typeColor(wire.type), wire.type == PcgType::Points ? 3.5f : 1.5f);

    if (ed::BeginCreate(gui::accent(), 2.0f)) {
        ed::PinId a = 0, b = 0;
        PcgEdit::Pin from, to;
        if (ed::QueryNewLink(&a, &b) && a && b && pinAt(s, a, from) && pinAt(s, b, to)) {
            if (const std::string why = edit.connectable(from, to); !why.empty()) {
                ed::Suspend();
                ImGui::SetTooltip("%s", why.c_str());
                ed::Resume();
                ed::RejectNewItem(gui::semanticColor(theme.error), 2.0f);
            } else if (ed::AcceptNewItem(gui::accent(), 3.0f))
                edit.connect(from, to);
        }
        s.add.acceptDroppedWire();
        ed::EndCreate();   // only after a BeginCreate that returned true
    }
    if (ed::BeginDelete()) {
        ed::LinkId link = 0;
        while (ed::QueryDeletedLink(&link)) {
            PcgEdit::Pin pin;
            if (ed::AcceptDeletedItem() && pinAt(s, ed::PinId(link.Get()), pin))
                edits.push_back({pin.node, pin.pin, {}});
        }
        std::set<std::string> removed;
        ed::NodeId id = 0;
        while (ed::QueryDeletedNode(&id))
            if (const std::string* name = nodeOf(s, uint32_t(id.Get())); ed::AcceptDeletedItem() && name)
                removed.insert(*name);
        if (!removed.empty()) {   // their wires go with them, in the same step
            std::erase_if(edits, [](const Edit& each) { return each.text.empty(); });
            edit.removeNodes(removed);
        }
        ed::EndDelete();
    }

    // Menus.
    ed::Suspend();
    static ed::NodeId menuNode = 0;
    static ed::LinkId menuLink = 0;
    if (ed::ShowBackgroundContextMenu()) s.add.open(0, ed::ScreenToCanvas(ImGui::GetMousePos()));
    if (ed::ShowNodeContextMenu(&menuNode)) ImGui::OpenPopup("Node");
    if (ed::ShowLinkContextMenu(&menuLink)) ImGui::OpenPopup("Wire");
    std::vector<std::string> usableGraphs = proceduralGraphs();
    std::erase(usableGraphs, edit.path());   // the compiler finds longer circles
    if (std::string type; s.add.draw(PcgGraphHost(usableGraphs), dpi, type)) {
        PcgEdit::Pin wire;
        const bool wired = s.add.from && pinAt(s, s.add.from, wire);
        m_pcgGraphsChanged = true;   // it may be a graph not watched yet
        const std::string name = edit.addNode(type, {s.add.at.x, s.add.at.y}, wired ? &wire : nullptr);
        ed::SetNodePosition(idOf(s, name), s.add.at);
        s.add.from = 0;
    }
    std::string openGraph;   // after the canvas, which it replaces
    if (ImGui::BeginPopup("Node")) {
        if (const std::string* name = nodeOf(s, uint32_t(menuNode.Get()))) {
            ImGui::TextDisabled("%s", name->c_str());
            if (const std::string graph = nodes[size_t(edit.find(*name))].graph;
                !graph.empty() && ImGui::MenuItem("Open graph"))
                openGraph = graph;
            if (ImGui::MenuItem("Rename...")) s.renaming = s.renameText = *name;
            if (ImGui::MenuItem("Delete")) ed::DeleteNode(menuNode);
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Wire")) {
        if (ImGui::MenuItem("Delete")) ed::DeleteLink(menuLink);
        ImGui::EndPopup();
    }
    if (!s.renaming.empty()) ImGui::OpenPopup("Rename node");
    if (ImGui::BeginPopupModal("Rename node", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::SetNextItemWidth(200.0f * dpi);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##rename", &s.renameText, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool valid = graphIdentifier(s.renameText) && (s.renameText == s.renaming || edit.find(s.renameText) < 0);
        if (!valid)
            ImGui::TextColored(gui::semanticColor(theme.error), "Letters, digits and _, not used by another node");
        ImGui::BeginDisabled(!valid);
        const bool rename = gui::button("Rename") || (enter && valid);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool cancel = gui::button("Cancel");
        if (rename && s.renameText != s.renaming && edit.renameNode(s.renaming, s.renameText)) {
            // The same node on the canvas, so it stays where it is and selected.
            s.ids[s.renameText] = s.ids[s.renaming];
            s.ids.erase(s.renaming);
        }
        if (rename || cancel) {
            s.renaming.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ed::Resume();
    for (const Edit& each : edits) edit.setInput(each.node, each.pin, each.text);

    if (edit.find(s.focusNode) >= 0) {
        ed::SelectNode(idOf(s, s.focusNode));
        ed::NavigateToSelection();
    }
    s.focusNode.clear();
    if (fit || (s.navigate && !nodes.empty())) ed::NavigateToContent(s.navigate ? 0.0f : -1.0f);
    const auto chosen = selectedNodes();
    const std::string selected = chosen.size() == 1 ? *chosen.begin() : std::string();
    if (selected != s.selected && descOf(s, selected) && descOf(s, selected)->category == "Attribute")
        if (const PcgPointSet* points = pointsOut(s, selected); points && !points->attributes.empty())
            s.colorBy = points->attributes.back().first;   // show what it wrote
    s.selected = selected;
    ed::End();

    // Where nodes are now, for the file's editor block. A node just placed has settled.
    if (!s.placeNodes)
        for (size_t i = 0; i < nodes.size(); ++i) {
            const ImVec2 at = ed::GetNodePosition(idOf(s, nodes[i].name));
            if (at.x == FLT_MAX) continue;   // not drawn yet
            const glm::vec2 place(std::round(at.x), std::round(at.y));
            if (!nodes[i].placed || glm::any(glm::greaterThan(glm::abs(place - nodes[i].position), glm::vec2(0.5f))))
                edit.move(nodes[i].name, place);
        }
    s.placeNodes = s.navigate = false;
    ed::SetCurrentEditor(nullptr);
    if (!openGraph.empty()) openPcgGraph(openGraph);
}

// ---- The window --------------------------------------------------------------------------

void Editor::drawPcgWindow() {
    ImGui::SetNextWindowSize(ImVec2(1000, 600), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Procedural graphs", &m_showPcgGraphs)) {
        ImGui::End();
        return;
    }
    if (!m_hasProject) {
        ImGui::TextDisabled("Open a project to edit its procedural graphs.");
        ImGui::End();
        return;
    }
    if (!m_pcgEditor) m_pcgEditor = std::make_shared<PcgEditorState>();
    PcgEditorState& s = *m_pcgEditor;
    PcgEdit& edit = s.edit;
    const float dpi = ImGui::GetFontSize() / 14.0f;

    ImGui::SetNextItemWidth(260.0f * dpi);
    const std::string shown = edit.path().empty() ? "Pick a graph..." : edit.path() + (edit.dirty() ? " *" : "");
    if (ImGui::BeginCombo("##graph", shown.c_str())) {
        for (const std::string& name : proceduralGraphs())
            if (ImGui::Selectable(name.c_str(), name == edit.path())) openPcgGraph(name);
        ImGui::EndCombo();
    }
    gui::toolbarNext(gui::buttonWidth("New"));
    if (gui::button("New")) newPcgGraph({});
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    ImGui::BeginDisabled(edit.path().empty());
    gui::toolbarNext(gui::controlGroupWidth({"Save", "Undo", "Redo", "Fit"}));
    if (gui::button("Save") || (focused && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S))) savePcgGraph();
    ImGui::SameLine();
    ImGui::BeginDisabled(!edit.canUndo());
    const bool undo = gui::button("Undo") || (focused && edit.canUndo() && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z));
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!edit.canRedo());
    const bool redo = gui::button("Redo") || (focused && edit.canRedo() && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y));
    ImGui::EndDisabled();
    if (undo) edit.undo();
    if (redo) edit.redo();
    if (undo || redo) s.placeNodes = true;
    ImGui::SameLine();
    const bool fit = gui::button("Fit");
    ImGui::SetItemTooltip("Show the whole graph");
    ImGui::EndDisabled();

    if (!s.pendingOpen.empty()) ImGui::OpenPopup("Unsaved procedural graph");
    if (ImGui::BeginPopupModal("Unsaved procedural graph", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s has unsaved changes.", edit.path().c_str());
        const std::string next = s.pendingOpen;
        const bool save = gui::button("Save");
        ImGui::SameLine();
        const bool discard = gui::button("Discard");
        ImGui::SameLine();
        const bool cancel = gui::button("Cancel");
        if (save || discard || cancel) {
            s.pendingOpen.clear();
            ImGui::CloseCurrentPopup();
        }
        if (discard) edit.saved();   // nothing to keep
        if ((save && savePcgGraph()) || discard) openPcgGraph(next);
        ImGui::EndPopup();
    }
    if (edit.path().empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("Pick a graph above, make a new one, or double-click a .swpcg in Content.");
        ImGui::End();
        return;
    }
    ImGui::BeginChild("side", ImVec2(300.0f * dpi, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    drawPcgSidePanel();
    ImGui::EndChild();
    ImGui::SameLine();
    drawPcgCanvas(focused, fit);
    ImGui::End();
}

// ---- --pcg-graph-test ---------------------------------------------------------------------
// The smoke test (Tests/PcgEditorCheck.cmake), on a scene with a volume that uses the graph:
// the preview shows what's baked there, every node has points to look at, a change to a param
// shows without touching the scene, a broken node's problem lands on it while the last
// preview stays, undo brings everything back, and Generate makes what the preview showed.
// Prints one line and exits 1 on any problem.
void Editor::runPcgGraphTest() {
    static int phase = 0, frames = 0;
    static double started = nowSeconds();
    static std::vector<std::string> problems;
    static size_t placed = 0, sparse = 0, runs = 0;
    static std::string looked, broken;
    if (++frames < 5) return;   // the scene's assets and the windows are there
    const auto finish = [&] {
        for (const auto& p : problems) std::fprintf(stderr, "procedural graph editor: %s\n", p.c_str());
        std::printf(
            "procedural graph editor: previewed %zu, looked at %s, %zu with a wider spacing, undone, saved, "
            "generated; %s\n",
            placed, looked.c_str(), sparse, problems.empty() ? "ok" : "FAILED");
        std::fflush(stdout);
        m_options.pcgGraphTest = false;
        m_exitCode = problems.empty() ? 0 : 1;
        engine().quit();
    };
    const auto check = [&](bool value, const std::string& why) {
        if (!value) problems.push_back(why);
        return value;
    };
    if (!check(nowSeconds() - started < 120, "took over two minutes")) return finish();
    PcgEditorState* s = m_pcgEditor.get();
    if (!check(s && !s->edit.path().empty(), "--pcg-graph didn't open a graph")) return finish();
    const auto generated = [&] {
        size_t count = 0;
        m_world.each<const shockwave::PcgGenerated>([&](Entity, const auto&) { ++count; });
        return count;
    };
    if (phase != 2 && (s->clock.wanted() || s->run.valid() || s->runs == runs)) return;   // until it has run
    if (phase == 0) {
        if (!check(s->result.ok && pcgPreviewVolume().valid(), "the first preview didn't run")) return finish();
        placed = s->result.spawns.size();
        check(placed > 0 && placed == generated(), "the preview isn't what's baked in the scene");
        for (const auto& node : s->edit.document().nodes) {
            bool given = false;
            const PcgPointSet* points = pointsAt(*s, node.name, given);
            check(points && points->size() > 0 && !pcgAttributeStats(*points).empty(), node.name + " shows no points");
            const auto* run = runOf(*s, node.name);
            check(run && run->ms >= 0.0, node.name + " has no time");
            looked = node.name;
        }
        s->focusNode = looked;
        runs = s->runs;
        s->edit.setParam("spacing", "3.5", "");
        phase = 1;
    } else if (phase == 1) {
        sparse = s->result.spawns.size();
        check(sparse > 0 && sparse < placed, "a wider spacing shows in the preview");
        check(generated() == placed, "the preview left the scene alone");
        check(s->selected == looked, "the node to look at isn't selected");
        broken = s->edit.addNode("Filter.Slope", {0, 300});
        check(
            !s->edit.program() && s->edit.problems().at(0).node == broken,
            "the unconnected node has no problem of its own");
        frames = 5;
        phase = 2;
    } else if (phase == 2) {   // a few frames with it drawn
        if (frames < 10) return;
        check(s->finished && s->result.spawns.size() == sparse, "the last preview went away");
        runs = s->runs;
        s->edit.undo();
        s->edit.undo();
        s->placeNodes = true;
        check(s->edit.find(broken) < 0 && !s->edit.canUndo(), "undo didn't take both changes back");
        phase = 3;
    } else {
        check(s->result.spawns.size() == placed, "undo didn't bring the first preview back");
        check(savePcgGraph() && !s->edit.dirty(), "saving failed");
        // A spline, shaped as the viewport's tool does; each step undone on its own.
        const Entity spline = createSpline();
        const auto text = [&] {
            const auto* component = m_world.get<shockwave::Spline>(spline);
            return component ? component->points : std::string();
        };
        const std::string fresh = text();
        check(splineBeingShaped() == spline && s->clock.wanted(), "a new spline isn't ready to shape");
        pushUndo(m_world);
        check(insertSplinePoint(spline, 1, placementPoint() + glm::vec3(0, 0, 4)), "a point can't be added");
        const std::string bent = text();
        toggleSplineClosed(spline);
        check(m_world.get<shockwave::Spline>(spline)->closed, "three points don't close");
        check(deleteSplinePoint() && text() == bent, "a closed spline kept fewer than three points");
        undo();
        check(deleteSplinePoint() && text() == fresh, "deleting the point didn't take it away: " + text());
        undo();
        check(text() == bent, "undo didn't bring the point back");
        undo();
        check(text() == fresh, "undo didn't take the point away");
        undo();
        check(!m_world.alive(spline), "undo didn't take the spline away");
        clearProcedural(pcgPreviewVolume());
        check(generated() == 0, "clearing left something");
        generateProcedural(pcgPreviewVolume());
        check(generated() == placed, "Generate didn't make what the preview showed");
        finish();
    }
}

}   // namespace editor
