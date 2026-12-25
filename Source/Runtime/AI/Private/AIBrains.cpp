// Brains (AI2): running each agent's behaviour tree, or the registered brain it names, on the
// fixed tick after perception. See AIBrain.h, BehaviorTree.h and docs/AI.md.
#include <AI/AIWorld.h>

#include "AIState.h"

#include <Core/Log.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Navigation/Navigation.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace shockwave {

// ---- Registered brains ----------------------------------------------------------------------

namespace {

struct BrainEntry {
    AIBrainFactory factory = nullptr;
    uint64_t token = 0;
    uint64_t generation = 0;   // changes whenever the name is registered again
};

struct BrainRegistry {
    std::mutex mutex;
    std::map<std::string, BrainEntry, std::less<>> brains;
    std::set<AIWorld::State*> worlds;   // live AIWorlds: told when a brain's code goes
    uint64_t next = 1;
};

BrainRegistry& brainRegistry() {
    static BrainRegistry r;
    return r;
}

// Every live AIWorld drops its instances of `name` now, while their code is still loaded
// (registration replaces it, or its module is unloading).
void dropEverywhere(std::string_view name) {
    std::vector<AIWorld::State*> worlds;
    {
        BrainRegistry& r = brainRegistry();
        std::lock_guard lock(r.mutex);
        worlds.assign(r.worlds.begin(), r.worlds.end());
    }
    for (AIWorld::State* s : worlds)
        if (s->owner) s->dropCustomBrains(*s->owner, name);
}

}   // namespace

uint64_t registerAIBrain(std::string name, AIBrainFactory factory) {
    if (name.empty() || name == "tree" || !factory) return 0;
    dropEverywhere(name);
    BrainRegistry& r = brainRegistry();
    std::lock_guard lock(r.mutex);
    const uint64_t token = r.next++;
    r.brains[std::move(name)] = BrainEntry{factory, token, token};
    return token;
}

void unregisterAIBrain(std::string_view name, uint64_t token) {
    {
        BrainRegistry& r = brainRegistry();
        std::lock_guard lock(r.mutex);
        const auto it = r.brains.find(name);
        if (it == r.brains.end() || it->second.token != token) return;
        r.brains.erase(it);
    }
    dropEverywhere(name);
}

std::vector<std::string> aiBrainNames() {
    BrainRegistry& r = brainRegistry();
    std::lock_guard lock(r.mutex);
    std::vector<std::string> out;
    for (const auto& [name, entry] : r.brains) out.push_back(name);
    return out;
}

bool aiBrainRegistered(std::string_view name) {
    BrainRegistry& r = brainRegistry();
    std::lock_guard lock(r.mutex);
    return r.brains.find(name) != r.brains.end();
}

namespace ai {
void trackWorld(AIWorld::State* state, bool live) {
    BrainRegistry& r = brainRegistry();
    std::lock_guard lock(r.mutex);
    if (live)
        r.worlds.insert(state);
    else
        r.worlds.erase(state);
}
}   // namespace ai

// ---- Values in AIBrain.values ---------------------------------------------------------------

namespace {

std::string formatNumber(double v) {
    char buffer[32];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, v);
    return ec == std::errc() ? std::string(buffer, end) : "0";
}

// "name=value;..." with vec3 as "x y z". Entity values and unset ones aren't kept.
std::string writeValues(const AITree& tree, const std::vector<AIValue>& values) {
    std::string out;
    for (size_t i = 0; i < values.size() && i < tree.values.size(); ++i) {
        const AIValue& v = values[i];
        if (!v.set || v.type == AIValueType::Entity) continue;
        if (!out.empty()) out += ";";
        out += tree.values[i].name + "=";
        if (v.type == AIValueType::Vec3)
            out += formatNumber(v.vector.x) + " " + formatNumber(v.vector.y) + " " + formatNumber(v.vector.z);
        else
            out += formatNumber(v.number);
    }
    return out;
}

void readValues(const AITree& tree, const std::string& text, std::vector<AIValue>& values) {
    std::istringstream in(text);
    std::string entry;
    while (std::getline(in, entry, ';')) {
        const size_t eq = entry.find('=');
        if (eq == std::string::npos) continue;
        const std::string name = entry.substr(0, eq);
        for (size_t i = 0; i < tree.values.size(); ++i) {
            if (tree.values[i].name != name) continue;
            AIValue& v = values[i];
            std::istringstream number(entry.substr(eq + 1));
            if (v.type == AIValueType::Vec3) {
                glm::vec3 p;
                if (number >> p.x >> p.y >> p.z) {
                    v.vector = p;
                    v.set = true;
                }
            } else if (v.type != AIValueType::Entity) {
                double d = 0;
                if (number >> d) {
                    v.number = d;
                    v.set = true;
                }
            }
        }
    }
}

