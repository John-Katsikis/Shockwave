#include <Procedural/PcgExecute.h>

#include <Procedural/Random.h>

#include <algorithm>
#include <chrono>

namespace shockwave {

namespace {
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

size_t pointsIn(const PcgValue& value) { return value.points ? value.points->size() : 0; }
}   // namespace

size_t PcgResult::placed() const {
    size_t count = spawns.size();
    for (const PcgInstances& each : instances) count += each.instances.size();
    return count;
}

bool PcgContext::terrainHeight(float x, float z, float& height, glm::vec3& normal, size_t* which) const {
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

    std::vector<PcgValue> slots(program.slots);
    std::vector<PcgValue> converted;   // an Int going into a Float pin
    std::vector<const PcgValue*> inputs;
    std::vector<PcgValue> outputs;
    size_t alive = 0;
    for (const PcgProgram::Step& step : program.steps) {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed)) {
            result.cancelled = true;
            return stop(0, "");
        }
        if (step.used || options.runUnused) {
            const auto stepStart = Clock::now();
            inputs.assign(step.inputs.size(), nullptr);
            converted.assign(step.inputs.size(), {});
            for (size_t i = 0; i < step.inputs.size(); ++i) {
                const PcgProgram::Input& input = step.inputs[i];
                switch (input.kind) {
                case PcgProgram::Input::Kind::None: break;
                case PcgProgram::Input::Kind::Constant: inputs[i] = &program.constants[input.index]; break;
                case PcgProgram::Input::Kind::Param: inputs[i] = &params[input.index]; break;
                case PcgProgram::Input::Kind::Slot: inputs[i] = &slots[input.index]; break;
                }
                if (!input.toFloat || !inputs[i]) continue;
                converted[i].type = PcgType::Float;
                converted[i].low.x = converted[i].high.x = static_cast<float>(inputs[i]->i);
                inputs[i] = &converted[i];
            }
            outputs.assign(step.outputs.size(), {});
            PcgCall call{context, *step.node, step.key, pcgNodeSeed(context.seed, step.key), inputs, outputs, result};
            const bool ok = step.node->run(call);
            PcgNodeRun run{step.name, step.node->id, 0, 0.0, {}};
            bool tooMany = false;
            for (const PcgValue& value : outputs) {
                run.points += pointsIn(value);
                tooMany = tooMany || pointsIn(value) > PcgPointSet::kMaxPoints;
            }
            if (step.outputs.empty() && !inputs.empty() && inputs[0]) run.points = pointsIn(*inputs[0]);
            run.ms = msSince(stepStart);
            if (options.keepOutputs) run.outputs = outputs;
            result.nodes.push_back(std::move(run));
            if (!ok)
                return stop(step.line, "node '" + step.name + "': " + (call.error.empty() ? "failed" : call.error));
            if (tooMany)
                return stop(
                    step.line,
                    "node '" + step.name + "' made more than " + std::to_string(PcgPointSet::kMaxPoints) + " points");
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
