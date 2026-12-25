#pragma once

// Procedural graphs: a .swpcg file in Content that fills a PcgVolume with things. Like a
// circuit (Circuits/Circuit.h) in how it's written, but it runs once, with no events, and
// every wire carries a whole set of points:
//
//   shockwave_pcg 1
//   # Rocks on gentle ground.
//
//   param spacing Float 2.5   # metres between rocks
//   param rock Asset "Prefabs/Rock.swprefab"
//
//   node area Source.Volume
//
//   node scatter Sample.Poisson
//     in points = area.points
//     in spacing = spacing
//
//   node vary Transform.Randomise
//     in points = scatter.points
//     in yaw = 0 360
//
//   node place Output.Prefab
//     in points = vary.points
//     in prefab = rock
//
//   editor
//     area -600 0
//   end
//
// A graph can be a node in another one: `node trees Graph "Procedural/Forest.swpcg"`. Its
// params are pins there, and so are its inputs and outputs, which only such a graph has:
//
//   input ground Points
//   output trees Points = vary.points
//
// docs/Procedural.md is the guide; docs/PcgNodes.md lists the nodes.

#include <Core/Log.h>
#include <Engine/SplineMath.h>
#include <Procedural/PointSet.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <istream>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shockwave {

SW_LOG_CATEGORY(LogProcedural);

// What a pin carries. Asset is the path of a file in Content. A Spline
// is a curve in the world, from a Spline component.
enum class PcgType : uint8_t { Points, Spline, Float, Int, Bool, Vec3, String, Asset };
const char* pcgTypeName(PcgType type);
bool parsePcgType(std::string_view name, PcgType& type);
// Whether a value of this type can be written in the file: not Points or Spline.
bool pcgLiteral(PcgType type);

struct PcgSpline {
    SplineCurve curve;
    float width = 0.0f;   // metres across
};

struct PcgValue {
    PcgType type = PcgType::Float;
    // Float: x. Vec3: xyz. On a range pin, from low to high; otherwise both are the value.
    glm::vec3 low{0.0f}, high{0.0f};
    int32_t i = 0;   // Int, Bool
    std::string text;   // String, Asset
    std::shared_ptr<const PcgPointSet> points;   // never changed once on a wire
    std::shared_ptr<const PcgSpline> spline;
};
// true, 3, 2.5, "text", 1 2 3; on a range pin two of them (0 360) or one for both ends.
bool parsePcgValue(std::string_view text, PcgType type, bool range, PcgValue& value, std::string& error);
std::string formatPcgValue(const PcgValue& value, bool range);

// `name=value; name=value` <-> pairs (PcgVolume::params). Quotes protect ; and =.
std::vector<std::pair<std::string, std::string>> parsePcgParams(std::string_view text);
std::string formatPcgParams(const std::vector<std::pair<std::string, std::string>>& params);

// The type of a node that is another graph.
inline constexpr std::string_view kPcgGraphNode = "Graph";

// A .swpcg as written. parsePcg checks only the syntax; compilePcg (PcgProgram.h) checks
// that it makes sense.
struct PcgDocument {
    struct Param {
        std::string name;
        PcgType type = PcgType::Float;
        std::string value;   // literal text; empty: the type's zero
        std::string comment;   // after # on its line: what it's for
        // Float and Int: `range from to` after the value, the ends of the Inspector's slider.
        // Nothing stops a volume from going past them.
        bool hasRange = false;
        glm::vec2 range{0.0f, 1.0f};
        int line = 0;
        bool operator==(const Param& o) const {
            return name == o.name && type == o.type && value == o.value && comment == o.comment &&
                   hasRange == o.hasRange && (!hasRange || range == o.range);
        }
    };
    // What another graph connects when this one is a node in it. An input is used by name,
    // like a param; an output passes on what node.pin has.
    struct Port {
        std::string name;
        PcgType type = PcgType::Points;
        std::string source;   // outputs only: node.pin; empty: nothing yet
        std::string comment;
        int line = 0;
        bool operator==(const Port& o) const {
            return name == o.name && type == o.type && source == o.source && comment == o.comment;
        }
    };
    // `in pin = text`: a literal, a param's name, or node.pin.
    struct Input {
        std::string pin, text;
        int line = 0;
        bool operator==(const Input& o) const { return pin == o.pin && text == o.text; }
    };
    struct Node {
        std::string name, type;
        std::string graph;   // type kPcgGraphNode only: the .swpcg it is
        std::string note;   // editor annotation, @note in the editor block
        std::vector<Input> inputs;
        glm::vec2 position{0.0f};
        bool placed = false;
        int line = 0;
        bool operator==(const Node& o) const {
            return name == o.name && type == o.type && graph == o.graph && note == o.note && inputs == o.inputs &&
                   position == o.position && placed == o.placed;
        }
    };
    std::string description;   // the comment lines before the first param or node
    std::vector<Param> params;
    std::vector<Port> inputs, outputs;
    std::vector<Node> nodes;
    bool operator==(const PcgDocument&) const = default;   // lines don't count
};

// file names the source in errors ("file:line: message").
bool parsePcg(std::istream& in, const std::string& file, PcgDocument& document, std::string& error);
bool parsePcgText(std::string_view text, const std::string& file, PcgDocument& document, std::string& error);
void writePcg(std::ostream& out, const PcgDocument& document);

}   // namespace shockwave