bool sameValues(const std::vector<AIValue>& a, const std::vector<AIValue>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].set != b[i].set || a[i].number != b[i].number || a[i].vector != b[i].vector ||
            a[i].entity != b[i].entity)
            return false;
    return true;
}

// A node's name in a Running path.
std::string pathName(const AITree& tree, size_t i) {
    const AINode& n = tree.nodes[i];
    const bool leaf = n.kind == AINodeKind::Action || n.kind == AINodeKind::Condition;
    if (i == 0 && (leaf || n.label.empty())) return "root";
    if (!n.label.empty()) return n.label;
    return aiNodeKindName(n.kind);
}

}   // namespace

// ---- Trees ----------------------------------------------------------------------------------

std::shared_ptr<const AITree> AIState::treeFor(const std::string& path, std::string& problem) {
    CachedTree& cached = trees[path];
    const uint64_t version = aiRegistryVersion();
    if (cached.registryVersion == 0) {
        auto tree = std::make_shared<AITree>();
        std::vector<Diagnostic> found;
        if (auto source = treeSources.find(path); source != treeSources.end()) {
            if (parseAITree(source->second, path, *tree, found)) resolveAITree(*tree, found);
        } else {
            std::string why;
            if (path.empty()) {
                Diagnostic d;
                d.code = "AITreeMissing";
                d.message = "AIBrain has no tree";
                found.push_back(d);
            } else if (contentRoot.empty()) {
                Diagnostic d;
                d.code = "AITreeMissing";
                d.file = path;
                d.message = "no content folder to read " + path + " from";
                found.push_back(d);
            } else {
                const std::filesystem::path file = contentRoot / path;
                std::error_code ec;
                cached.modified = std::filesystem::last_write_time(file, ec);
                loadAITree(file, path, *tree, found);
            }
        }
        cached.problems = found;
        cached.tree = hasErrors(found) ? nullptr : std::shared_ptr<const AITree>(std::move(tree));
        cached.registryVersion = version;
        for (const Diagnostic& d : found) SW_LOG(LogGame, Warning, "AI: {}", d.text());
    } else if (cached.registryVersion != version && cached.tree) {
        // Actions came or went (a game module reloaded): look the leaves up again.
        auto tree = std::make_shared<AITree>(*cached.tree);
        std::vector<Diagnostic> found;
        resolveAITree(*tree, found);
        cached.problems = found;
        cached.tree = hasErrors(found) ? nullptr : std::shared_ptr<const AITree>(std::move(tree));
        cached.registryVersion = version;
    } else if (cached.registryVersion != version) {
        cached.registryVersion = 0;   // it failed before; try it whole again
        return treeFor(path, problem);
    }
    problem = cached.tree || cached.problems.empty() ? "" : cached.problems.front().text();
    return cached.tree;
}

void AIState::restart(AIWorld& self, BrainRun& run, bool callAborts) {
    if (run.tree && callAborts) {
        for (size_t i = 0; i < run.tree->nodes.size() && i < run.last.size(); ++i) {
            const AINode& n = run.tree->nodes[i];
            if (n.kind != AINodeKind::Action || run.last[i] != uint8_t(AIStatus::Running) || !n.action) continue;
            AIActionCall call{world, run.entity, self, 0.0, n.args, run.actionState[i], true, run.values, n.store};
            n.action(call);
        }
    } else if (run.tree && navigation) {
        // The actions' code may be gone: stop the one thing they leave running.
        navigation->stop(run.entity);
    }
    run.tree.reset();
    run.status.clear();
    run.last.clear();
    run.runningPath.clear();
}

void AIState::stopCustom(AIWorld& self, BrainRun& run) {
    if (!run.custom) return;
    AIBrainContext context{world, run.entity, self, 0.0, stats.ticks};
    run.custom->stop(context);
    run.custom.reset();
    run.customName.clear();
}

