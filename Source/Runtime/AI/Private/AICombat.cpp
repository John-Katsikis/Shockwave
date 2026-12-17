// Shooter combat (AI4): difficulty files, the aim model, attack tokens and squad roles. See
// AICombat.h and docs/AI.md#combat.
#include <AI/AICombat.h>

#include "AIState.h"

#include <AI/AIComponents.h>
#include <AI/AIWorld.h>
#include <AI/BehaviorTree.h>

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>

namespace shockwave {

namespace {

constexpr float kDrawSeconds = 0.25f;   // a new aim error this often, blended from the last
constexpr float kMovingSpeed = 2.0f;   // m/s: faster targets get AIAim.movingPenalty
constexpr float kSettled = 0.6f;   // the spread after settleTime of unbroken sight
constexpr double kTokenCoolOff = 0.5;   // seconds before a returned token can be taken again
constexpr float kChestFraction = 0.75f;   // of AIPerceivable.height
constexpr float kChestDefault = 1.3f;

glm::vec3 positionOf(const World& world, Entity e) { return glm::vec3(worldMatrix(world, e)[3]); }

float wrap(float a) {
    while (a > glm::pi<float>()) a -= glm::two_pi<float>();
    while (a < -glm::pi<float>()) a += glm::two_pi<float>();
    return a;
}

// Yaw around +Y measured from -Z (as the tree's face actions turn), and pitch up.
void yawPitch(const glm::vec3& d, float& yaw, float& pitch) {
    yaw = std::atan2(-d.x, -d.z);
    pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
}

float turn(float from, float to, float step) {
    const float diff = wrap(to - from);
    return std::abs(diff) <= step ? to : from + std::copysign(step, diff);
}

}   // namespace

// ---- Config/AI.swai ----

std::filesystem::path aiDifficultyPath(const std::filesystem::path& projectRoot) {
    return projectRoot / "Config" / "AI.swai";
}

bool parseAIDifficulties(
    std::string_view text, const std::string& file, std::vector<AIDifficulty>& out, std::vector<Diagnostic>& problems) {
    const size_t before = problems.size();
    auto problem = [&](int line, std::string code, std::string message) {
        Diagnostic d;
        d.code = std::move(code);
        d.file = file;
        d.line = line;
        d.message = std::move(message);
        problems.push_back(std::move(d));
    };
    std::istringstream in{std::string(text)};
    std::string line;
    int number = 0;
    bool header = false;
    std::vector<AIDifficulty> read;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream row(line);
        std::string word;
        if (!(row >> word) || word[0] == '#') continue;
        if (!header) {
            int version = 0;
            if (word != "swai" || !(row >> version) || version != 1) {
                problem(number, "AIDifficultyHeader", "the file must start with 'swai 1'");
                return false;
            }
            header = true;
            continue;
        }
        if (word != "difficulty") {
            problem(number, "AIDifficultySyntax", "unknown line '" + word + "' (only difficulty lines)");
            continue;
        }
        AIDifficulty d;
        if (!(row >> d.name)) {
            problem(number, "AIDifficultySyntax", "difficulty needs a name");
            continue;
        }
        std::set<std::string> seen;
        bool ok = true;
        std::string key;
        while (row >> key) {
            if (key != "reaction" && key != "spread" && key != "tokens" && key != "notice") {
                problem(number, "AIDifficultySyntax", "unknown key '" + key + "' (reaction, spread, tokens, notice)");
                ok = false;
                break;
            }
            if (!seen.insert(key).second) {
                problem(number, "AIDifficultySyntax", key + " given twice");
                ok = false;
                break;
            }
            double v = 0;
            if (!(row >> v)) {
                problem(number, "AIDifficultySyntax", key + " needs a number");
                ok = false;
                break;
            }
            if (key == "reaction") {
                if (!(v >= 0 && v <= 10)) {
                    problem(number, "AIDifficultyRange", "reaction must be 0 to 10 seconds");
                    ok = false;
                }
                d.reaction = float(v);
            } else if (key == "tokens") {
                if (v < 0 || v > 64 || v != std::floor(v)) {
                    problem(number, "AIDifficultyRange", "tokens must be a whole number from 0 to 64");
                    ok = false;
                }
                d.tokens = int(v);
            } else {
                if (!(v > 0 && v <= 10)) {
                    problem(number, "AIDifficultyRange", key + " must be more than 0 and at most 10");
                    ok = false;
                }
                (key == "spread" ? d.spread : d.notice) = float(v);
            }
        }
        if (ok && seen.size() != 4) {
            problem(
                number, "AIDifficultySyntax", "difficulty " + d.name + " needs reaction, spread, tokens and notice");
            ok = false;
        }
        if (std::any_of(read.begin(), read.end(), [&](const AIDifficulty& r) { return r.name == d.name; })) {
            problem(number, "AIDifficultyDuplicate", "difficulty " + d.name + " is defined twice");
            ok = false;
        }
        if (ok) read.push_back(d);
    }
    if (!header) problem(0, "AIDifficultyHeader", "empty file: it must start with 'swai 1'");
    if (problems.size() != before) return false;
    out = std::move(read);
    return true;
}

