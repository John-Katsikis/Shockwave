#include "PcgRun.h"

#include <Procedural/Random.h>

#include <algorithm>

namespace shockwave {

using pcg::Clock;
using pcg::msSince;
using pcg::pointsIn;

size_t PcgResult::placed() const {
    size_t count = spawns.size();
    for (const PcgInstances& each : instances) count += each.instances.size();
    return count;
}

bool PcgContext::terrainHeight(float x, float z, float& height, glm::vec3& normal, size_t* which) const {
    if (reads) reads->add(x, z);
    bool found = false;
    for (size_t i = 0; i < terrains.size(); ++i) {
        const PcgTerrain& terrain = terrains[i];
        const float tx = x - terrain.corner.x, tz = z - terrain.corner.z, size = terrain.data->size();
        if (!(tx >= 0.0f && tz >= 0.0f && tx <= size && tz <= size)) continue;
        const float at = terrain.corner.y + shockwave::terrainHeight(*terrain.data, tx, tz);
        if (found && at <= height) continue;
        found = true;
        height = at;
        normal = terrainNormal(*terrain.data, tx, tz);
        if (which) *which = i;
    }
    return found;
}

PcgResult executePcg(
    const PcgProgram& program, const PcgContext& context,
    const std::vector<std::pair<std::string, std::string>>& paramOverrides, const PcgExecuteOptions& options) {
    PcgResult result;
    const auto start = Clock::now();
    auto stop = [&](int line, std::string message) {
        if (!message.empty()) result.problems.push_back({line, std::move(message), false});
        result.spawns.clear();
        result.instances.clear();
        result.flatten.clear();
        result.debug.clear();
        result.ms = msSince(start);
        return std::move(result);
    };

    if (!program.inputs.empty())
        return stop(1, "it has an input, '" + program.inputs.front() + "', so it only runs as a node in another graph");

    std::vector<PcgValue> params;
    params.reserve(program.params.size());
    for (const PcgProgram::Param& param : program.params) params.push_back(param.value);
    for (const auto& [name, text] : paramOverrides) {
        const PcgProgram::Param* param = program.findParam(name);
        if (!param) return stop(0, "the graph has no param '" + name + "'");
        std::string error;
        if (!pcgParamValue(
                *param, text, context.content, params[static_cast<size_t>(param - program.params.data())], error))
            return stop(param->line, "param '" + name + "': " + error);
    }

    if (const PcgCellGrid grid(context); grid.count() > 1) {
        if (grid.count() > PcgCellGrid::kMostCells)
            return stop(
                1, "the volume has more than " + std::to_string(PcgCellGrid::kMostCells) +
                       " cells: use a larger cell_size");
        if (pcg::executeCells(program, context, grid, params, options, result)) {
            if (!result.ok) return stop(0, "");
            result.ms = msSince(start);
            return result;
        }
    }

    std::vector<PcgValue> slots(program.slots);
    size_t alive = 0;
    for (const PcgProgram::Step& step : program.steps) {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed)) {
            result.cancelled = true;
            return stop(0, "");
        }
        if (step.used || options.runUnused) {
            pcg::StepRun run = pcg::runStep(
                program, step, params, context, result, [&](size_t pin) { return &slots[step.inputs[pin].index]; });
            std::vector<PcgValue>& outputs = run.outputs;
            if (options.keepOutputs) run.report.outputs = outputs;
            result.nodes.push_back(std::move(run.report));
            if (!run.error.empty()) return stop(step.line, run.error);
            for (size_t i = 0; i < outputs.size(); ++i) {
                alive += pointsIn(outputs[i]);
                slots[step.outputs[i]] = std::move(outputs[i]);
            }
            result.peakPoints = std::max(result.peakPoints, alive);
        }
        for (const uint32_t slot : step.frees) {
            alive -= pointsIn(slots[slot]);
            slots[slot] = {};
        }
    }
    result.ok = true;
    result.ms = msSince(start);
    return result;
}

}   // namespace shockwave