void AIState::dropCustomBrains(AIWorld& self, std::string_view name) {
    for (auto& [index, run] : brains)
        if (run.custom && run.customName == name) stopCustom(self, run);
}

namespace {

// One tick of a behaviour tree: a loop over the flat node array with an explicit stack.
void runTree(AIState& s, AIWorld& self, AIState::BrainRun& r, double dt, uint64_t tick) {
    const AITree& t = *r.tree;
    const size_t count = t.nodes.size();
    constexpr uint8_t kNone = AIState::kNotReached;
    std::fill(r.status.begin(), r.status.end(), kNone);
    auto ticksFor = [&](double seconds) { return uint64_t(std::max(1.0, std::ceil(seconds / dt - 1e-6))); };
    auto childOrdinal = [&](int parent, int child) {
        int ordinal = 0;
        for (int c = parent + 1; c >= 0 && c != child; c = t.nodes[size_t(c)].next) ++ordinal;
        return ordinal;
    };

    struct Frame {
        int node;
        int child;
    };
    Frame stack[kAITreeMaxDepth + 1];
    int top = 0;
    stack[top++] = {0, -1};
    AIStatus ret = AIStatus::Failure;
    bool returned = false;
    auto finish = [&](int node, AIStatus status) {
        r.status[size_t(node)] = uint8_t(status);
        ret = status;
        returned = true;
        --top;
    };
    auto push = [&](Frame& f, int child) {
        f.child = child;
        stack[top++] = {child, -1};
        returned = false;
    };
    while (top > 0) {
        Frame& f = stack[top - 1];
        const AINode& node = t.nodes[size_t(f.node)];
        const bool was = r.last[size_t(f.node)] == uint8_t(AIStatus::Running);
        uint64_t& word = r.word[size_t(f.node)];
        switch (node.kind) {
        case AINodeKind::Condition:
        case AINodeKind::Action: {
            if (!was) r.actionState[size_t(f.node)] = 0;
            AIActionCall call{s.world, r.entity, self,      dt, node.args, r.actionState[size_t(f.node)],
                              false,   r.values, node.store};
            AIStatus status = AIStatus::Failure;
            if (node.kind == AINodeKind::Condition) {
                bool ok = node.condition && node.condition(call);
                if (node.negate) ok = !ok;
                status = ok ? AIStatus::Success : AIStatus::Failure;
            } else if (node.action) {
                status = node.action(call);
            }
            finish(f.node, status);
            break;
        }
        case AINodeKind::Selector:
            if (!returned) {
                push(f, f.node + 1);
            } else if (ret != AIStatus::Failure) {
                finish(f.node, ret);
            } else if (const int next = t.nodes[size_t(f.child)].next; next >= 0) {
                push(f, next);
            } else {
                finish(f.node, AIStatus::Failure);
            }
            break;
        case AINodeKind::Sequence:
            if (!returned) {
                // A Running sequence resumes at its Running child.
                push(f, was && word > uint64_t(f.node) ? int(word) : f.node + 1);
            } else if (ret == AIStatus::Success) {
                if (const int next = t.nodes[size_t(f.child)].next; next >= 0)
                    push(f, next);
                else
                    finish(f.node, AIStatus::Success);
            } else {
                if (ret == AIStatus::Running) word = uint64_t(f.child);
                finish(f.node, ret);
            }
            break;
        case AINodeKind::Parallel: {
            // word: the children that have succeeded since the parallel started.
            const uint64_t all = node.children >= 64 ? ~uint64_t(0) : (uint64_t(1) << node.children) - 1;
            int c;
            if (!returned) {
                if (!was) word = 0;
                c = f.node + 1;
            } else {
                if (ret == AIStatus::Failure) {
                    finish(f.node, AIStatus::Failure);
                    break;
                }
                if (ret == AIStatus::Success) word |= uint64_t(1) << childOrdinal(f.node, f.child);
                c = t.nodes[size_t(f.child)].next;
            }
            while (c >= 0 && (word >> childOrdinal(f.node, c) & 1)) c = t.nodes[size_t(c)].next;
            if (c >= 0)
                push(f, c);
            else
                finish(f.node, word == all ? AIStatus::Success : AIStatus::Running);
            break;
        }
        case AINodeKind::Invert:
            if (!returned)
                push(f, f.node + 1);
            else
                finish(
                    f.node, ret == AIStatus::Success   ? AIStatus::Failure
                            : ret == AIStatus::Failure ? AIStatus::Success
                                                       : AIStatus::Running);
            break;
        case AINodeKind::Cooldown:
            // word: the tick the child may run again.
            if (!returned) {
                if (tick < word)
                    finish(f.node, AIStatus::Failure);
                else
                    push(f, f.node + 1);
            } else {
                if (ret != AIStatus::Running) word = tick + ticksFor(node.param);
                finish(f.node, ret);
            }
            break;
        case AINodeKind::Repeat:
            // word: how many times the child has succeeded.
            if (!returned) {
                if (!was) word = 0;
                push(f, f.node + 1);
            } else if (ret == AIStatus::Success) {
                ++word;
                finish(f.node, node.param > 0 && double(word) >= node.param ? AIStatus::Success : AIStatus::Running);
            } else {
                finish(f.node, ret);
            }
            break;
        case AINodeKind::Timeout:
            // word: the tick it started.
            if (!returned) {
                if (!was) word = tick;
                if (tick - word >= ticksFor(node.param))
                    finish(f.node, AIStatus::Failure);
                else
                    push(f, f.node + 1);
            } else {
                finish(f.node, ret);
            }
            break;
        }
    }

    // Cut-off branches: a node still Running under a parent that isn't, or one that was
    // Running last tick and wasn't reached, is aborted. Actions get exactly one abort call.
    for (size_t i = 0; i < count; ++i) {
        const AINode& n = t.nodes[i];
        const bool running = r.status[i] == uint8_t(AIStatus::Running);
        bool abort = false;
        if (running && n.parent >= 0 && r.status[size_t(n.parent)] != uint8_t(AIStatus::Running)) {
            r.status[i] = kNone;
            abort = true;
        } else if (r.status[i] == kNone && r.last[i] == uint8_t(AIStatus::Running)) {
            abort = true;
        }
        if (abort && n.kind == AINodeKind::Action && n.action) {
            AIActionCall call{s.world, r.entity, self, dt, n.args, r.actionState[i], true, r.values, n.store};
            n.action(call);
        }
    }
    r.last = r.status;

    // The Running path, root first.
    r.runningPath.clear();
    if (r.status[0] == uint8_t(AIStatus::Running)) {
        int at = 0;
        while (at >= 0) {
            if (!r.runningPath.empty()) r.runningPath += " > ";
            r.runningPath += pathName(t, size_t(at));
            int next = -1;
            for (int c = t.nodes[size_t(at)].children ? at + 1 : -1; c >= 0; c = t.nodes[size_t(c)].next)
                if (r.status[size_t(c)] == uint8_t(AIStatus::Running)) {
                    next = c;
                    break;
                }
            at = next;
        }
    }
}

}   // namespace