bool loadAIDifficulties(
    const std::filesystem::path& projectRoot, std::vector<AIDifficulty>& out, std::vector<Diagnostic>& problems) {
    out.clear();
    const std::filesystem::path file = aiDifficultyPath(projectRoot);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return true;
    std::ifstream in(file, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return parseAIDifficulties(text.str(), "Config/AI.swai", out, problems);
}

std::string aiSchemaText() {
    std::string s = R"(# AI file reference

Generated by `player --ai-schema docs/AISchema.md`. See [AI](AI.md) for how agents use these.

## Config/AI.swai: difficulty

Optional. Strict text: the first line is `swai 1`, then one line per difficulty. `#` starts
a comment line.

```text
swai 1
difficulty easy   reaction 0.7  spread 1.6 tokens 1 notice 1.4
difficulty normal reaction 0.35 spread 1.0 tokens 2 notice 1.0
difficulty hard   reaction 0.2  spread 0.7 tokens 3 notice 0.7
```

| Key | Range | Meaning |
|---|---|---|
| `reaction` | 0 to 10 | Seconds of sight before the first shot, in place of `AIAim.reaction_time`. |
| `spread` | more than 0, up to 10 | Multiplies `AIAim.spread_near` and `spread_far`. |
| `tokens` | 0 to 64, whole | Agents that may shoot at one target at once, in place of `ai_attack_tokens`. |
| `notice` | more than 0, up to 10 | Multiplies `AISenses.notice_time`. |

Every line needs all four keys, once each. The game picks one with
`game.ai().setDifficulty("hard")`; it applies from the next tick. With no file, or no
difficulty picked, every multiplier is 1 and `ai_attack_tokens` holds.

| Code | Problem |
|---|---|
| `AIDifficultyHeader` | The file doesn't start with `swai 1`. |
| `AIDifficultySyntax` | An unknown line or key, a key given twice or missing, or a value that isn't a number. |
| `AIDifficultyRange` | A value outside its range. |
| `AIDifficultyDuplicate` | Two difficulties with the same name. |

## Behaviour tree leaves

The conditions and actions registered now, with their arguments. A game's own appear
here when its module is loaded.

| Leaf | Kind | Arguments |
|---|---|---|
)";
    std::vector<AILeafInfo> leaves = aiLeaves();
    std::sort(leaves.begin(), leaves.end(), [](const AILeafInfo& a, const AILeafInfo& b) {
        return a.condition != b.condition ? a.condition : a.name < b.name;
    });
    for (const AILeafInfo& leaf : leaves) {
        std::string args;
        for (AIArgumentKind k : leaf.args)
            args += std::string(args.empty() ? "" : " ") + "<" + aiArgumentKindName(k) + ">";
        s += "| `" + leaf.name + "` | " + (leaf.condition ? "condition" : "action") + (leaf.builtin ? "" : " (game)") +
             " | " + (args.empty() ? "none" : args) + " |\n";
    }
    return s;
}

// ---- Difficulty in AIWorld ----

void AIState::applyDifficulty(const std::string& name) {
    current = AIDifficulty{"", -1, 1, -1, 1};
    for (const AIDifficulty& d : settings.difficulties)
        if (d.name == name) current = d;
}

int AIState::tokensPerTarget() const { return current.tokens >= 0 ? current.tokens : settings.attackTokens; }

bool AIWorld::setDifficulty(std::string_view name) {
    const bool known = name.empty() || std::any_of(
                                           m->settings.difficulties.begin(), m->settings.difficulties.end(),
                                           [&](const AIDifficulty& d) { return d.name == name; });
    if (!known) return false;
    m->settings.difficulty = std::string(name);
    m->pendingDifficulty = std::string(name);
    m->difficultyPending = true;
    return true;
}

