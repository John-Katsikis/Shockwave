// The Material window: one material file (.swmaterial, A02, docs/MaterialSchema.md) at a
// time, with what it inherits and what it changes. Values it sets are shown in the accent
// colour with an Inherit button that removes them; the rest show the parent's value, and
// editing one makes it an override. Every edit is saved straight to the file (canonical
// order, comments dropped), and the asset folder reloads it, so the viewport updates on
// the next frame. Each save is a step on the editor's undo journal (Ctrl+Z, Edit > Undo).
// A preview sphere with the material draws in the viewport, in the scene's own light, like
// the Material graph window's. Also: new materials, putting them on objects and model parts.
#include "Editor.h"

#include <Assets/Material.h>
#include <Assets/MaterialGraph.h>
#include <GameFramework/Surfaces.h>
#include <UI/Gui.h>

#include <imgui_stdlib.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;
using shockwave::MaterialFile;
using shockwave::MaterialParamInfo;
using shockwave::MaterialSlot;
using shockwave::MaterialValueType;

namespace {

std::string pretty(std::string text) {
    std::replace(text.begin(), text.end(), '_', ' ');
    if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return text;
}

template <class T>
T& member(shockwave::MaterialParams& p, const MaterialParamInfo& info) {
    return *reinterpret_cast<T*>(reinterpret_cast<char*>(&p) + info.offset);
}
template <class T>
const T& member(const shockwave::MaterialParams& p, const MaterialParamInfo& info) {
    return *reinterpret_cast<const T*>(reinterpret_cast<const char*>(&p) + info.offset);
}

// A row's label, in the accent colour when this file sets the value itself.
void overrideLabel(const char* label, bool overridden) {
    if (overridden) ImGui::PushStyleColor(ImGuiCol_Text, gui::accent());
    gui::propertyLabel(overridden ? (std::string(label) + " *").c_str() : label);
    if (overridden) ImGui::PopStyleColor();
}

const char* const kWrapNames[] = {"repeat", "clamp", "mirror"};
const char* const kFilterNames[] = {"linear", "nearest"};
const char* const kMipNames[] = {"none", "nearest", "linear"};

}   // namespace

void Editor::openMaterial(const std::string& path) {
    m_materialPath = path;
    m_showMaterial = true;
    m_materialLoadError.clear();
    if (!shockwave::loadMaterialFile(m_project.assetFolder / path, m_materialEdit, m_materialLoadError))
        m_materialEdit = {};
}

std::string Editor::newMaterial(
    const std::string& folder, const std::string& base, const std::string& parent, const std::string& parentMaterial) {
    const std::string dir = folder.empty() ? "Materials/" : folder + "/";
    std::string path = dir + base + ".swmaterial";
    for (int n = 2; fs::exists(m_project.assetFolder / path); ++n)
        path = dir + base + " " + std::to_string(n) + ".swmaterial";
    MaterialFile file;
    file.parent = parent;
    file.parentMaterial = parentMaterial;
    if (parent.empty()) {
        // A material of its own starts with the values people change first, written out.
        for (const char* key : {"base_color", "metallic", "roughness"}) file.setValue(key, true);
    }
    std::error_code ec;
    fs::create_directories((m_project.assetFolder / path).parent_path(), ec);
    std::string problem;
    if (!shockwave::saveMaterialFile(m_project.assetFolder / path, file, problem)) {
        error("Couldn't create " + path + ": " + problem);
        return {};
    }
    log("Created " + path + (parent.empty() ? "" : ", starting from " + parent));
    logAssetChanges(m_assetFolder->refresh());
    openMaterial(path);
    return path;
}

