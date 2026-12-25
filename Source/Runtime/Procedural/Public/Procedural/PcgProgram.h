#pragma once

// Compiling procedural graphs: a PcgDocument checked and put in running order.
// `player --pcg file --dump` prints the result.

#include <Procedural/PcgGraph.h>
#include <Procedural/PcgNodes.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace shockwave {

struct PcgProblem {
    int line = 0;
    std::string message;
    bool warning = false;
};

struct PcgProgram {
    static constexpr size_t kMaxNodes = 200;   // in a file
    static constexpr size_t kMaxSteps = 1000;   // with those of the graphs it uses
    static constexpr size_t kMaxDepth = 8;   // graphs in graphs

    struct Input {
        enum class Kind : uint8_t { None, Constant, Param, Slot };
        Kind kind = Kind::None;
        uint32_t index = 0;   // into constants, params or the running graph's slots
        bool toFloat = false;   // an Int going into a Float pin
    };
    struct Step {
        std::shared_ptr<const PcgNodeDesc> node;
        std::string name;   // the node's name in the file; forest/scatter: in the graph that node forest is
        int line = 0;   // in this file, so for forest/scatter that of node forest
        // What its seeds come from: its place among the file's nodes, so renaming a node
        // keeps its results and reordering nodes changes them. In a graph used as a node,
        // that node's key too, so two uses of one graph differ.
        uint64_t key = 0;
        bool used = false;   // leads to an output; others only run to be inspected
        std::vector<Input> inputs;   // one per pin
        std::vector<uint32_t> outputs;   // a slot per pin
        std::vector<uint32_t> frees;   // slots nothing reads after this step
    };
    struct Param {
        std::string name;
        PcgValue value;
        std::string comment;
        AssetKind asset = AssetKind::Other;   // Asset: what the pins it feeds need
        bool hasRange = false;   // for a slider
        glm::vec2 range{0.0f, 1.0f};
        int line = 0;
    };
    // A node that is a graph: its nodes' steps are named name/..., and what's on each of
    // its outputs is on this step's pin.
    struct Group {
        std::string name;
        std::vector<std::pair<std::string, size_t>> outputs;
    };

    std::string path;   // inside Content
    std::vector<Step> steps;   // in running order
    std::vector<PcgValue> constants;
    std::vector<Param> params;
    std::vector<Group> groups;
    std::vector<std::string> graphs;   // the .swpcg files it uses as nodes, and those they use
    std::vector<std::string> inputs;   // its own: with any, it only runs as a node
    uint32_t slots = 0;
    uint64_t nodeVersion = 0;   // pcgNodeVersion() it was compiled against

    const Param* findParam(std::string_view name) const;
};

// Checks document and compiles it: null when there are errors; problems gets errors and
// warnings either way. content is the project's Content folder, where assets must exist;
// empty skips that.
std::shared_ptr<const PcgProgram> compilePcg(
    const PcgDocument& document, std::string path, const std::filesystem::path& content,
    std::vector<PcgProblem>& problems);
// A node's description. For a graph used as a node, made from its file in content: inputs and
// params are its input pins. Null with error when there's no such type or file.
std::shared_ptr<const PcgNodeDesc>
pcgNodeDesc(const PcgDocument::Node& node, const std::filesystem::path& content, std::string& error);
std::string dumpPcg(const PcgProgram& program);
// A param's value for one volume: its text parsed as the param's type, with an asset
// checked as compilePcg does.
bool pcgParamValue(
    const PcgProgram::Param& param, std::string_view text, const std::filesystem::path& content, PcgValue& value,
    std::string& error);

// Loads, compiles and caches .swpcg files from Content (prefabs().contentFolder()). One per
// process (pcgLibrary()); thread-safe.
class PcgLibrary {
public:
    // The compiled graph, or null. problems gets "file:line: message" lines, warnings too.
    std::shared_ptr<const PcgProgram> load(std::string_view path, std::vector<std::string>* problems = nullptr);
    std::filesystem::path file(std::string_view path) const;
    // Compiles changed files again, at most every interval seconds; pass the frame time.
    // Returns the paths compiled again.
    std::vector<std::string> poll(double frameDt, double interval = 0.5);
    void clear();

private:
    struct Entry {
        std::shared_ptr<const PcgProgram> program;
        std::vector<std::string> problems;
        std::filesystem::file_time_type modified{};
        std::vector<std::pair<std::string, std::filesystem::file_time_type>> graphs;   // it uses
        uint64_t nodeVersion = 0;
        bool exists = false;
    };
    Entry compile(const std::string& path) const;

    mutable std::mutex m_mutex;
    std::unordered_map<std::string, Entry> m_entries;
    double m_pollTimer = 0.0;
};

PcgLibrary& pcgLibrary();

}   // namespace shockwave