const std::string& AIWorld::difficulty() const { return m->settings.difficulty; }
const AIDifficulty& AIWorld::difficultyValues() const { return m->current; }

// ---- Attack tokens ----

bool AIWorld::requestAttackToken(Entity agent, Entity target) {
    if (!m->world.alive(agent) || !m->world.alive(target)) return false;
    int taken = 0;
    for (const AIState::Token& t : m->tokens) {
        if (t.agent == agent && t.coolUntil < 0) {
            if (t.target == target) return true;
        }
        if (t.target == target) ++taken;
    }
    // An agent holds one token at a time: a new target gives the old one back.
    releaseAttackToken(agent);
    if (taken >= m->tokensPerTarget()) return false;
    m->tokens.push_back({agent, target, -1});
    return true;
}

void AIWorld::releaseAttackToken(Entity agent) {
    for (AIState::Token& t : m->tokens)
        if (t.agent == agent && t.coolUntil < 0) t.coolUntil = m->time + kTokenCoolOff;
}

bool AIWorld::holdsAttackToken(Entity agent) const {
    return std::any_of(m->tokens.begin(), m->tokens.end(), [&](const AIState::Token& t) {
        return t.agent == agent && t.coolUntil < 0;
    });
}

int AIWorld::attackTokensTaken(Entity target) const {
    return int(
        std::count_if(m->tokens.begin(), m->tokens.end(), [&](const AIState::Token& t) { return t.target == target; }));
}

float AIWorld::aimSeenSeconds(Entity agent) const {
    const auto it = m->aims.find(agent.index);
    return it != m->aims.end() && it->second.entity == agent ? it->second.seen : 0.0f;
}

float AIWorld::aimSpread(Entity agent) const {
    const auto it = m->aims.find(agent.index);
    return it != m->aims.end() && it->second.entity == agent ? it->second.spread : 0.0f;
}

std::string_view AIWorld::role(Entity agent) const {
    if (const AISquad* sq = m->world.get<AISquad>(agent)) {
        const auto it = m->squads.find(sq->id);
        if (it != m->squads.end()) {
            const auto r = it->second.roles.find(agent.index);
            if (r != it->second.roles.end()) return r->second;
        }
    }
    return {};
}

// ---- Each tick: tokens, squads, aim ----

