// Running a graph in cells. The nodes go one after another as always, each for all the cells
// before the next starts, so a node that looks across an edge finds its neighbours' points
// ready. Nodes that keep points apart take the cells in four turns, by colour.
//
// What isn't of any one cell (a list of entities, a curve, the points along it) is worked
// out once. The rest each cell does for its own points.
#include "PcgRun.h"

#include "PcgSceneHash.h"

#include <Core/Jobs.h>
#include <Core/SafePath.h>
#include <Engine/Levels.h>
#include <Procedural/PcgComponents.h>
#include <Procedural/Random.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <tuple>

namespace shockwave {

// ---- The grid -----------------------------------------------------------------------------------

PcgCellGrid::PcgCellGrid(const PcgContext& context) {
    const Transform t = Transform::fromMatrix(context.volumeTransform);
    const glm::vec3 size = glm::abs(context.volumeHalfExtents * t.scale) * 2.0f;
    half = glm::vec2(size.x, size.z) * 0.5f;
    side = {size.x, size.z};
    toVolume = glm::transpose(glm::mat4_cast(t.rotation));
    toVolume[3] = toVolume * glm::vec4(-t.position, 0.0f) + glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    if (!(context.cellSize > 0.0f) || !std::isfinite(size.x) || !std::isfinite(size.z)) return;
    const float most = std::clamp(context.cellSize, kPcgSmallestCell, kPcgLargestCell);
    const auto cells = [&](float metres) {
        return std::max(int(std::ceil(std::min(metres / most, float(kMostCells) + 1.0f) - 1e-3f)), 1);
    };
    nx = cells(size.x);
    nz = cells(size.z);
    side = {size.x / float(nx), size.z / float(nz)};
}

int PcgCellGrid::cellOf(const glm::vec3& world) const {
    const glm::vec3 at(toVolume * glm::vec4(world, 1.0f));
    const auto cell = [](float metres, float each, int count) {
        return static_cast<int>(std::clamp(std::floor(metres / each), 0.0f, float(count - 1)));
    };
    return cell(at.z + half.y, side.y, nz) * nx + cell(at.x + half.x, side.x, nx);
}

glm::vec4 PcgCellGrid::rect(int cell) const {
    constexpr float kBeyond = 1e5f;
    const glm::ivec2 at = place(cell);
    return {
        at.x == 0 ? -kBeyond : float(at.x) * side.x - half.x, at.y == 0 ? -kBeyond : float(at.y) * side.y - half.y,
        at.x == nx - 1 ? kBeyond : float(at.x + 1) * side.x - half.x,
        at.y == nz - 1 ? kBeyond : float(at.y + 1) * side.y - half.y};
}

float PcgCellGrid::distance(int cell, const glm::vec3& world) const {
    const glm::vec3 at(toVolume * glm::vec4(world, 1.0f));
    const glm::vec4 r = rect(cell);
    return glm::length(glm::max(glm::max(glm::vec2(r.x - at.x, r.y - at.z), glm::vec2(at.x - r.z, at.z - r.w)), 0.0f));
}

std::vector<int> PcgCellGrid::around(int cell) const {
    const glm::ivec2 at = place(cell);
    std::vector<int> cells;
    for (int z = std::max(at.y - 1, 0); z <= std::min(at.y + 1, nz - 1); ++z)
        for (int x = std::max(at.x - 1, 0); x <= std::min(at.x + 1, nx - 1); ++x)
            if (z * nx + x != cell) cells.push_back(z * nx + x);
    return cells;
}

// ---- Running ------------------------------------------------------------------------------------

namespace {

using PointsPtr = std::shared_ptr<const PcgPointSet>;

uint32_t bitsOf(float v) { return std::bit_cast<uint32_t>(v == 0.0f ? 0.0f : v); }
void hashNumbers(PcgHash& hash, std::initializer_list<float> numbers) {
    for (const float v : numbers) hash.number(bitsOf(v));
}
void hashPoint(PcgHash& hash, const PcgPoint& p) {
    hashNumbers(
        hash, {p.position.x, p.position.y, p.position.z, p.rotation.x, p.rotation.y, p.rotation.z, p.rotation.w,
               p.scale.x, p.scale.y, p.scale.z, p.density, p.boundsMin.x, p.boundsMin.y, p.boundsMin.z, p.boundsMax.x,
               p.boundsMax.y, p.boundsMax.z});
    hash.number(p.seed);
}
void hashPoints(PcgHash& hash, const PcgPointSet& set) {
    hash.number(set.size());
    for (const PcgPoint& p : set.points) hashPoint(hash, p);
    hash.number(set.attributes.size());
    for (const auto& [name, values] : set.attributes) {
        hash.text(name);
        for (const float v : values) hash.number(bitsOf(v));
    }
}

template <class Keep>
PointsPtr choose(const PcgPointSet& from, Keep&& keep) {
    std::vector<uint32_t> kept;
    for (uint32_t i = 0; i < from.size(); ++i)
        if (keep(from.points[i])) kept.push_back(i);
    return std::make_shared<const PcgPointSet>(from.pick(kept));
}
PcgValue pointsValue(PointsPtr points) {
    PcgValue value;
    value.type = PcgType::Points;
    value.points = std::move(points);
    return value;
}

// Where a step's pin gets its value.
struct From {
    int step = -1;   // none: a constant, a param or nothing
    size_t pin = 0;
    int seam = -1;   // it sees its neighbours' points there too
    float reach = 0.0f;   // how far across the edge it sees
};
// Points that cells around look at.
struct Seam {
    size_t step = 0, pin = 0;
    float reach = 0.0f;
    bool turns = false;   // only cells of a higher colour do
};
struct Plan {
    bool runs = false, perCell = false;
    bool deal = false;   // runs once, and its points are dealt to the cells
    bool part = false;   // PcgCell::part
    int apart = -1;   // the seam its own points make
    std::vector<From> from;
    std::vector<std::pair<size_t, size_t>> frees;   // steps' outputs no later step reads
};

// One cell's work.
struct Cell {
    bool dirty = true;
    std::vector<std::vector<PcgValue>> values;   // by step and pin
    PcgContext context;
    PcgReads reads;
    PcgResult result;
    std::vector<PointsPtr> seams;
    std::vector<uint32_t> points;
    size_t alive = 0, peak = 0;
    uint64_t inputs = 0, scene = 0;
    std::string error;
    double ms = 0.0;   // of the step running
};

class CellRun {
public:
    CellRun(
        const PcgProgram& program, const PcgContext& context, const PcgCellGrid& grid,
        const std::vector<PcgValue>& params, const PcgExecuteOptions& options, PcgResult& result)
        : m_program(program), m_context(context), m_grid(grid), m_params(params), m_options(options), m_result(result),
          m_plan(program.steps.size()), m_values(program.steps.size()), m_parts(program.steps.size()),
          m_cells(size_t(grid.count())) {}

