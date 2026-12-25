#pragma once

// What running a graph in one piece and in cells have in common.

#include <Procedural/PcgCells.h>
#include <Procedural/PcgExecute.h>
#include <Procedural/Random.h>

#include <chrono>
#include <string>
#include <utility>
#include <vector>

namespace shockwave::pcg {

using Clock = std::chrono::steady_clock;
inline double msSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
inline size_t pointsIn(const PcgValue& value) { return value.points ? value.points->size() : 0; }

// One node on its inputs. The values it takes from elsewhere are given by slot(pin).
struct StepRun {
    std::vector<PcgValue> outputs;
    PcgNodeRun report;   // without its outputs
    std::string error;   // "node 'x': ..." when it failed
};
template <class Slot>
StepRun runStep(
    const PcgProgram& program, const PcgProgram::Step& step, const std::vector<PcgValue>& params,
    const PcgContext& context, PcgResult& result, Slot&& slot, const PcgCell* cell = nullptr,
    float reach = std::numeric_limits<float>::infinity()) {
    StepRun run;
    const auto start = Clock::now();
    std::vector<const PcgValue*> inputs(step.inputs.size(), nullptr);
    std::vector<PcgValue> converted(step.inputs.size());   // an Int going into a Float pin
    for (size_t i = 0; i < step.inputs.size(); ++i) {
        const PcgProgram::Input& input = step.inputs[i];
        switch (input.kind) {
        case PcgProgram::Input::Kind::None: break;
        case PcgProgram::Input::Kind::Constant: inputs[i] = &program.constants[input.index]; break;
        case PcgProgram::Input::Kind::Param: inputs[i] = &params[input.index]; break;
        case PcgProgram::Input::Kind::Slot: inputs[i] = slot(i); break;
        }
        if (!input.toFloat || !inputs[i]) continue;
        converted[i].type = PcgType::Float;
        converted[i].low.x = converted[i].high.x = static_cast<float>(inputs[i]->i);
        inputs[i] = &converted[i];
    }
    run.outputs.assign(step.outputs.size(), {});
    PcgCall call{context, *step.node, step.key, pcgNodeSeed(context.seed, step.key), inputs, run.outputs, result,
                 {},      cell,       reach};
    const bool ok = step.node->run(call);
    run.report = {step.name, step.node->id, 0, 0.0, {}};
    bool tooMany = false;
    for (const PcgValue& value : run.outputs) {
        run.report.points += pointsIn(value);
        tooMany = tooMany || pointsIn(value) > PcgPointSet::kMaxPoints;
    }
    if (step.outputs.empty() && !inputs.empty() && inputs[0]) run.report.points = pointsIn(*inputs[0]);
    run.report.ms = msSince(start);
    if (!ok)
        run.error = "node '" + step.name + "': " + (call.error.empty() ? "failed" : call.error);
    else if (tooMany)
        run.error = "node '" + step.name + "' made more than " + std::to_string(PcgPointSet::kMaxPoints) + " points";
    return run;
}

// The graph in cells. params are the volume's; result has nothing yet and gets everything
// but ms. False when it can't be, with result.together: run it in one piece.
bool executeCells(
    const PcgProgram& program, const PcgContext& context, const PcgCellGrid& grid, const std::vector<PcgValue>& params,
    const PcgExecuteOptions& options, PcgResult& result);

}   // namespace shockwave::pcg