AIState::BrainRun& AIState::prepareBrain(AIWorld& self, Entity e, const AIBrain& brain) {
    BrainRun& run = brains[e.index];
    if (run.entity != e) {
        stopCustom(self, run);
        run = BrainRun{};
        run.entity = e;
    }
    if (!brain.enabled) {
        stopCustom(self, run);
        if (run.tree) restart(self, run, true);
        run.valuesRead = false;   // back on, it carries on from AIBrain.values
        run.problem = "AIBrain is off";
        return run;
    }
    const bool useTree = brain.brain.empty() || brain.brain == "tree";
    if (!useTree) {
        // A registered brain (AIBrain.h).
        if (run.tree) restart(self, run, true);
        AIBrainFactory factory = nullptr;
        uint64_t generation = 0;
        {
            BrainRegistry& r = brainRegistry();
            std::lock_guard lock(r.mutex);
            if (const auto it = r.brains.find(brain.brain); it != r.brains.end()) {
                factory = it->second.factory;
                generation = it->second.generation;
            }
        }
        if (run.custom && (run.customName != brain.brain || run.customGeneration != generation)) stopCustom(self, run);
        if (!factory) {
            run.problem = "no brain named '" + brain.brain + "' is registered";
            return run;
        }
        if (!run.custom) {
            run.custom = factory(world, e);
            run.customName = brain.brain;
            run.customGeneration = generation;
            if (!run.custom) {
                run.problem = "brain '" + brain.brain + "' made nothing for this agent";
                return run;
            }
        }
        run.problem.clear();
        return run;
    }
    stopCustom(self, run);
    std::string problem;
    std::shared_ptr<const AITree> tree = treeFor(brain.tree, problem);
    if (tree != run.tree || run.treePath != brain.tree) {
        // A new tree (or a new version of it): start from the root, keeping the values
        // of the same name and type.
        const std::shared_ptr<const AITree> old = run.tree;
        std::vector<AIValue> previous = run.values;
        if (run.tree) restart(self, run, old && old->registryVersion == aiRegistryVersion());
        run.treePath = brain.tree;
        run.tree = tree;
        if (tree) {
            run.values.clear();
            for (const AIValueDecl& v : tree->values) run.values.push_back(v.initial);
            if (old)
                for (size_t i = 0; i < tree->values.size(); ++i)
                    for (size_t j = 0; j < old->values.size() && j < previous.size(); ++j)
                        if (old->values[j].name == tree->values[i].name &&
                            old->values[j].initial.type == tree->values[i].initial.type)
                            run.values[i] = previous[j];
            if (!run.valuesRead) readValues(*tree, brain.values, run.values);
            run.valuesRead = true;
            run.savedValues = run.values;
            const size_t n = tree->nodes.size();
            run.status.assign(n, kNotReached);
            run.last.assign(n, kNotReached);
            run.actionState.assign(n, 0);
            run.word.assign(n, 0);
        }
    }
    run.problem = problem;
    return run;
}