    bool run();

private:
    bool plan();
    bool runOnce();
    void dealOut(size_t step, const std::vector<PcgValue>& outputs);
    void findDirty();
    bool runCells();
    bool runTurn(size_t step, const std::vector<int>& cells);
    void runCell(size_t step, int cell);
    bool spread();
    void gather();
    void keep();

    float reachOf(const PcgProgram::Step& step, const PcgPinDesc& pin) const;
    PcgValue shareOf(size_t step, size_t pin, int cell) const;   // of an input every cell has whole
    PointsPtr across(const Seam& seam, size_t index, int cell, bool turns) const;
    const PointsPtr& seamOf(int cell, size_t index) const;
    PointsPtr edge(const Seam& seam, int cell, const PcgPointSet& points) const;
    uint64_t hashEdge(const Seam& seam, const PcgPointSet* points, int seenBy) const;
    bool fail(size_t step, std::string message);
    bool cancelled();
    template <class Fn>
    void forCells(const std::vector<int>& cells, Fn&& fn);

    const PcgProgram& m_program;
    const PcgContext& m_context;
    const PcgCellGrid& m_grid;
    const std::vector<PcgValue>& m_params;
    const PcgExecuteOptions& m_options;
    PcgResult& m_result;
    std::vector<Plan> m_plan;
    std::vector<Seam> m_seams;
    std::vector<std::vector<PcgValue>> m_values;   // of steps that run once
    std::vector<std::vector<std::vector<PcgValue>>> m_parts;   // of those dealt out: by step, pin and cell
    std::vector<PcgNodeRun> m_reports;
    std::vector<Cell> m_cells;
    std::vector<int> m_dirty;
    PcgVolumeCells* m_before = nullptr;   // what's left of the last time
    std::optional<pcg::SceneHash> m_scene;
};

bool CellRun::fail(size_t step, std::string message) {
    m_result.problems.push_back({m_program.steps[step].line, std::move(message), false});
    return false;
}

bool CellRun::cancelled() {
    if (m_options.cancel && m_options.cancel->load(std::memory_order_relaxed)) m_result.cancelled = true;
    return m_result.cancelled;
}

template <class Fn>
void CellRun::forCells(const std::vector<int>& cells, Fn&& fn) {
    if (m_context.jobs && cells.size() > 1)
        m_context.jobs->parallelFor(cells.size(), 1, [&](size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) fn(cells[i]);
        });
    else
        for (const int cell : cells) fn(cell);
}

// The less a node sees across an edge, the fewer cells run again for a change there.
float CellRun::reachOf(const PcgProgram::Step& step, const PcgPinDesc& pin) const {
    if (pin.across == PcgAcross::None) return 0.0f;
    if (pin.across == PcgAcross::Seam) return m_grid.seam();
    float most = pin.upTo.empty() ? m_grid.reach() : 0.0f;
    for (const size_t other : pin.upTo) {
        const PcgProgram::Input& input = step.inputs[other];
        if (input.kind == PcgProgram::Input::Kind::None) continue;
        if (input.kind == PcgProgram::Input::Kind::Slot) return m_grid.reach();
        const PcgValue& value =
            input.kind == PcgProgram::Input::Kind::Constant ? m_program.constants[input.index] : m_params[input.index];
        most = std::max(most, input.toFloat ? float(value.i) : value.low.x);
    }
    // More than that, since points can have been moved out of the cell they were made in.
    return std::min(most + m_grid.seam(), m_grid.reach());
}

// Which steps run once, which per cell, and what they see of each other. False when the
// graph has to run in one piece.
bool CellRun::plan() {
    std::vector<std::pair<int, size_t>> filled(m_program.slots, {-1, 0});   // each slot by a step's pin
    std::vector<std::vector<int>> lastRead(m_plan.size());
    for (size_t s = 0; s < m_plan.size(); ++s) {
        const PcgProgram::Step& step = m_program.steps[s];
        Plan& plan = m_plan[s];
        plan.runs = step.used || m_options.runUnused;
        plan.from.resize(step.inputs.size());
        lastRead[s].assign(step.outputs.size(), int(s));
        bool shares = false;   // an input is a cell's own
        for (size_t i = 0; i < step.inputs.size(); ++i) {
            if (step.inputs[i].kind != PcgProgram::Input::Kind::Slot) continue;
            From& from = plan.from[i];
            std::tie(from.step, from.pin) = filled[step.inputs[i].index];
            const Plan& source = m_plan[size_t(from.step)];
            shares = shares || source.perCell || source.deal;
        }
        const PcgCells kind = step.node->cells;
        if (plan.runs && kind == PcgCells::Together && shares) {
            m_result.together = step.name;
            return false;
        }
        const bool makesPart = kind == PcgCells::MakePart || kind == PcgCells::MakeApart;
        plan.perCell = shares || makesPart;
        plan.part = makesPart && !shares;
        plan.deal = kind == PcgCells::Make && !shares;
        for (size_t o = 0; o < step.outputs.size(); ++o) filled[step.outputs[o]] = {int(s), o};
        if (!plan.runs || !plan.perCell) continue;
        for (size_t i = 0; i < plan.from.size(); ++i) {
            From& from = plan.from[i];
            if (from.step < 0) continue;
            lastRead[size_t(from.step)][from.pin] = int(s);
            const Plan& source = m_plan[size_t(from.step)];
            from.reach = reachOf(step, step.node->inputs[i]);
            if (from.reach == 0.0f || !(source.perCell || source.deal)) continue;
            from.seam = int(m_seams.size());
            m_seams.push_back({size_t(from.step), from.pin, from.reach, false});
        }
        if (plan.part ? kind == PcgCells::MakeApart : kind == PcgCells::Apart) {
            plan.apart = int(m_seams.size());
            m_seams.push_back({s, 0, m_grid.seam(), true});
        }
    }
    for (size_t s = 0; s < m_plan.size(); ++s)
        if (m_plan[s].perCell && m_plan[s].runs)
            for (size_t o = 0; o < lastRead[s].size(); ++o) m_plan[size_t(lastRead[s][o])].frees.emplace_back(s, o);
    return true;
}

bool CellRun::runOnce() {
    for (size_t s = 0; s < m_plan.size(); ++s) {
        const PcgProgram::Step& step = m_program.steps[s];
        const Plan& plan = m_plan[s];
        m_reports.push_back({step.name, step.node->id, 0, 0.0, {}});
        if (!plan.runs || plan.perCell) continue;
        if (cancelled()) return false;
        pcg::StepRun run =
            pcg::runStep(m_program, step, m_params, m_context, m_result, [&](size_t pin) -> const PcgValue* {
                return &m_values[size_t(plan.from[pin].step)][plan.from[pin].pin];
            });
        if (m_options.keepOutputs) run.report.outputs = run.outputs;
        m_reports[s] = std::move(run.report);
        if (!run.error.empty()) return fail(s, run.error);
        if (plan.deal)
            dealOut(s, run.outputs);
        else
            m_values[s] = std::move(run.outputs);
    }
    return true;
}

void CellRun::dealOut(size_t step, const std::vector<PcgValue>& outputs) {
    for (const PcgValue& output : outputs) {
        std::vector<PcgValue> parts(m_cells.size(), output);
        if (output.type == PcgType::Points) {
            static const PcgPointSet kNone;
            const PcgPointSet& all = output.points ? *output.points : kNone;
            std::vector<std::vector<uint32_t>> lying(m_cells.size());
            for (uint32_t i = 0; i < all.size(); ++i) lying[size_t(m_grid.cellOf(all.points[i].position))].push_back(i);
            for (size_t c = 0; c < parts.size(); ++c)
                parts[c].points = std::make_shared<const PcgPointSet>(all.pick(lying[c]));
        }
        m_parts[step].push_back(std::move(parts));
    }
}

// The part of an input that's the same in every cell which matters to this one.
PcgValue CellRun::shareOf(size_t s, size_t pin, int cell) const {
    const Plan& plan = m_plan[s];
    const PcgValue& whole = m_values[size_t(plan.from[pin].step)][plan.from[pin].pin];
    if (!whole.points) return whole;
    const float reach = plan.from[pin].reach;
    return pointsValue(choose(*whole.points, [&](const PcgPoint& p) {
        if (plan.part)   // boxes to make points in
            return m_grid.distance(cell, p.position) <=
                   glm::length(glm::max(glm::abs(p.boundsMin), glm::abs(p.boundsMax)) * glm::abs(p.scale));
        return reach == 0.0f ? m_grid.cellOf(p.position) == cell : m_grid.distance(cell, p.position) <= reach;
    }));
}

// A cell's points that those around it can see, by nothing but where they are.
PointsPtr CellRun::edge(const Seam& seam, int cell, const PcgPointSet& points) const {
    const std::vector<int> around = m_grid.around(cell);
    auto kept = std::make_shared<PcgPointSet>();
    for (const PcgPoint& p : points.points)
        if (std::ranges::any_of(around, [&](int other) { return m_grid.distance(other, p.position) <= seam.reach; }))
            kept->points.push_back(p);
    return kept;
}

const PointsPtr& CellRun::seamOf(int cell, size_t index) const {
    const Cell& own = m_cells[size_t(cell)];
    return own.dirty || m_plan[m_seams[index].step].deal ? own.seams[index]
                                                         : m_before->cells[size_t(cell)].seams[index];
}

// What a cell sees of the points around it.
PointsPtr CellRun::across(const Seam& seam, size_t index, int cell, bool turns) const {
    auto seen = std::make_shared<PcgPointSet>();
    for (const int other : m_grid.around(cell)) {
        if (turns && m_grid.colour(other) >= m_grid.colour(cell)) continue;
        if (const PointsPtr& theirs = seamOf(other, index))
            for (const PcgPoint& p : theirs->points)
                if (m_grid.distance(cell, p.position) <= seam.reach) seen->points.push_back(p);
    }
    return seen;
}

uint64_t CellRun::hashEdge(const Seam& seam, const PcgPointSet* points, int seenBy) const {
    PcgHash hash;
    if (points)
        for (const PcgPoint& p : points->points)
            if (m_grid.distance(seenBy, p.position) <= seam.reach)
                hashNumbers(
                    hash, {p.position.x, p.position.y, p.position.z, p.rotation.x, p.rotation.y, p.rotation.z,
                           p.rotation.w, p.scale.x, p.scale.y, p.scale.z, p.boundsMin.x, p.boundsMin.y, p.boundsMin.z,
                           p.boundsMax.x, p.boundsMax.y, p.boundsMax.z});
    return hash.value();
}

// The cells whose inputs, or the scene where they looked, aren't what they were.
void CellRun::findDirty() {
    std::vector<int> all(m_cells.size());
    for (size_t c = 0; c < all.size(); ++c) all[c] = int(c);
    forCells(all, [&](int c) {
        Cell& cell = m_cells[size_t(c)];
        cell.seams.assign(m_seams.size(), nullptr);
        for (size_t i = 0; i < m_seams.size(); ++i)
            if (const Seam& seam = m_seams[i]; m_plan[seam.step].deal)
                cell.seams[i] = edge(seam, c, *m_parts[seam.step][seam.pin][size_t(c)].points);
    });
    PcgVolumeCells* cells = m_options.cells;
    if (!cells || m_options.cellsHash.empty()) {
        m_dirty = std::move(all);
        return;
    }
    m_scene.emplace(m_context, m_program);
    const bool usable =
        cells->made == m_options.cellsHash && cells->nx == m_grid.nx && cells->nz == m_grid.nz &&
        cells->cells.size() == m_cells.size() && std::ranges::all_of(cells->cells, [&](const PcgCellRecord& each) {
            return !each.valid || (each.seams.size() == m_seams.size() && each.points.size() == m_plan.size());
        });
    if (usable) m_before = cells;
    forCells(all, [&](int c) {
        Cell& cell = m_cells[size_t(c)];
        PcgHash hash;
        for (size_t s = 0; s < m_plan.size(); ++s) {
            if (!m_plan[s].runs || !m_plan[s].perCell) continue;
            for (size_t i = 0; i < m_plan[s].from.size(); ++i) {
                const From& from = m_plan[s].from[i];
                if (from.step < 0) continue;
                const Plan& source = m_plan[size_t(from.step)];
                if (source.perCell) continue;
                const PcgValue value = source.deal ? m_parts[size_t(from.step)][from.pin][size_t(c)] : shareOf(s, i, c);
                hash.number(s).number(i).number(static_cast<uint32_t>(value.i));
                if (value.points) hashPoints(hash, *value.points);
                if (source.deal && from.seam >= 0)
                    hashPoints(hash, *across(m_seams[size_t(from.seam)], size_t(from.seam), c, false));
            }
        }
        cell.inputs = hash.value();
        const PcgCellRecord* before = m_before ? &m_before->cells[size_t(c)] : nullptr;
        cell.dirty = !before || !before->valid || before->inputs != cell.inputs ||
                     before->scene != m_scene->in(before->reads.rect);
    });
    for (const int c : all)
        if (m_cells[size_t(c)].dirty) m_dirty.push_back(c);
}

void CellRun::runCell(size_t s, int c) {
    Cell& cell = m_cells[size_t(c)];
    if (!cell.error.empty()) return;
    const PcgProgram::Step& step = m_program.steps[s];
    const Plan& plan = m_plan[s];
    std::vector<PcgValue> given(plan.from.size());
    for (size_t i = 0; i < given.size(); ++i) {
        const From& from = plan.from[i];
        if (from.step < 0) continue;
        const Plan& source = m_plan[size_t(from.step)];
        given[i] = source.perCell ? cell.values[size_t(from.step)][from.pin]
                   : source.deal  ? m_parts[size_t(from.step)][from.pin][size_t(c)]
                                  : shareOf(s, i, c);
        if (from.seam < 0) continue;
        auto both = std::make_shared<PcgPointSet>(*across(m_seams[size_t(from.seam)], size_t(from.seam), c, false));
        if (given[i].points)
            both->points.insert(both->points.end(), given[i].points->points.begin(), given[i].points->points.end());
        given[i] = pointsValue(std::move(both));
    }
    const PointsPtr neighbours =
        plan.apart >= 0 ? across(m_seams[size_t(plan.apart)], size_t(plan.apart), c, true) : nullptr;
    const PcgCell part{m_grid, c, plan.part, neighbours.get()};
    pcg::StepRun run = pcg::runStep(
        m_program, step, m_params, cell.context, cell.result, [&](size_t pin) { return &given[pin]; },
        plan.part || neighbours ? &part : nullptr, m_grid.reach());
    cell.ms = run.report.ms;
    cell.points[s] = static_cast<uint32_t>(run.report.points);
    if (!run.error.empty()) {
        cell.error = std::move(run.error);
        return;
    }
    for (const PcgValue& value : run.outputs) cell.alive += pcg::pointsIn(value);
    cell.peak = std::max(cell.peak, cell.alive);
    cell.values[s] = std::move(run.outputs);
    for (size_t i = 0; i < m_seams.size(); ++i)
        if (const Seam& seam = m_seams[i]; seam.step == s)
            if (const PointsPtr& made = cell.values[s][seam.pin].points) cell.seams[i] = edge(seam, c, *made);
}

bool CellRun::runTurn(size_t s, const std::vector<int>& cells) {
    if (cells.empty()) return true;
    forCells(cells, [&](int c) { runCell(s, c); });
    for (const int c : cells)
        if (const std::string& error = m_cells[size_t(c)].error; !error.empty()) return fail(s, error);
    return true;
}

bool CellRun::runCells() {
    for (const int c : m_dirty) {
        Cell& cell = m_cells[size_t(c)];
        cell.values.assign(m_plan.size(), {});
        cell.points.assign(m_plan.size(), 0);
        cell.result = {};
        cell.reads = {};
        cell.alive = 0;
        cell.context = m_context;
        cell.context.reads = &cell.reads;
        if (m_context.raycast)
            cell.context.raycast = [this, &cell](
                                       const glm::vec3& origin, const glm::vec3& direction, float distance,
                                       glm::vec3& point, glm::vec3& normal, Entity& hit) {
                const glm::vec3 end = origin + direction * distance;
                cell.reads.add(origin.x, origin.z);
                cell.reads.add(end.x, end.z);
                return m_context.raycast(origin, direction, distance, point, normal, hit);
            };
    }
    std::vector<int> turns[4];
    for (const int c : m_dirty) turns[m_grid.colour(c)].push_back(c);
    for (size_t s = 0; s < m_plan.size(); ++s) {
        const Plan& plan = m_plan[s];
        if (!plan.runs || !plan.perCell) continue;
        if (cancelled()) return false;
        if (plan.apart >= 0) {
            for (const std::vector<int>& turn : turns)
                if (!runTurn(s, turn)) return false;
        } else if (!runTurn(s, m_dirty)) {
            return false;
        }
        size_t alive = 0;
        if (m_options.keepOutputs) {
            // Put back together, as if it had run in one piece.
            std::vector<PcgValue>& outputs = m_reports[s].outputs;
            for (size_t o = 0; o < m_program.steps[s].outputs.size(); ++o) {
                PcgValue whole = m_cells[size_t(m_dirty.front())].values[s][o];
                if (whole.points) {
                    auto all = std::make_shared<PcgPointSet>();
                    for (const int c : m_dirty)
                        if (const PointsPtr& made = m_cells[size_t(c)].values[s][o].points) all->append(*made);
                    whole.points = std::move(all);
                }
                outputs.push_back(std::move(whole));
            }
        }
        for (const int c : m_dirty) {
            Cell& cell = m_cells[size_t(c)];
            alive += cell.alive;
            m_reports[s].ms += cell.ms;
            for (const auto& [step, pin] : plan.frees) {
                cell.alive -= pcg::pointsIn(cell.values[step][pin]);
                cell.values[step][pin] = {};
            }
        }
        m_result.peakPoints = std::max(m_result.peakPoints, alive);
    }
    return true;
}

// Cells that didn't run but see something new at the edge of one that did have to run too.
// True when there were any.
bool CellRun::spread() {
    if (!m_before || m_dirty.size() == m_cells.size()) return false;
    std::vector<int> more;
    for (const int c : m_dirty) {
        const PcgCellRecord& before = m_before->cells[size_t(c)];
        for (const int other : m_grid.around(c)) {
            if (m_cells[size_t(other)].dirty) continue;
            for (size_t i = 0; i < m_seams.size(); ++i) {
                const Seam& seam = m_seams[i];
                if (m_plan[seam.step].deal) continue;   // in the cells' inputs already
                if (seam.turns && m_grid.colour(c) >= m_grid.colour(other)) continue;
                const PointsPtr& now = m_cells[size_t(c)].seams[i];
                if (before.valid && hashEdge(seam, before.seams[i].get(), other) == hashEdge(seam, now.get(), other))
                    continue;
                more.push_back(other);
                break;
            }
        }
    }
    for (const int c : more) {
        if (m_cells[size_t(c)].dirty) continue;
        m_cells[size_t(c)].dirty = true;
        m_dirty.push_back(c);
    }
    std::ranges::sort(m_dirty);
    return !more.empty();
}

void CellRun::gather() {
    std::vector<std::pair<glm::vec3, std::shared_ptr<PcgPointSet>>> debug;
    for (size_t c = 0; c < m_cells.size(); ++c) {
        const Cell& cell = m_cells[c];
        const PcgCellRecord* before = cell.dirty ? nullptr : &m_before->cells[c];
        const auto& spawns = before ? before->spawns : cell.result.spawns;
        const auto& instances = before ? before->instances : cell.result.instances;
        m_result.spawns.insert(m_result.spawns.end(), spawns.begin(), spawns.end());
        m_result.instances.insert(m_result.instances.end(), instances.begin(), instances.end());
        m_result.flatten.insert(m_result.flatten.end(), cell.result.flatten.begin(), cell.result.flatten.end());
        for (size_t i = 0; i < cell.result.debug.size(); ++i) {   // one per node, as in one piece
            if (debug.size() <= i) debug.push_back({cell.result.debug[i].color, std::make_shared<PcgPointSet>()});
            debug[i].second->append(*cell.result.debug[i].points);
        }
        const std::vector<uint32_t>& points = before ? before->points : cell.points;
        for (size_t s = 0; s < m_plan.size(); ++s)
            if (m_plan[s].perCell && m_plan[s].runs) m_reports[s].points += points[s];
    }
    for (auto& [color, points] : debug) m_result.debug.push_back({color, std::move(points)});
    for (size_t s = 0; s < m_plan.size(); ++s)
        if (m_plan[s].runs) m_result.nodes.push_back(std::move(m_reports[s]));
    m_result.cells = m_cells.size();
    m_result.cellsRun = m_dirty.size();
}

void CellRun::keep() {
    if (!m_options.cells || m_options.cellsHash.empty()) return;
    PcgVolumeCells& cells = *m_options.cells;
    if (!m_before) cells.cells.assign(m_cells.size(), {});
    cells.made = m_options.cellsHash;
    cells.nx = m_grid.nx;
    cells.nz = m_grid.nz;
    for (const int c : m_dirty) {
        Cell& cell = m_cells[size_t(c)];
        PcgCellRecord& record = cells.cells[size_t(c)];
        record.valid = true;
        record.inputs = cell.inputs;
        record.reads = cell.reads;
        record.scene = m_scene->in(cell.reads.rect);
        record.spawns = std::move(cell.result.spawns);
        record.instances = std::move(cell.result.instances);
        record.points = std::move(cell.points);
        record.seams = std::move(cell.seams);
        for (size_t i = 0; i < m_seams.size(); ++i)   // made again every time
            if (m_plan[m_seams[i].step].deal) record.seams[i] = nullptr;
    }
}

bool CellRun::run() {
    if (!plan()) return false;
    if (!runOnce()) return true;
    findDirty();
    do {
        if (m_dirty.empty()) break;
        for (size_t s = 0; s < m_reports.size(); ++s)
            if (m_plan[s].perCell) m_reports[s].outputs.clear();
        if (!runCells()) return true;
    } while (spread());
    gather();
    keep();
    m_result.ok = true;
    return true;
}

}   // namespace