void AIState::tickCombat(double step) {
    time += step;
    const float dtf = float(step);

    // Tokens: cooled off, or their agent or target gone.
    std::erase_if(tokens, [&](const Token& t) {
        return (t.coolUntil >= 0 && time >= t.coolUntil - 1e-9) || !world.alive(t.agent) || !world.alive(t.target);
    });

    // Squads: roles when a squad is alerted, dealt again when its members change.
    std::map<std::string, std::vector<Entity>> members;
    world.each<const AISquad, const AIMemory>([&](Entity e, const AISquad& sq, const AIMemory&) {
        if (!sq.id.empty()) members[sq.id].push_back(e);
    });
    for (auto it = squads.begin(); it != squads.end();)
        it = members.count(it->first) ? std::next(it) : squads.erase(it);
    for (auto& [id, list] : members) {
        std::sort(list.begin(), list.end(), [](Entity a, Entity b) { return a.index < b.index; });
        Squad& squad = squads[id];
        const AIMemory* alerted = nullptr;
        for (Entity e : list)
            if (const AIMemory* mem = world.get<AIMemory>(e); mem && mem->state == AIAwareness::Alerted) {
                alerted = mem;
                break;
            }
        if (!alerted) {
            squad = Squad{};
            continue;
        }
        if (squad.dealt && squad.members == list) continue;
        squad.members = list;
        squad.roles.clear();
        squad.dealt = true;
        std::vector<std::pair<float, Entity>> order;
        for (Entity e : list)
            order.push_back(
                {world.has<Transform>(e) ? glm::length(positionOf(world, e) - alerted->lastKnown) : 1e9f, e});
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
            return a.first != b.first ? a.first < b.first : a.second.index < b.second.index;
        });
        size_t assault = 0;
        for (size_t i = 0; i < order.size(); ++i)
            if (std::any_of(tokens.begin(), tokens.end(), [&](const Token& t) {
                    return t.agent == order[i].second && t.coolUntil < 0;
                })) {
                assault = i;
                break;
            }
        bool flank = false;
        for (size_t i = 0; i < order.size(); ++i) {
            std::string role = "cover";
            if (i == assault)
                role = "assault";
            else if (!flank) {
                role = "flank";
                flank = true;
            }
            squad.roles[order[i].second.index] = role;
        }
    }

    // Aim.
    const int drawTicks = std::max(1, int(std::lround(kDrawSeconds / std::max(step, 1e-6))));
    world.each<AIAim, const Transform>([&](Entity e, AIAim& aim, const Transform&) {
        Aim& st = aims[e.index];
        if (st.entity != e) st = Aim{e};
        const AISenses* senses = world.get<AISenses>(e);
        const AIMemory* memory = world.get<AIMemory>(e);
        const glm::vec3 eye = positionOf(world, e) + glm::vec3(0, senses ? senses->eyeHeight : 1.6f, 0);
        Agent& agent = agentFor(e);
        bool hasTarget = false;
        float desiredYaw = st.baseYaw, desiredPitch = st.basePitch, distance = 5.0f, speed = 0.0f;
        if (memory && memory->target.valid() && world.alive(memory->target) && world.has<Transform>(memory->target)) {
            hasTarget = true;
            const glm::vec3 feet = positionOf(world, memory->target);
            const AIPerceivable* p = world.get<AIPerceivable>(memory->target);
            const glm::vec3 chest = feet + glm::vec3(0, p ? p->height * kChestFraction : kChestDefault, 0);
            if (st.target == memory->target && st.hasLast) speed = glm::length(feet - st.lastTarget) / float(step);
            st.lastTarget = feet;
            st.hasLast = true;
            if (st.target != memory->target) st.seen = 0;
            st.target = memory->target;
            st.seen = memory->visible ? st.seen + dtf : 0.0f;
            distance = glm::length(chest - eye);
            yawPitch(chest - eye, desiredYaw, desiredPitch);
        } else {
            st.target = kNullEntity;
            st.seen = 0;
            st.hasLast = false;
            // A bot with nothing to aim at looks where it walks (AI5), level.
            if (const auto b = bots.find(e.index); b != bots.end() && b->second.entity == e && b->second.hasHeading) {
                desiredYaw = b->second.headingYaw;
                desiredPitch = 0;
            }
        }
        if (!st.started) {
            // The first tick: aim where the agent faces.
            const glm::vec3 f = world.get<Transform>(e)->rotation * glm::vec3(0, 0, -1);
            yawPitch(f, st.baseYaw, st.basePitch);
        }
        const float turnStep = glm::radians(aim.turnSpeed) * dtf;
        st.baseYaw = turn(st.baseYaw, desiredYaw, turnStep);
        st.basePitch = turn(st.basePitch, desiredPitch, turnStep);

        // The spread: near to far, the difficulty, a moving target, then settling in.
        const float t = std::clamp((distance - 5.0f) / 35.0f, 0.0f, 1.0f);
        float spread = (aim.spreadNear + (aim.spreadFar - aim.spreadNear) * t) * current.spread;
        if (hasTarget && speed > kMovingSpeed) spread *= aim.movingPenalty;
        const float settle = aim.settleTime > 0 ? std::min(1.0f, st.seen / aim.settleTime) : 1.0f;
        spread *= 1.0f - (1.0f - kSettled) * settle;
        st.spread = spread;

        // The error: a point in the unit disc every 0.25 s, blended from the last one.
        auto draw = [&] {
            const float r = std::sqrt(float(agent.next()) / 65536.0f);
            const float a = glm::two_pi<float>() * float(agent.next()) / 65536.0f;
            return glm::vec2(r * std::cos(a), r * std::sin(a));
        };
        if (!st.started) {
            st.to = draw();
            st.window = 0;
            st.started = true;
        } else if (++st.window >= drawTicks) {
            st.window = 0;
        }
        if (st.window == 0) {
            st.from = st.to;
            st.to = draw();
        }
        const glm::vec2 error = glm::mix(st.from, st.to, float(st.window) / float(drawTicks)) * glm::radians(spread);
        aim.yaw = wrap(st.baseYaw + error.x);
        aim.pitch = std::clamp(st.basePitch + error.y, -glm::half_pi<float>(), glm::half_pi<float>());
        const float off =
            std::sqrt(std::pow(wrap(desiredYaw - st.baseYaw), 2.0f) + std::pow(desiredPitch - st.basePitch, 2.0f));
        aim.onTarget = hasTarget && off <= glm::radians(std::max(spread, 0.5f));
    });
}

}   // namespace shockwave