void AIState::storeValues(BrainRun& run) {
    if (!run.tree || sameValues(run.values, run.savedValues)) return;
    run.savedValues = run.values;
    if (AIBrain* stored = world.get<AIBrain>(run.entity)) stored->values = writeValues(*run.tree, run.values);
}

void AIState::tickBrains(AIWorld& self, double dt) {
    // Trees whose files changed are read again; their agents restart from the root.
    pollTimer += dt;
    if (pollTimer >= 0.5) {
        pollTimer = 0;
        for (auto it = trees.begin(); it != trees.end();) {
            std::error_code ec;
            const bool fromFile = !contentRoot.empty() && !treeSources.count(it->first) && !it->first.empty();
            if (!fromFile || std::filesystem::last_write_time(contentRoot / it->first, ec) == it->second.modified ||
                ec) {
                ++it;
                continue;
            }
            SW_LOG(LogGame, Info, "AI: reloading {}", it->first);
            for (auto& [index, run] : brains)
                if (run.treePath == it->first && run.tree) restart(self, run, true);
            it = trees.erase(it);
        }
    }

    std::vector<Entity> agents;
    world.each<const AIBrain>([&](Entity e, const AIBrain&) { agents.push_back(e); });
    std::sort(agents.begin(), agents.end(), [](Entity a, Entity b) { return a.index < b.index; });
    // Runs whose agent is gone, or lost its brain, stop.
    for (auto it = brains.begin(); it != brains.end();) {
        BrainRun& run = it->second;
        if (world.alive(run.entity) && world.has<AIBrain>(run.entity)) {
            ++it;
            continue;
        }
        stopCustom(self, run);
        if (run.tree) restart(self, run, true);
        it = brains.erase(it);
    }
    for (Entity e : agents) {
        const AIBrain brain = *world.get<AIBrain>(e);   // a copy: brains may add components
        BrainRun& run = prepareBrain(self, e, brain);
        if (run.custom) {
            AIBrainContext context{world, e, self, dt, stats.ticks};
            run.custom->tick(context);
            run.runningPath = run.custom->describe();
        } else if (run.tree) {
            runTree(*this, self, run, dt, stats.ticks);
            storeValues(run);
        }
    }
}

// ---- AIWorld's brain API ------------------------------------------------------------------------

void AIWorld::setContentRoot(std::filesystem::path root) { m->contentRoot = std::move(root); }

void AIWorld::addTreeSource(std::string path, std::string text) {
    m->treeSources[path] = std::move(text);
    m->trees.erase(path);
}

void AIWorld::reloadTrees() {
    for (auto& [index, run] : m->brains)
        if (run.tree) m->restart(*this, run, run.tree->registryVersion == aiRegistryVersion());
    m->trees.clear();
}

std::vector<Diagnostic> AIWorld::treeProblems() const {
    std::vector<Diagnostic> out;
    for (const auto& [path, cached] : m->trees) out.insert(out.end(), cached.problems.begin(), cached.problems.end());
    return out;
}