bool pcg::executeCells(
    const PcgProgram& program, const PcgContext& context, const PcgCellGrid& grid, const std::vector<PcgValue>& params,
    const PcgExecuteOptions& options, PcgResult& result) {
    return CellRun(program, context, grid, params, options, result).run();
}

// ---- The cache ----------------------------------------------------------------------------------

namespace {

constexpr std::string_view kCacheHeader = "swpcgcache 1\n";

// Written and read on the same machine more often than not, but in one byte order anyway.
class CacheWriter {
public:
    void number(uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) m_out.push_back(static_cast<char>(v >> (8 * i)));
    }
    void count(size_t v) { number(v, 4); }
    void real(float v) { number(std::bit_cast<uint32_t>(v), 4); }
    template <class V>
    void reals(const V& v) {
        for (int i = 0; i < V::length(); ++i) real(v[i]);
    }
    void text(const std::string& s) {
        count(s.size());
        m_out += s;
    }
    std::string& bytes() { return m_out; }

private:
    std::string m_out;
};

class CacheReader {
public:
    explicit CacheReader(std::string_view in) : m_in(in) {}
    bool ok() const { return m_ok; }
    void fail() { has(m_in.size() + 1); }
    bool done() const { return m_ok && m_in.empty(); }
    uint64_t number(int bytes) {
        if (!has(size_t(bytes))) return 0;
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint64_t(static_cast<unsigned char>(m_in[size_t(i)])) << (8 * i);
        m_in.remove_prefix(size_t(bytes));
        return v;
    }
    // How many of something follow, each at least this many bytes: never more than there's room for.
    size_t count(size_t each) {
        const size_t v = number(4);
        if (!has(v * each)) return 0;
        return v;
    }
    float real() { return std::bit_cast<float>(static_cast<uint32_t>(number(4))); }
    template <class V>
    void reals(V& v) {
        for (int i = 0; i < V::length(); ++i) v[i] = real();
    }
    std::string text() {
        const size_t size = count(1);
        std::string s(m_in.substr(0, size));
        m_in.remove_prefix(size);
        return s;
    }

private:
    bool has(size_t bytes) {
        if (m_ok && bytes <= m_in.size()) return true;
        m_ok = false;
        m_in = {};
        return false;
    }
    std::string_view m_in;
    bool m_ok = true;
};