bool Editor::applyMaterial(shockwave::Entity e, const std::string& material, const std::string& part) {
    const shockwave::MaterialHandle handle = engine().assets().findMaterial(material);
    if (!handle.valid()) {
        warn(material + " isn't loaded yet");
        return false;
    }
    if (auto* renderer = m_world.get<shockwave::MeshRenderer>(e)) {
        pushUndo(m_world);
        renderer->material = handle;
        log("Gave " + displayName(e) + " the material " + material);
        return true;
    }
    auto* instance = m_world.get<shockwave::ModelRenderer>(e);
    const auto model = instance ? engine().assets().model(instance->model) : nullptr;
    if (!model) {
        if (m_world.alive(e)) warn(displayName(e) + " has no MeshRenderer or ModelRenderer to put " + material + " on");
        return false;
    }
    const auto replaces = [&](const shockwave::ModelMaterial& source) {
        return !source.name.empty() && (part.empty() || source.name == part);
    };
    if (std::none_of(model->data.materials.begin(), model->data.materials.end(), replaces)) {
        warn(
            "No named material on " + displayName(e) + " to replace" + (part.empty() ? "" : " (" + part + ")") +
            "; unnamed materials can't be overridden, name them in the modelling tool");
        return false;
    }
    pushUndo(m_world);
    for (const auto& source : model->data.materials) {
        if (!replaces(source)) continue;
        auto& overrides = instance->materials;
        const auto it = std::find_if(overrides.begin(), overrides.end(), [&](const shockwave::MaterialOverride& o) {
            return o.part == source.name;
        });
        if (it != overrides.end())
            it->material = handle;
        else
            overrides.push_back({source.name, handle});
    }
    log("Gave " + displayName(e) + (part.empty() ? "" : "'s " + part) + " the material " + material);
    return true;
}

