// The components, and what a graph refers to, for the asset graph (docs/AssetResidency.md).
#include <Procedural/PcgCells.h>
#include <Procedural/PcgComponents.h>

#include <Engine/AssetReferences.h>
#include <Engine/Components.h>

#include <algorithm>

namespace shockwave {

void registerProceduralComponents() {
    registerComponent<PcgVolume>(
        "PcgVolume",
        {field("graph", &PcgVolume::graph), field("half_extents", &PcgVolume::halfExtents),
         field("seed", &PcgVolume::seed), field("params", &PcgVolume::params), field("enabled", &PcgVolume::enabled),
         field("baked_hash", &PcgVolume::bakedHash),
         field("cell_size", &PcgVolume::cellSize, 1.0f, kPcgSmallestCell, kPcgLargestCell),
         enumField("mode", &PcgVolume::mode, {"baked", "at_play"})},
        "Gameplay");
    registerComponent<PcgGenerated>("PcgGenerated", {field("volume", &PcgGenerated::volume)}, "Gameplay");
    registerAssetPathField("PcgVolume", "graph", AssetKind::Procedural);
    registerAssetProvider("procedural", {".swpcg"}, [](AssetReader& r, std::string& error) {
        PcgDocument document;
        if (!parsePcgText(r.text(), r.id(), document, error)) return false;
        auto refer = [&](const std::string& text, AssetKind kind, const std::string& via, int line) {
            PcgValue value;
            std::string why;   // the compiler reports what isn't a literal
            if (parsePcgValue(text, PcgType::Asset, false, value, why) && !value.text.empty())
                r.content(value.text, via, line, kind);
        };
        for (const auto& param : document.params)
            if (param.type == PcgType::Asset) refer(param.value, AssetKind::Other, "param " + param.name, param.line);
        for (const auto& node : document.nodes) {
            if (node.type == kPcgGraphNode)
                r.content(node.graph, "node " + node.name, node.line, AssetKind::Procedural);
            const auto desc = findPcgNode(node.type);
            if (!desc) continue;
            for (const auto& input : node.inputs) {
                const auto pin = std::find_if(
                    desc->inputs.begin(), desc->inputs.end(), [&](const PcgPinDesc& p) { return p.name == input.pin; });
                if (pin != desc->inputs.end() && pin->type == PcgType::Asset)
                    refer(input.text, pin->asset, "node " + node.name + ", input " + input.pin, input.line);
            }
        }
        return true;
    });
}

}   // namespace shockwave