void write(CacheWriter& out, const PcgCellRecord& cell) {
    out.number(cell.valid ? 1 : 0, 1);
    if (!cell.valid) return;
    out.number(cell.inputs, 8);
    out.number(cell.scene, 8);
    out.reals(cell.reads.rect);
    out.count(cell.spawns.size());
    for (const PcgSpawn& spawn : cell.spawns) {
        out.text(spawn.prefab);
        out.text(spawn.model);
        for (int column = 0; column < 4; ++column) out.reals(spawn.transform[column]);
        out.number(spawn.seed, 4);
    }
    out.count(cell.instances.size());
    for (const PcgInstances& each : cell.instances) {
        out.text(each.foliage);
        out.count(each.instances.size());
        for (const FoliageInstance& instance : each.instances) {
            out.number(instance.type, 2);
            out.reals(instance.position);
            out.real(instance.yaw);
            out.real(instance.scale);
        }
    }
    out.count(cell.points.size());
    for (const uint32_t points : cell.points) out.number(points, 4);
    out.count(cell.seams.size());
    for (const auto& seam : cell.seams) {
        out.count(seam ? seam->size() : 0);
        if (!seam) continue;
        for (const PcgPoint& p : seam->points) {
            out.reals(p.position);
            out.reals(p.rotation);
            out.reals(p.scale);
            out.reals(p.boundsMin);
            out.reals(p.boundsMax);
        }
    }
}