bool AIWorld::brainView(Entity agent, BrainView& out) const {
    const auto it = m->brains.find(agent.index);
    if (it == m->brains.end() || it->second.entity != agent) return false;
    const AIState::BrainRun& run = it->second;
    out = BrainView{};
    out.tree = run.tree;
    out.status = run.last;
    out.values = run.values;
    out.brain = run.custom ? run.customName : "tree";
    if (const AIBrain* b = m->world.get<AIBrain>(agent); b && !b->brain.empty()) out.brain = b->brain;
    out.running = run.runningPath;
    out.problem = run.problem;
    return true;
}

namespace {

// The value of that name in a tree, or -1.
int valueIndex(const AITree& tree, std::string_view name) {
    for (size_t i = 0; i < tree.values.size(); ++i)
        if (tree.values[i].name == name) return int(i);
    return -1;
}

bool isNumber(AIValueType type) { return type == AIValueType::Int || type == AIValueType::Float; }

// The values a brain that is off would start with.
std::vector<AIValue> storedValues(const AITree& tree, const std::string& text) {
    std::vector<AIValue> values;
    for (const AIValueDecl& v : tree.values) values.push_back(v.initial);
    readValues(tree, text, values);
    return values;
}

bool usesTree(const AIBrain& brain) { return brain.brain.empty() || brain.brain == "tree"; }

}   // namespace

bool AIWorld::brainValue(Entity agent, std::string_view name, AIValue& out) const {
    const AIBrain* brain = m->world.alive(agent) ? m->world.get<AIBrain>(agent) : nullptr;
    if (!brain) return false;
    const auto it = m->brains.find(agent.index);
    const AIState::BrainRun* run = it != m->brains.end() && it->second.entity == agent ? &it->second : nullptr;
    if (!usesTree(*brain))
        return run && run->custom && run->customName == brain->brain && run->custom->value(name, out);
    if (run && run->tree && run->treePath == brain->tree) {
        const int i = valueIndex(*run->tree, name);
        if (i >= 0) out = run->values[size_t(i)];
        return i >= 0;
    }
    // Not ticked yet, or off: what it will start with.
    std::string problem;
    const auto tree = m->treeFor(brain->tree, problem);
    const int i = tree ? valueIndex(*tree, name) : -1;
    if (i >= 0) out = storedValues(*tree, brain->values)[size_t(i)];
    return i >= 0;
}

bool AIWorld::setBrainValue(Entity agent, std::string_view name, const AIValue& value) {
    AIBrain* component = m->world.alive(agent) ? m->world.get<AIBrain>(agent) : nullptr;
    if (!component) return false;
    const AIBrain brain = *component;   // a copy: a registered brain's factory may add components
    auto assign = [&](const AITree& tree, std::vector<AIValue>& values) {
        const int i = valueIndex(tree, name);
        if (i < 0) return false;
        AIValue& v = values[size_t(i)];
        if (v.type != value.type && !(isNumber(v.type) && isNumber(value.type))) return false;
        if (!std::isfinite(value.number) || !std::isfinite(value.vector.x + value.vector.y + value.vector.z))
            return false;
        const AIValueType type = v.type;
        v = value;
        v.type = type;
        if (type == AIValueType::Int) v.number = std::round(v.number);
        return true;
    };
    if (!brain.enabled) {
        if (!usesTree(brain) || value.type == AIValueType::Entity) return false;
        std::string problem;
        const auto tree = m->treeFor(brain.tree, problem);
        if (!tree) return false;
        std::vector<AIValue> values = storedValues(*tree, brain.values);
        if (!assign(*tree, values)) return false;
        component->values = writeValues(*tree, values);
        m->prepareBrain(*this, agent, brain);   // stops what still runs, and will read them when it's on
        return true;
    }
    AIState::BrainRun& run = m->prepareBrain(*this, agent, brain);
    if (run.custom) return run.custom->setValue(name, value);
    if (!run.tree || !assign(*run.tree, run.values)) return false;
    m->storeValues(run);
    return true;
}

void AIWorld::emit(Entity agent, std::string name) {
    glm::vec3 at(0.0f);
    if (m->world.has<Transform>(agent)) at = glm::vec3(worldMatrix(m->world, agent)[3]);
    m->events.push_back({agent, AIEventKind::Custom, kNullEntity, at, std::move(name)});
}

NavigationWorld* AIWorld::navigation() const { return m->navigation; }
uint64_t AIWorld::tick() const { return m->stats.ticks; }

}   // namespace shockwave