void Editor::drawModelMaterials(shockwave::Entity e) {
    auto* instance = m_world.get<shockwave::ModelRenderer>(e);
    const auto asset = instance ? engine().assets().model(instance->model) : nullptr;
    if (!asset) return;
    ImGui::SeparatorText("Materials");
    const std::string modelName = engine().assets().modelName(instance->model);
    for (size_t i = 0; i < asset->data.materials.size(); ++i) {
        const auto& material = asset->data.materials[i];
        ImGui::PushID(static_cast<int>(i));
        const shockwave::MaterialOverride* o = shockwave::findMaterialOverride(instance->materials, material.name);
        const std::string replacement = o ? engine().assets().materialName(o->material) : std::string();
        const std::string title = (material.name.empty() ? std::string("Unnamed material") : material.name) +
                                  (replacement.empty() ? "" : "  ->  " + replacement);
        const bool open = ImGui::TreeNode("##part", "%s", title.c_str());
        // Drop a material on the row to replace this part's.
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kMaterialPayload))
                applyMaterial(e, static_cast<const char*>(payload->Data), material.name);
            ImGui::EndDragDropTarget();
        }
        if (open) {
            if (material.name.empty()) {
                ImGui::TextDisabled("Name it in the modelling tool to replace it here.");
            } else {
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##replace", replacement.empty() ? "its own" : replacement.c_str())) {
                    if (ImGui::Selectable("its own", !o) && o) {
                        pushUndo(m_world);
                        std::erase_if(instance->materials, [&](const auto& x) { return x.part == material.name; });
                    }
                    for (const auto& [name, handle] : engine().assets().materials())
                        if (ImGui::Selectable(name.c_str(), name == replacement) && name != replacement)
                            applyMaterial(e, name, material.name);
                    ImGui::EndCombo();
                }
                ImGui::SetItemTooltip("Draw this part with a material from Content instead; drop one here");
                if (gui::button("Make instance")) {
                    // A material that starts as exactly this one, ready to change.
                    const std::string path = newMaterial("Materials", material.name, modelName, material.name);
                    if (!path.empty()) applyMaterial(e, path, material.name);
                }
                ImGui::SetItemTooltip("A new .swmaterial inheriting this part's material, put on this part");
                if (o) {
                    gui::toolbarNext(gui::buttonWidth("Edit") + gui::buttonWidth("Reset to source"));
                    if (gui::button("Edit")) openMaterial(replacement);
                    ImGui::SameLine();
                    if (gui::button("Reset to source")) {
                        pushUndo(m_world);
                        std::erase_if(instance->materials, [&](const auto& x) { return x.part == material.name; });
                    }
                }
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

// The preview sphere, in the viewport, while the window shows a material that resolves.
void Editor::renderMaterialPreview(shockwave::Renderer& renderer) {
    if (!m_showMaterial || !m_materialPreview || m_materialPath.empty() || !m_hasProject || lookingThroughSceneCamera())
        return;
    const shockwave::AssetFolder::File* file = m_assetFolder ? m_assetFolder->find(m_materialPath) : nullptr;
    const auto asset = file ? engine().assets().material(file->material) : nullptr;
    const shockwave::MeshHandle sphere = engine().assets().findMesh("sphere");
    if (!asset || !sphere.valid()) return;
    if (!m_materialPreviewPlaced) {
        m_materialPreviewAt = placementPoint();
        m_materialPreviewPlaced = true;
    }
    renderer.drawMesh(
        sphere, glm::translate(glm::mat4(1.0f), m_materialPreviewAt), asset->baseColorTexture, asset->baseColor,
        asset->draw);
}

// ---- --material-preview-test ------------------------------------------------------------------
// The smoke test (Tests/MaterialPreviewCheck.cmake): with --material open, the viewport draws
// more objects with the preview on than off (the sphere, in each pass it's in). Prints one line and exits 1 on a problem.
void Editor::runMaterialPreviewTest() {
    static int frame = 0;
    static uint32_t withPreview = 0;
    ++frame;
    std::string problem;
    if (frame == 2 && (!m_showMaterial || m_materialPath.empty()))
        problem = "--material didn't open a material";
    else if (frame == 6) {
        withPreview = engine().renderer().drawStats().objects;
        m_materialPreview = false;
        return;
    } else if (frame == 10) {
        const uint32_t without = engine().renderer().drawStats().objects;
        if (withPreview <= without)
            problem = "the viewport drew " + std::to_string(withPreview) + " objects with the preview and " +
                      std::to_string(without) + " without";
    } else {
        return;
    }
    if (!problem.empty()) std::fprintf(stderr, "material preview: %s\n", problem.c_str());
    std::printf(
        "material preview: a sphere with %s in the viewport; %s\n", m_materialPath.c_str(),
        problem.empty() ? "ok" : "FAILED");
    std::fflush(stdout);
    m_options.materialPreviewTest = false;
    m_exitCode = problem.empty() ? 0 : 1;
    engine().quit();
}

void Editor::drawMaterialWindow() {
    ImGui::SetNextWindowSize(ImVec2(560, 680), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Material", &m_showMaterial)) {
        ImGui::End();
        return;
    }
    if (!m_hasProject || m_materialPath.empty()) {
        ImGui::TextDisabled("Double-click a material in Content to edit it.\nRight-click Content for New material.");
        ImGui::End();
        return;
    }
    const auto& theme = gui::currentTheme();
    const shockwave::AssetFolder::File* file = m_assetFolder->find(m_materialPath);
    const auto asset = file ? engine().assets().material(file->material) : nullptr;
    ImGui::TextUnformatted(m_materialPath.c_str());
    if (!m_materialLoadError.empty()) {
        ImGui::TextColored(gui::semanticColor(theme.error), "%s", m_materialLoadError.c_str());
        if (gui::button("Reload")) openMaterial(m_materialPath);
        ImGui::End();
        return;
    }
    if (file && !file->error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(theme.error));
        ImGui::TextWrapped("%s", file->error.c_str());
        ImGui::PopStyleColor();
    }
    if (file)
        for (const std::string& warning : file->warnings) {
            ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(theme.warning));
            ImGui::TextWrapped("%s", warning.c_str());
            ImGui::PopStyleColor();
        }
    if (asset && !asset->fallback) {
        std::string chain;
        for (size_t i = 1; i < asset->desc.chain.size(); ++i) chain += (i > 1 ? "  <-  " : "") + asset->desc.chain[i];
        ImGui::TextDisabled("Inherits from: %s", chain.empty() ? "nothing (the defaults)" : chain.c_str());
        std::string features;
        for (uint32_t bit = 0; bit < shockwave::kMaterialFeatureCount; ++bit)
            if (asset->desc.features & (1u << bit))
                features += (features.empty() ? "" : ", ") + std::string(shockwave::materialFeatureName(1u << bit));
        ImGui::TextDisabled("Features: %s", features.empty() ? "plain" : features.c_str());
        const std::string draws =
            shockwave::materialEffectiveShading(asset->desc, engine().renderer().shadingSettings());
        ImGui::TextDisabled("Draws as: %s", draws.c_str());
        const auto omitted = shockwave::materialLowQualityOmissions(asset->desc);
        if (!omitted.empty()) {
            std::string list;
            for (const auto& name : omitted) list += (list.empty() ? "" : ", ") + name;
            ImGui::TextDisabled("Material quality low leaves out: %s", list.c_str());
        }
    }
    // The polish pass: a sphere with this material in the scene's light.
    ImGui::Checkbox("Preview sphere in the viewport", &m_materialPreview);
    ImGui::SetItemTooltip("A sphere drawn with this material in the scene's light; it isn't part of the scene");
    ImGui::SameLine();
    if (gui::button("Move in front of the camera")) {
        m_materialPreviewAt = placementPoint();
        m_materialPreviewPlaced = true;
    }
    const shockwave::MaterialParams defaults;
    const shockwave::MaterialParams& effective = asset && !asset->fallback ? asset->desc.params : defaults;
    MaterialFile& edit = m_materialEdit;
    bool commit = false;   // save now
    auto settled = [&](bool changed) {
        // Drags save when let go; everything else as soon as it changes.
        if (ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive())) commit = true;
    };
    const float inheritWidth = gui::buttonWidth("Inherit") + ImGui::GetStyle().ItemSpacing.x;

    ImGui::SeparatorText("Parent");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##parent", "none: starts from the defaults", &edit.parent);
    settled(false);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kMaterialPayload)) {
            edit.parent = static_cast<const char*>(payload->Data);
            edit.parentMaterial.clear();
            commit = true;
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kModelPayload)) {
            edit.parent = static_cast<const char*>(payload->Data);
            commit = true;
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SetItemTooltip("Drop a material or a model from Content here");
    if (!edit.parent.empty() && !shockwave::isMaterialFile(edit.parent)) {
        // A model parent: which of its materials.
        const auto model = engine().assets().model(engine().assets().findModel(edit.parent));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo(
                "##source", edit.parentMaterial.empty() ? "pick its material" : edit.parentMaterial.c_str())) {
            if (model)
                for (const auto& source : model->data.materials)
                    if (!source.name.empty() &&
                        ImGui::Selectable(source.name.c_str(), source.name == edit.parentMaterial)) {
                        edit.parentMaterial = source.name;
                        commit = true;
                    }
            ImGui::EndCombo();
        }
    }

    // Values, by group, in schema order.
    const std::pair<const char*, const char*> groups[] = {
        {"surface", "Surface"},    {"alpha", "Alpha"},         {"detail", "Detail layer"},
        {"layer", "Second layer"}, {"clearcoat", "Clearcoat"}, {"transmission", "Transmission"},
        {"skin", "Skin"},          {"hair", "Hair"},           {"water", "Water"}};
    // The family's own groups only (docs/Shading.md): another family's values do nothing.
    const int family = edit.isSet("family") ? edit.values.family : effective.family;
    for (const auto& [group, title] : groups) {
        if (!shockwave::materialFamilyUses(family, group)) continue;
        ImGui::SeparatorText(title);
        if (!gui::beginPropertyGrid(group)) continue;
        for (const MaterialParamInfo& info : shockwave::materialParams()) {
            if (std::string_view(info.group) != group) continue;
            ImGui::PushID(info.key);
            const bool set = edit.isSet(info.key);
            overrideLabel(pretty(info.key).c_str(), set);
            ImGui::SetNextItemWidth(set ? -inheritWidth : -1.0f);
            // Inherited values start from what the parent gives.
            shockwave::MaterialParams& values = edit.values;
            if (!set)
                std::memcpy(
                    reinterpret_cast<char*>(&values) + info.offset,
                    reinterpret_cast<const char*>(&effective) + info.offset,
                    info.type == MaterialValueType::Bool     ? sizeof(bool)
                    : info.type == MaterialValueType::Enum   ? sizeof(int)
                    : info.type == MaterialValueType::Vec2   ? sizeof(float) * 2
                    : info.type == MaterialValueType::Color3 ? sizeof(float) * 3
                    : info.type == MaterialValueType::Color4 ? sizeof(float) * 4
                                                             : sizeof(float));
            bool changed = false;
            const float lo = info.min, hi = info.max;
            switch (info.type) {
            case MaterialValueType::Float:
                changed = ImGui::DragFloat(
                    "##v", &member<float>(values, info), 0.005f * (hi - lo), lo, hi, "%.3f",
                    ImGuiSliderFlags_AlwaysClamp);
                break;
            case MaterialValueType::Vec2:
                changed = ImGui::DragFloat2(
                    "##v", &member<float>(values, info), 0.1f, lo, hi, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                break;
            case MaterialValueType::Color3:
                changed = ImGui::ColorEdit3(
                    "##v", &member<float>(values, info), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
                break;
            case MaterialValueType::Color4:
                changed = ImGui::ColorEdit4(
                    "##v", &member<float>(values, info), ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_AlphaBar);
                break;
            case MaterialValueType::Bool: changed = ImGui::Checkbox("##v", &member<bool>(values, info)); break;
            case MaterialValueType::Enum: {
                int& value = member<int>(values, info);
                if (ImGui::BeginCombo(
                        "##v", info.options[size_t(std::clamp(value, 0, int(info.options.size()) - 1))])) {
                    for (size_t i = 0; i < info.options.size(); ++i)
                        if (ImGui::Selectable(info.options[i], value == int(i)) && value != int(i)) {
                            value = int(i);
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
                break;
            }
            }
            ImGui::SetItemTooltip("%s", info.description);
            if (changed) edit.setValue(info.key, true);
            settled(changed);
            if (set) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Inherit")) {
                    edit.setValue(info.key, false);
                    commit = true;
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // What a hit on it sounds and looks like (DS1, docs/Surfaces.md): a name from the project's
    // Config/Surfaces.swsurfaces, read again when that file changes.
    {
        ImGui::SeparatorText("Surface");
        static fs::file_time_type tableTime{};
        static std::vector<std::string> tableNames;
        static bool tableRead = false;
        std::error_code ec;
        const fs::path tablePath = shockwave::surfaceTablePath(m_project.root);
        const auto time = fs::exists(tablePath, ec) ? fs::last_write_time(tablePath, ec) : fs::file_time_type{};
        if (!tableRead || time != tableTime) {
            tableRead = true;
            tableTime = time;
            tableNames.clear();
            shockwave::SurfaceTable table;
            std::vector<shockwave::Diagnostic> problems;
            shockwave::loadSurfaces(m_project.root, table, problems);
            for (const auto& r : table.surfaces) tableNames.push_back(r.name);
        }
        const std::string inherited =
            asset && !asset->fallback && !asset->desc.surface.empty() ? asset->desc.surface : "default";
        const std::string preview = edit.surface.empty() ? "the parent's (" + inherited + ")" : edit.surface;
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##surface", preview.c_str())) {
            if (ImGui::Selectable("the parent's", edit.surface.empty()) && !edit.surface.empty()) {
                edit.surface.clear();
                commit = true;
            }
            for (const std::string& name : tableNames)
                if (ImGui::Selectable(name.c_str(), edit.surface == name) && edit.surface != name) {
                    edit.surface = name;
                    commit = true;
                }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The decal, effect and sound a bullet hit makes, from Config/Surfaces.swsurfaces");
        if (tableNames.empty())
            ImGui::TextDisabled("This project has no Config/Surfaces.swsurfaces, so hits make no impacts");
        else if (
            !edit.surface.empty() && std::find(tableNames.begin(), tableNames.end(), edit.surface) == tableNames.end())
            ImGui::TextColored(
                gui::semanticColor(theme.warning), "%s isn't in the table: hits use default", edit.surface.c_str());
    }

    // A material graph (W4, docs/MaterialGraph.md): the .swmatgraph that fills in the surface,
    // and its params, each set here or left at the graph's (or the parent's) value.
    if (family == int(shockwave::MaterialFamily::Standard)) {
        ImGui::SeparatorText("Material graph");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##graph", "none (or the parent's): drop a .swmatgraph here", &edit.graph);
        settled(false);
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kMaterialGraphPayload)) {
                edit.graph = static_cast<const char*>(payload->Data);
                commit = true;
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::SetItemTooltip("Drop a material graph from Content here. Empty keeps the parent's graph, if any");
        const std::string graph = !edit.graph.empty() ? edit.graph : asset && !asset->fallback ? asset->desc.graph : "";
        if (!graph.empty() && gui::button("Edit graph")) openMaterialGraph(graph);
        // The graph's params, read again when its file changes.
        static std::string cachedPath;
        static fs::file_time_type cachedTime{};
        static std::vector<shockwave::MaterialGraphParam> cachedParams;
        static std::string cachedError;
        std::error_code ec;
        const fs::path file = m_project.assetFolder / graph;
        const auto time = graph.empty() ? fs::file_time_type{} : fs::last_write_time(file, ec);
        if (graph != cachedPath || time != cachedTime) {
            cachedPath = graph;
            cachedTime = time;
            cachedParams.clear();
            cachedError.clear();
            if (!graph.empty()) {
                std::ifstream in(file, std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                shockwave::MaterialGraph parsed;
                shockwave::MaterialGraphCode code;
                std::vector<shockwave::MaterialGraphError> errors;
                if (!in && text.empty())
                    cachedError = "can't open " + graph;
                else if (!shockwave::parseMaterialGraph(text, parsed, cachedError)) {
                } else if (!shockwave::compileMaterialGraph(parsed, code, errors))
                    cachedError = shockwave::materialGraphErrorText(errors);
                cachedParams = code.params;
            }
        }
        if (!cachedError.empty()) ImGui::TextColored(gui::semanticColor(theme.error), "%s", cachedError.c_str());
        if (!cachedParams.empty() && gui::beginPropertyGrid("graph params")) {
            for (const shockwave::MaterialGraphParam& param : cachedParams) {
                ImGui::PushID(param.name.c_str());
                auto own = std::find_if(
                    edit.graphParams.begin(), edit.graphParams.end(),
                    [&](const shockwave::MaterialGraphParamValue& v) { return v.name == param.name; });
                const bool set = own != edit.graphParams.end();
                overrideLabel(param.name.c_str(), set);
                // What it draws with now: this file's value, the chain's, or the graph's default.
                glm::vec4 value = param.value;
                const std::vector<float>* from = set ? &own->values : nullptr;
                if (!from && asset && !asset->fallback)
                    for (const auto& v : asset->desc.graphParams)
                        if (v.name == param.name) from = &v.values;
                if (from)
                    for (size_t c = 0; c < from->size() && c < 4; ++c) value[int(c)] = (*from)[c];
                ImGui::SetNextItemWidth(set ? -inheritWidth : -1.0f);
                bool changed = false;
                switch (param.components) {
                case 1: changed = ImGui::DragFloat("##v", &value.x, 0.01f); break;
                case 2: changed = ImGui::DragFloat2("##v", &value.x, 0.01f); break;
                case 3:
                    changed = ImGui::ColorEdit3("##v", &value.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
                    break;
                default:
                    changed = ImGui::ColorEdit4("##v", &value.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
                    break;
                }
                ImGui::SetItemTooltip("graph_param %s: the graph's param node of that name", param.name.c_str());
                if (changed) {
                    std::vector<float> values(&value.x, &value.x + param.components);
                    if (set)
                        own->values = values;
                    else
                        edit.graphParams.push_back({param.name, values});
                }
                settled(changed);
                if (set) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Inherit")) {
                        edit.graphParams.erase(std::find_if(
                            edit.graphParams.begin(), edit.graphParams.end(),
                            [&](const shockwave::MaterialGraphParamValue& v) { return v.name == param.name; }));
                        commit = true;
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // Texture slots: which texture, and how it's read.
    ImGui::SeparatorText("Textures");
    std::vector<std::string> textures;
    for (const auto& f : m_assetFolder->files())
        if (f.kind == shockwave::AssetFolder::Kind::Texture) textures.push_back(f.name);
    if (gui::beginPropertyGrid("material_slots")) {
        for (size_t s = 0; s < shockwave::kAllMaterialSlots; ++s) {
            const auto slot = MaterialSlot(s);
            if (!shockwave::materialFamilyUses(family, shockwave::materialSlotInfo(slot).group)) continue;
            ImGui::PushID(static_cast<int>(s));
            shockwave::MaterialSlotOverride& o = edit.slots[s];
            const shockwave::ResolvedSlot inherited =
                asset && !asset->fallback ? asset->desc.slots[s] : shockwave::ResolvedSlot{};
            overrideLabel(pretty(shockwave::materialSlotName(slot)).c_str(), !o.empty());
            std::string preview;
            if (o.hasTexture)
                preview = o.texture.empty() ? "none (cleared)" : o.texture;
            else if (!inherited.texture.empty())
                preview = (inherited.texture.modelTexture >= 0 ? inherited.texture.asset + "'s own"
                                                               : inherited.texture.asset) +
                          " (inherited)";
            else
                preview = "none";
            ImGui::SetNextItemWidth(o.hasTexture ? -inheritWidth : -1.0f);
            if (ImGui::BeginCombo("##texture", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
                if (ImGui::Selectable("none (clear)", o.hasTexture && o.texture.empty())) {
                    o.hasTexture = true;
                    o.texture.clear();
                    commit = true;
                }
                for (const std::string& name : textures)
                    if (ImGui::Selectable(name.c_str(), o.hasTexture && o.texture == name)) {
                        o.hasTexture = true;
                        o.texture = name;
                        commit = true;
                    }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip(
                "%s\nDrop a texture from Content here", shockwave::materialSlotInfo(slot).description);
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kTexturePayload)) {
                    o.hasTexture = true;
                    o.texture = static_cast<const char*>(payload->Data);
                    commit = true;
                }
                ImGui::EndDragDropTarget();
            }
            if (o.hasTexture) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Inherit")) {
                    o.hasTexture = false;
                    o.texture.clear();
                    commit = true;
                }
            }
            // How it's read, for slots with a texture.
            if ((o.hasTexture && !o.texture.empty()) || (!o.hasTexture && !inherited.texture.empty()) || o.hasUvSet ||
                o.hasTransform || o.hasSampler) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(1);
                if (ImGui::TreeNode(
                        "##reading", "UV and sampler%s", o.hasUvSet || o.hasTransform || o.hasSampler ? " *" : "")) {
                    int uvSet = int(o.hasUvSet ? o.uvSet : inherited.binding.uvSet);
                    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
                    if (ImGui::Combo(
                            "UV set", &uvSet,
                            "0\0"
                            "1\0")) {
                        o.hasUvSet = true;
                        o.uvSet = uint32_t(uvSet);
                        commit = true;
                    }
                    if (o.hasUvSet) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Inherit##uv")) o.hasUvSet = false, commit = true;
                    }
                    shockwave::UvTransform t = o.hasTransform ? o.transform : inherited.binding.transform;
                    float degrees = glm::degrees(t.rotation);
                    bool moved = ImGui::DragFloat2("Offset", &t.offset.x, 0.01f);
                    settled(moved);
                    bool scaled = ImGui::DragFloat2("Scale", &t.scale.x, 0.01f);
                    settled(scaled);
                    bool turned = ImGui::DragFloat("Rotation", &degrees, 0.5f, -360.0f, 360.0f, "%.1f deg");
                    settled(turned);
                    if (moved || scaled || turned) {
                        t.rotation = glm::radians(degrees);
                        o.hasTransform = true;
                        o.transform = t;
                    }
                    if (o.hasTransform && ImGui::SmallButton("Inherit##transform"))
                        o.hasTransform = false, commit = true;
                    shockwave::SamplerDesc d = o.hasSampler ? o.sampler : inherited.binding.sampler;
                    int wrapU = int(d.wrapU), wrapV = int(d.wrapV), mag = int(d.magFilter), min = int(d.minFilter);
                    int mip = d.mipmaps ? (d.mipFilter == shockwave::TextureFilter::Nearest ? 1 : 2) : 0;
                    int aniso = d.maxAnisotropy;
                    bool sampled = false;
                    sampled |= ImGui::Combo("Wrap U", &wrapU, kWrapNames, 3);
                    sampled |= ImGui::Combo("Wrap V", &wrapV, kWrapNames, 3);
                    sampled |= ImGui::Combo("Min filter", &min, kFilterNames, 2);
                    sampled |= ImGui::Combo("Mag filter", &mag, kFilterNames, 2);
                    sampled |= ImGui::Combo("Mip filter", &mip, kMipNames, 3);
                    const bool dragged = ImGui::SliderInt("Anisotropy", &aniso, 1, 16);
                    settled(dragged);
                    if (sampled || dragged) {
                        d.wrapU = shockwave::TextureWrap(wrapU);
                        d.wrapV = shockwave::TextureWrap(wrapV);
                        d.minFilter = shockwave::TextureFilter(min);
                        d.magFilter = shockwave::TextureFilter(mag);
                        d.mipmaps = mip != 0;
                        d.mipFilter = mip == 1 ? shockwave::TextureFilter::Nearest : shockwave::TextureFilter::Linear;
                        d.maxAnisotropy = uint8_t(aniso);
                        o.hasSampler = true;
                        o.sampler = d;
                        commit |= sampled;
                    }
                    if (o.hasSampler && ImGui::SmallButton("Inherit##sampler")) o.hasSampler = false, commit = true;
                    ImGui::TreePop();
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Saved as you edit (Ctrl+Z undoes). The file is rewritten in a standard order, so comments in "
                        "it aren't kept.");

    if (commit) saveMaterialEdit();
    ImGui::End();
}

namespace {
std::string readText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string();
}
}   // namespace

// Saves the window's material as one step on the editor's undo journal: the file's text
// before and after, so Ctrl+Z (anywhere in the editor) puts the old file back.
void Editor::saveMaterialEdit() {
    const fs::path file = m_project.assetFolder / m_materialPath;
    const std::string before = readText(file);
    std::string problem;
    if (!shockwave::saveMaterialFile(file, m_materialEdit, problem)) {
        error("Couldn't save " + m_materialPath + ": " + problem);
        return;
    }
    const std::string after = readText(file);
    if (after != before && !playing()) {
        m_materialUndo.push_back({m_materialPath, before, after});
        if (m_materialUndo.size() > 200) m_materialUndo.erase(m_materialUndo.begin());
        m_undoOrder.push_back(UndoKind::Material);
        m_materialRedo.clear();
        m_redo.clear();
        m_terrainRedo.clear();
        m_foliageRedo.clear();
        m_redoOrder.clear();
    }
    logAssetChanges(m_assetFolder->refresh());
}

void Editor::stepMaterialUndo(bool redo) {
    auto& from = redo ? m_materialRedo : m_materialUndo;
    auto& to = redo ? m_materialUndo : m_materialRedo;
    if (from.empty()) return;
    MaterialUndoStep step = std::move(from.back());
    from.pop_back();
    const fs::path file = m_project.assetFolder / step.path;
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::string& text = redo ? step.after : step.before;
        out.write(text.data(), std::streamsize(text.size()));
        if (!out) error("Couldn't write " + step.path);
    }
    log(std::string(redo ? "Redid" : "Undid") + " a change to " + step.path);
    if (step.path == m_materialPath) openMaterial(step.path);   // the window shows the file again
    logAssetChanges(m_assetFolder->refresh());
    to.push_back(std::move(step));
}

}   // namespace editor