void read(CacheReader& in, PcgCellRecord& cell) {
    cell.valid = in.number(1) == 1;
    if (!cell.valid) return;
    cell.inputs = in.number(8);
    cell.scene = in.number(8);
    in.reals(cell.reads.rect);
    cell.spawns.resize(in.count(76));
    for (PcgSpawn& spawn : cell.spawns) {
        spawn.prefab = in.text();
        spawn.model = in.text();
        std::string why;
        for (const std::string& path : {spawn.prefab, spawn.model})
            if (!path.empty() && !checkRelativePath(path, why)) in.fail();
        for (int column = 0; column < 4; ++column) in.reals(spawn.transform[column]);
        spawn.seed = static_cast<uint32_t>(in.number(4));
    }
    cell.instances.resize(in.count(8));
    for (PcgInstances& each : cell.instances) {
        each.foliage = in.text();
        each.instances.resize(in.count(22));
        for (FoliageInstance& instance : each.instances) {
            instance.type = static_cast<uint16_t>(in.number(2));
            in.reals(instance.position);
            instance.yaw = in.real();
            instance.scale = in.real();
        }
    }
    cell.points.resize(in.count(4));
    for (uint32_t& points : cell.points) points = static_cast<uint32_t>(in.number(4));
    cell.seams.resize(in.count(4));
    for (auto& seam : cell.seams) {
        auto set = std::make_shared<PcgPointSet>();
        set->points.resize(in.count(64));
        for (PcgPoint& p : set->points) {
            in.reals(p.position);
            in.reals(p.rotation);
            in.reals(p.scale);
            in.reals(p.boundsMin);
            in.reals(p.boundsMax);
        }
        seam = std::move(set);
    }
}
}   // namespace

