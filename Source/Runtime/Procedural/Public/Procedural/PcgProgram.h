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
    static constexpr size_t kMaxNodes = 200;

    struct Input {
        enum class Kind : uint8_t { None, Constant, Param, Slot };
        Kind kind = Kind::None;
        uint32_t index = 0;   // into constants, params or the running graph's slots
        bool toFloat = false;   // an Int going into a Float pin
    };
    struct Step {
        std::shared_ptr<const PcgNodeDesc> node;
        std::string name;   // the node's name in the file
        int line = 0;
        // What its seeds come from: its place among the file's nodes, so renaming a node
        // keeps its results and reordering nodes changes them.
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
        int line = 0;
    };

    std::string path;   // inside Content
    std::vector<Step> steps;   // in running order
    std::vector<PcgValue> constants;
    std::vector<Param> params;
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