std::filesystem::path PcgCellCache::fileFor(const std::filesystem::path& scene) {
    return std::filesystem::path(scene).replace_extension(".pcgcache");
}

void PcgCellCache::prune(const World& world) {
    std::set<std::string> there;
    world.forEachEntity([&](Entity e) {
        const PersistentIdentity* id = world.has<PcgVolume>(e) ? world.get<PersistentIdentity>(e) : nullptr;
        if (id) there.insert(id->id);
    });
    std::erase_if(m_volumes, [&](const auto& each) { return !there.contains(each.first); });
}

bool PcgCellCache::load(const std::filesystem::path& file) {
    m_volumes.clear();
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return false;
    const std::string bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    std::string_view rest(bytes);
    if (!rest.starts_with(kCacheHeader) || rest.size() < kCacheHeader.size() + 8) return false;
    rest.remove_prefix(kCacheHeader.size());
    CacheReader check(rest.substr(rest.size() - 8));
    rest.remove_suffix(8);
    if (check.number(8) != PcgHash().bytes(rest.data(), rest.size()).value()) return false;
    CacheReader in(rest);
    std::map<std::string, PcgVolumeCells> volumes;
    for (size_t left = in.count(20); left > 0 && in.ok(); --left) {
        const std::string id = in.text();
        PcgVolumeCells& volume = volumes[id];
        volume.made = in.text();
        volume.nx = static_cast<int>(in.number(4));
        volume.nz = static_cast<int>(in.number(4));
        volume.cells.resize(in.count(1));
        for (PcgCellRecord& cell : volume.cells) read(in, cell);
    }
    if (!in.done()) return false;
    m_volumes = std::move(volumes);
    return true;
}

bool PcgCellCache::save(const std::filesystem::path& file, std::string& error) const {
    std::error_code ec;
    size_t kept = 0;
    for (const auto& [id, volume] : m_volumes) kept += volume.cells.empty() ? 0 : 1;
    if (kept == 0) {
        std::filesystem::remove(file, ec);
        return true;
    }
    CacheWriter out;
    out.count(kept);
    for (const auto& [id, volume] : m_volumes) {
        if (volume.cells.empty()) continue;
        out.text(id);
        out.text(volume.made);
        out.number(static_cast<uint32_t>(volume.nx), 4);
        out.number(static_cast<uint32_t>(volume.nz), 4);
        out.count(volume.cells.size());
        for (const PcgCellRecord& cell : volume.cells) write(out, cell);
    }
    const uint64_t sum = PcgHash().bytes(out.bytes().data(), out.bytes().size()).value();
    out.number(sum, 8);
    const std::filesystem::path temp = file.string() + ".tmp";
    {
        std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
        stream << kCacheHeader << out.bytes();
        if (!stream.flush()) {
            error = "can't write " + temp.string();
            return false;
        }
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) error = "can't write " + file.string() + ": " + ec.message();
    return !ec;
}

}   // namespace shockwave
