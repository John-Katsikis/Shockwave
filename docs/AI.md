# AI

Shockwave's AI lets characters notice the player and other enemies, remember them, and
decide what to do about it with behaviour trees, or with a brain of your own. It lives in
the `AI` module and runs as a subsystem of each Play session, `game.ai()`.

The AI decides and never moves or shoots by itself: it writes components that game code,
behaviour trees and Circuits read. Every part of it can be switched off, and any part can
be replaced (a learned brain, for example) without touching physics or navigation.

## Rules it keeps

- **Fixed tick.** It runs on the fixed tick, just before navigation steers agents.
- **Deterministic.** Agents are handled in ascending entity order, and random choices
  come from `game.ai().random(agent)`, never `rand()`. Two runs of the same scene give the
  same results.
- **Authority only.** It runs where the game has authority: offline, on a host or a
  dedicated server. A network client never runs it; clients see what the AI does through
  replication.
- **Budgeted.** Line-of-sight rays are capped per tick and spread across ticks.

## Components

Add them in the Inspector (under Gameplay) or in a scene file.

### AIPerceivable: something AI can notice

| Field | Default | Meaning |
|---|---|---|
| `team` | `0` | Agents ignore their own team. |
| `height` | `1.7` | Metres. Sight rays aim at 0.5 and 0.9 of it above the feet. |
| `visibility` | `1` | Multiplies how fast it is noticed. `0` is invisible. |
| `enabled` | `true` | Off: nothing notices it. |

### AISenses: an agent's eyes and ears

| Field | Default | Meaning |
|---|---|---|
| `team` | `1` | The agent's team. |
| `eye_height` | `1.6` | Metres above the Transform's position. |
| `sight_range` | `30` | How far it sees, in metres. |
| `sight_angle` | `110` | The full sight cone in degrees, around the entity's forward (-Z). `360` sees all round. |
| `near_range` | `2.5` | Anything inside this is noticed at once, in any direction. |
| `hearing_range` | `20` | Scales how far noises reach it: a noise of loudness `r` reaches `r × hearing_range / 20` metres. |
| `notice_time` | `0.6` | Seconds in plain view, at half its sight range, before it is fully alert. |
| `forget_time` | `12` | Seconds unseen before it forgets something. |
| `enabled` | `true` | Off: it sees and hears nothing. |

### AIMemory: what an agent knows

The AI adds it to each agent and keeps it up to date. Read it from game code, Circuits and
(from AI2) behaviour trees.

| Field | Meaning |
|---|---|
| `target` | The most threatening enemy it knows of, or none. |
| `last_known` | Where the target was last seen or heard. |
| `seconds_since_seen` | Seconds since it last saw the target. |
| `awareness` | `0` to `1` for the target. |
| `state` | `Unaware`, `Suspicious` (awareness 0.3 or more) or `Alerted` (awareness 1). |
| `visible` | The target is in sight this tick. Not saved. |

## How an agent sees

Each tick, for every agent with `AISenses` and a `Transform`:

1. **Candidates.** Every enabled `AIPerceivable` of another team with visibility above 0.
   Above 256 of them, a grid keeps the search cheap.
2. **Range.** The target's centre, at 0.7 of its height, must be within `sight_range`.
3. **Cone.** It must be within `sight_angle` of the agent's forward, unless it is inside
   `near_range`.
4. **Line of sight.** A physics ray from the eyes to the target, alternating between 0.5
   and 0.9 of its height so a low wall doesn't hide a head. It counts as seen if the ray
   hits nothing, the target, or one of the target's children.
5. **Awareness.** While seen it rises, faster when close: full in `notice_time` seconds at
   half range, at once inside `near_range`. Unseen, it falls over `forget_time`.
6. **Memory.** Up to 8 things per agent. An agent that has been Alerted stays at least
   Suspicious until it forgets. Its `target` is what it is most aware of, then the nearest.

Rays are shared out round-robin among every agent and candidate pair, at most
`ai_rays_per_tick` a tick. A pair keeps its last answer until its turn comes again, so a
crowded scene reacts a little later instead of running slower.

## How an agent hears

Game code reports noises:

```cpp
game.ai().reportNoise(muzzlePosition, 40.0f, shooter, shooterTeam);
```

Agents of another team within reach (see `hearing_range`) become at least Suspicious and
remember the noise's position as `last_known`, without needing line of sight. Noises are
handled at the start of the next tick, in the order reported.

## Events

`game.ai().events()` lists what happened during the last tick, in agent order:

| Event | When |
|---|---|
| `Noticed` | The agent's state rose out of Unaware. |
| `Alerted` | It became Alerted. |
| `LostSight` | Its target went out of sight. |
| `Forgot` | It forgot something. |
| `HeardNoise` | A reported noise reached it. |
| `Custom` | A behaviour tree's `emit`; `name` says which. |

```cpp
for (const AIEvent& e : game.ai().events())
    if (e.kind == AIEventKind::Alerted) playBark(e.agent);
```

`game.ai().sees(agent, other)` says whether the agent's last ray to `other` got through.

In a circuit these are `AI.OnNoticed`, `AI.OnAlerted`, `AI.OnLostSight`, `AI.OnForgot`,
`AI.OnHeardNoise` and `AI.OnEvent`: the agent's own circuit hears its own, the game circuit
every agent's.

## Behaviour trees

An agent with an `AIBrain` runs a behaviour tree every fixed tick, after perception. A tree
is a text file in Content, `AI/<name>.swbt`:

```
swbt 1

value cover vec3            # per-agent variables the tree can read and write
value shots int 0

root selector
  sequence "fight"
    condition alerted
    selector
      sequence "shoot"
        condition target_visible
        action face_target
        cooldown 1.2
          action wait 0.2
  sequence "search"
    condition suspicious
    action move_to last_known
    action look_around 3
  action patrol
```

The first line is `swbt 1`. `value` lines come next, then one `root` line. Every other
line is a node, indented two spaces per level under its parent. `#` starts a comment.

| Line | Meaning |
|---|---|
| `selector ["label"]` | Runs its children in order until one returns Success or Running. Fails if all fail. |
| `sequence ["label"]` | Runs its children in order until one returns Failure or Running. Succeeds if all succeed. |
| `parallel ["label"]` | Runs every child each tick. Succeeds when all have succeeded (a child that succeeded isn't run again); fails as soon as one fails. |
| `invert` | One child; swaps Success and Failure. |
| `cooldown <seconds>` | One child; after it finishes, returns Failure without running it until the time has passed. |
| `repeat [<count>]` | One child; runs it again each time it succeeds, for ever or `count` times. |
| `timeout <seconds>` | One child; returns Failure if the child is still Running after the time. |
| `condition [not] <name> [args...]` | Returns Success or Failure at once. |
| `action <name> [args...] [store <value>]` | Returns Success, Failure or Running. `store` names a value the action writes its result to. |
| `value <name> int\|float\|bool\|vec3\|entity [default]` | A per-agent variable, before `root`. Without a default it starts unset. |

An argument is a number, a quoted string, a bare word, the name of a value, or one of
`target` (where the agent's target is now), `last_known` (where it was last seen or heard)
and `self`. Times count fixed ticks, never the wall clock. A tree has at most 512 nodes,
32 levels and 32 values.

### Which branch runs: the one rule

Every tick the tree runs from the root:

- **A selector checks its earlier children again every tick.** When a higher branch
  becomes possible, the Running lower branch is cut off: each Running action in it gets one
  abort call (so `move_to` stops walking). In the example, an agent patrolling that becomes
  alerted leaves `patrol` at once for `fight`.
- **A sequence resumes at its Running child** and does not run the children before it
  again. A condition at the top of a sequence is checked when the sequence starts, not
  while its later children are Running. To keep checking, put the condition in a selector
  above (as `fight` is checked against `search` and `patrol`), or wrap the Running part in a
  `timeout`.

This one rule replaces the many abort settings other engines have.

### Built-in conditions and actions

| Condition | True when |
|---|---|
| `alerted`, `suspicious`, `unaware` | The agent's `AIMemory.state` is that. |
| `has_target` | It knows of a target that still exists. |
| `target_visible` | Its target is in sight this tick. |
| `target_within <metres>` | Its target is that close. |
| `arrived` | Its `NavAgent` (or `AIBot`) has arrived. |
| `value_set <value>` | The value has been given one (a default, `set` or `store`). |
| `chance <0..1>` | A deterministic random draw (the agent's own random state) is under it. |
| `in_cover` | The agent stands within 0.6 m of the cover point it holds (`find_cover`). |
| `role assault\|flank\|cover` | The agent's squad gave it that role. See [Combat](#combat). |

| Action | What it does |
|---|---|
| `move_to <vec3 or entity value, last_known, target or self>` | Sets the `NavAgent` (or `AIBot`) goal; Running until it arrives, then Success. Failure at once when the point is off the navigation mesh or no path reaches it, or later if the agent leaves the mesh. Following a moving target, it sets the goal again when the target has moved half a metre. Cut off, it stops the agent. |
| `stop` | Clears the `NavAgent` (or `AIBot`) goal; Success. |
| `wait <seconds>` | Running until the time has passed. |
| `face_target`, `face <position>` | Turns the agent toward it at up to 360 degrees a second; Success within 3 degrees. |
| `look_around <seconds>` | Turns 60 degrees left, then right, then back; Success after the time. |
| `patrol` | Walks between the entities named in the agent's `AIPatrol.points`, in order, waiting `AIPatrol.wait` seconds at each; always Running. |
| `set <value> <argument>` | Stores the argument (a number, `true`/`false`, a position, `target` or `self` for an entity value); Success. |
| `emit <name>` | Adds an AI event of kind `Custom` with that name, for game code; Success. |
| `find_cover <radius> store <vec3 value>` | Finds cover from the target (or where it was last known) within the radius, holds it and stores it; Success, or Failure when there's none. Running while this tick's searches are spent. See [Cover and positions](#cover-and-positions). |
| `fire burst <shots>` | Takes an attack token for the visible target, waits out the reaction time, then holds `AIFire.wants_fire` until the game has fired the burst (`burst_left` 0): Success. Failure when the target isn't visible or no token is free. See [Combat](#combat). |
| `find_position flank\|retreat\|search store <vec3 value>` | Finds a place to flank the target, retreat out of its sight, or search where it was last known; Success with the point stored, or Failure. Running while this tick's searches are spent. |

`move_to`, `patrol` and `stop` need a `NavAgent` on the agent and a navigation mesh in the
scene ([Navigation](Navigation.md)), or an `AIBot`, which walks by its game's own
character code (see [Bots](#bots)).

### Components

| Component | Field | Meaning |
|---|---|---|
| `AIBrain` | `tree` | The `.swbt` in Content. |
| | `brain` | Empty for the tree, or the name of a registered brain (see [Plug in your own AI](#plug-in-your-own-ai)). |
| | `enabled` | Off: the agent's brain does nothing. |
| | `values` | The tree's values, written by the AI so saves keep them. You don't edit it. |
| `AIPatrol` | `points` | Entity names separated by commas: `"Post A, Post B"`. |
| | `wait` | Seconds to stand at each point. |

### Your game's own conditions and actions

Register them in your game module. Each gets an `AIActionCall` with the world, the agent,
`ai`, `dt`, its arguments (`number(i)`, `text(i)`, `position(i)`, `value(i)`), a `state`
word it keeps while Running (0 when it starts) and `aborting`, true for the one call made
when it is cut off:

```cpp
#include <AI/AIBrain.h>

AIStatus fireBurst(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;   // tidy up here
    if (c.state++ >= c.number(0)) return AIStatus::Success;
    shoot(c.world, c.agent);
    return AIStatus::Running;
}
bool lowHealth(AIActionCall& c) { return c.world.get<Health>(c.agent)->current < 30; }

SW_AI_ACTION("fire_burst", fireBurst, AIArgumentKind::Number);
SW_AI_CONDITION("low_health", lowHealth);
```

Argument kinds are `Number`, `Text`, `Position`, `Value` (a value the leaf writes) and
`Any`. The macros register while the module is loaded and unregister when it unloads, so
hot reload swaps them; trees look their leaves up again. Without the macros, use
`registerAIAction`, `registerAICondition` and the token they return.

Reactor Run's sentries are an example: `Games/ShippingDemo/Content/AI/guard.swbt` runs the
game's `demo_ready`, `demo_advance` and `demo_fire` (`Source/DemoRules.cpp`).

### Values from outside

Game code and circuits can read and write a tree's values too:

```cpp
AIValue v;   // a Float; an int value takes it rounded
v.number = 3;
v.set = true;
game.ai().setBrainValue(guard, "ammo", v);   // false: no such value, or another type
if (AIValue out; game.ai().brainValue(guard, "ammo", out) && out.set) ...
```

In a circuit: `AI.SetNumber`, `AI.SetBool`, `AI.SetPosition`, `AI.SetEntity`, and the same
with `Get`. They work from BeginPlay on, before the agent's first tick. While its AIBrain is
off the values wait in `AIBrain.values` (which can't hold an entity), and the tree has them
when it's back on.

### Reloading and saves

Trees are read again when their file changes (checked every half second of play); agents
using one restart from its root. Values are saved in `AIBrain.values`. Running state is
not: after a load, every agent restarts its tree from the root with its saved values.

## Cover and positions

### Cover points

A cover point is a place to stand with a wall between the agent and a threat. Its
`normal` is the way the cover faces, away from the wall. Height 1.0 is crouch cover; 1.8
standing cover.

- **By hand:** add a `CoverPoint` to an entity where the agent should stand.

  | Field | Scene key | Meaning |
  |---|---|---|
  | Height | `height` | 1.0 crouch, 1.8 or more standing. |
  | Normal | `normal` | The way the cover faces, in the entity's space (default +Z). |
  | Enabled | `enabled` | Off: agents ignore it. |

- **Baked:** `player --bake-cover` (or **Bake cover** in a navigation entity's Inspector)
  walks the navigation mesh's outer edges. Every 1.5 m it puts a candidate 0.4 m in from
  the edge and casts two physics rays toward the wall, 1 m long, at 0.6 m and 1.5 m. A hit
  low only is crouch cover; both, standing cover; no low hit (an open drop) is no cover.
  Candidates within 1 m of one already kept are dropped. The points are written next to the
  scene:

  ```sh
  build/bin/player --bake-cover                      # every scene that uses navigation
  build/bin/player --bake-cover --scene Scenes/yard.swscene
  ```

  ```text
  swcover 1
  navmesh caded1ee0503c26b
  point 4.400 0.100 -6.200 0.000 0.000 -1.000 1.8
  ```

  `navmesh` is the navigation mesh the points were baked from: Play uses the file only with
  that mesh, so bake cover again after changing the level. `player --check` warns when the
  file was baked for another mesh, or is older than the saved `.swnavmesh`.

Play uses both: the baked file's points and every enabled `CoverPoint`.

### Finding cover

`game.ai().findCover(agent, threat, radius)` (and the `find_cover` action) looks at the 12
nearest points within the radius that no other agent holds, and drops a point when:

- the threat isn't behind the cover (the cover's normal points at it, or along the wall);
- the threat is closer than 4 m to it;
- the agent can't walk there.

Of the rest it takes the highest score: 1 minus the walk there over twice the radius, plus
0.3 when the cover blocks a ray from it toward the threat's chest. The winner is held for
the agent until it takes another, dies, or stays more than 3 m from it for 5 seconds, so
two agents never share a point.

### Position queries

`game.ai().findPosition(query)` scores points on a ring (`radius`, `count` up to 32) or a grid
(`size`, `spacing`, up to 6 x 6) around a centre, snapped to the navigation mesh, leaving out
those the agent can't walk to. Scorers (`AITactics.h`) add up:

| Scorer | Adds |
|---|---|
| `DistanceTo(point, preferred)` | `weight`, less the further the distance is from `preferred` |
| `VisibleFrom(point)` | `weight` when a ray at 1.5 m from the candidate to the point is clear |
| `HiddenFrom(point)` | `weight` when that ray is blocked |
| `PathLength` | `weight`, less the longer the walk from the agent |

`find_position` has three presets (`AIBuiltinLeaves.cpp`):

| Preset | Points | Scored by |
|---|---|---|
| `flank` | a 10 m ring round the threat | sees the threat (1.0), about 10 m from the agent (0.5), a short walk (0.5) |
| `retreat` | a 12 m ring round the agent | hidden from the threat (1.0), about 20 m from it (0.5), a short walk (0.3) |
| `search` | a 12 m grid round where the threat was last known | about 3 m from that spot (1.0), a short walk (0.3) |

### The budget

Cover and position searches cost paths and rays, so the world runs at most
`ai_queries_per_tick` of them a tick (default 4). Past that, `findCover` and `findPosition`
return nothing, `queryBudgetLeft()` is false, and the actions stay Running and try again next
tick. The AI report and the Stats window count them.

```cpp
// A guard that waits its turn, then runs for cover.
if (game.ai().queryBudgetLeft())
    if (auto spot = game.ai().findCover(guard, threat, 15.0f)) game.navigation().setDestination(guard, *spot);
```

## Combat

### Aim

Give an agent an `AIAim` and every tick it turns toward its target's chest (three quarters
of `AIPerceivable.height`) at up to `turn_speed`, then adds an error inside a spread cone.
The error is a point drawn evenly from a disc, from the agent's own random state, every
0.25 s, blended from the last one. The game fires along `AIAim.yaw` and `pitch`: bots
miss because of the aim, never because of a dice roll on damage.

| Field | Scene key | Default | Meaning |
|---|---|---|---|
| Reaction time | `reaction_time` | 0.35 | Seconds of unbroken sight before `fire` shoots. |
| Turn speed | `turn_speed` | 240 | Degrees per second. |
| Spread near / far | `spread_near`, `spread_far` | 1, 4 | Degrees of error at 5 m and 40 m, straight in between. |
| Moving penalty | `moving_penalty` | 1.5 | Multiplies the spread while the target moves faster than 2 m/s. |
| Settle time | `settle_time` | 1 | Seconds of unbroken sight over which the spread shrinks to 60%. |

`yaw` (around +Y, 0 looking down -Z), `pitch` (up) and `on_target` (the aim has turned to
within the spread) are written each tick. `game.ai().aimSpread(agent)` is the cone's
radius in degrees right now.

### Firing and attack tokens

`fire burst <shots>` sets `AIFire { wants_fire, burst_left }`. Read `wants_fire` where you
read a player's fire button, and take one off `burst_left` for each shot fired; the burst
ends at 0.

So that six enemies don't all shoot at once, each target has `ai_attack_tokens` tokens
(default 2). `fire` needs one; it goes back when the burst ends, after a 0.5 s cool-off.
Tokens go to whoever asks first, and in one tick that's the lowest entity index, since
agents think in that order. An agent without one falls through to the tree's next branch:

```text
swbt 1
value spot vec3
root selector
  action fire burst 3                 # a token: shoot
  sequence "reposition"               # no token: find cover and wait there
    action find_cover 15 store spot
    action move_to spot
```

### Squads

Agents whose `AISquad.id` matches share what they see: when one sees a target it is at
least suspicious of, every other member is at least suspicious of it too, with the same
last known position, from the same tick. When a member is alerted, the squad gets roles:
the nearest member to the target that holds a token is `assault` (the nearest of all when
none does), the next nearest `flank`, the rest `cover`. Roles are dealt again when a member
joins or dies, and cleared when no member is alerted any more. Read them with the `role`
condition or `game.ai().role(agent)`.

### Difficulty

`Config/AI.swai` lists difficulty levels; the game picks one with
`game.ai().setDifficulty("hard")` (from the next tick), and Play starts at `normal` when the
file has one. In the editor, Window > AI has a Difficulty list during Play. The format is in
[AISchema.md](AISchema.md) (`player --ai-schema docs/AISchema.md`):

```text
swai 1
difficulty easy   reaction 0.7  spread 1.6 tokens 1 notice 1.4
difficulty normal reaction 0.35 spread 1.0 tokens 2 notice 1.0
difficulty hard   reaction 0.2  spread 0.7 tokens 3 notice 0.7
```

`reaction` is seconds before the first shot and `tokens` a count, both in place of the
agent's and project's own; `spread` and `notice` multiply `AIAim`'s spreads and
`AISenses.notice_time`. `player --check` checks the file.

## Plug in your own AI

The behaviour tree is one brain. Any other is registered by name, by your game module or a
library of your own (a state machine, utility AI, a policy trained by reinforcement
learning), and an agent picks it with `AIBrain.brain`:

```cpp
#include <AI/AIBrain.h>

class Policy final : public AICustomBrain {
public:
    void tick(AIBrainContext& c) override {
        const AIMemory* seen = c.world.get<AIMemory>(c.agent);   // perception, if you want it
        glm::vec3 goal = decide(seen);
        c.ai.navigation()->setDestination(c.agent, goal);   // or write any component
    }
    void stop(AIBrainContext& c) override { c.ai.navigation()->stop(c.agent); }
    std::string describe() const override { return "chasing"; }   // shown in Window > AI
    // Optional: named values for setBrainValue, brainValue and the AI.Set and AI.Get nodes.
    bool setValue(std::string_view name, const AIValue& v) override {
        return name == "mood" && (m_mood = v.number, true);
    }
};

SW_AI_BRAIN("my_policy", [](World&, Entity) -> std::unique_ptr<AICustomBrain> {
    return std::make_unique<Policy>();
});
```

```
entity "Grunt"
  AIBrain
    brain my_policy
```

- A brain gets the same inputs as a tree (`AIMemory` from perception, `game.ai()`'s
  `sees`, `events` and `random`) and gives the same outputs (navigation goals, components
  your game reads).
- One instance per agent, made the first tick the agent uses it. `stop` is called when the
  agent stops using it: the brain changes, `AIBrain.enabled` goes off, the agent goes, or
  a save loads.
- It runs on the fixed tick, in ascending entity order, only where the game has authority,
  so keep it deterministic (use `game.ai().random(agent)` for chance).
- Registering the same name again (a hot reload) replaces every instance at once, and
  unregistering stops them, so the old module's code is never called after it goes.
- Perception is optional: an agent without `AISenses` gets no `AIMemory` from the AI, and
  your brain can add and write its own.

`player --check` warns (`AIBrainUnknown`) about a brain nothing has registered, since a
library may register it at run time.

## Bots

A bot is an agent that plays like a person: the game moves its body from an input command,
exactly as it moves a player's, so its rules can't tell the two apart. Give the agent an
`AIBot` instead of a `NavAgent`:

| Field | Scene key | Default | Meaning |
|---|---|---|---|
| Arrive radius | `arrive_radius` | 0.6 | Metres from the goal, across the floor, that count as there. |
| Sprint distance | `sprint_distance` | 12 | It sprints while the path ahead is longer than this. |
| Enabled | `enabled` | on | Off: the AI works nothing out for it. |

Its brain sets `AIBot.goal` (`move_to`, `patrol` and `stop` do it for a bot; your own
brain can write it). Each tick, after the brains, the AI finds the path itself with the
navigation mesh (again every 0.5 s, or when the goal moves more than 2 m), drops the
corners it has reached and works out an `AIBotIntent`: where to walk, where to look
(`AIAim`'s yaw and pitch; with no target, the aim turns to where it walks), fire (from
`AIFire`) and sprint. Without a navigation mesh it walks straight at the goal.

The game turns that into a command with `GameFramework/AIController.h`, where its own
player's command would come from:

```cpp
#include <GameFramework/AIController.h>

net::InputCommand c = aiBotCommand(game.ai(), bot, incarnation, ammo == 0);   // reload pressed at 0
```

The command's move is turned into its own facing and scaled to -127..127, and yaw and
pitch are encoded as `InputSampler` encodes a person's, so it passes the same checks the
host makes on a client's command. Bots only run where the game has authority: a network
client sees a bot as an ordinary replicated player. For each shot the game takes one off
`AIFire.burst_left`, as for any agent.

The command is built in GameFramework, not in the AI module, so AI stays free of
networking. A brain of your own can drive a bot the same way: set `AIBot.goal`, `AIAim`
and `AIFire`, or fill an `AIBotIntent` yourself and call `aiBotCommand(intent, ...)`.

### Arena's smart bots

Arena's bots run this when its project has `arena_smart_bots true` (default `false`; see
[game keys](Projects.md#game-keys), or `player --game-key arena_smart_bots=true` for one
run). On the offline map each authored bot becomes a pawn from `Net Player.swprefab`; a
multiplayer match adds `ArenaRules.match_bots` of them (5 in `arena-mp.swscene`), and one
gives its place up when a player joins a full match. They play `Content/AI/fighter.swbt`:
shoot what they see, chase what they lost, otherwise cross to the other side with Arena's
own `arena_push_point` leaf. `network_arena` checks that a bot crosses the map within 30 s,
that every command it makes passes the host's validation, and that a client sees it walk
with no new network types.

## Settings

In the `.swproject` file ([Projects](Projects.md)):

| Key | Default | Meaning |
|---|---|---|
| `ai_enabled` | `true` | `false` turns the AI off. Agents keep their components but notice nothing. |
| `ai_rays_per_tick` | `64` | Sight rays the whole world casts per tick, 0 to 4096. |
| `ai_attack_tokens` | `2` | Agents that may shoot at one target at once, 0 to 64. |
| `ai_queries_per_tick` | `4` | Cover and position searches the whole world runs per tick, 0 to 256. |

`player --no-ai` turns the AI off for one run.

## In the editor

Select an agent and the viewport shows its senses: the sight cone at eye height, the near
range as a bright ring and the hearing range as a faint one. They show with the camera
and light icons (the viewport menu's "Camera and light icons").

**Window > AI** shows the selected agent's brain. Outside Play it lists its tree as written,
with any problems. During Play each node is coloured by its status last tick (Running,
Success, Failure, or not reached), with the Running path, the tree's values, what the
agent knows, and the AI's rays and time per tick. "Reload trees" reads every tree again.
Trees are edited in their `.swbt` file.

## Debug view

The AI view draws every agent at once: its sight cone coloured by what it knows (grey
unaware, yellow suspicious, red alerted), a line to its target while it can see it, and a
post at the last place it saw or heard it. Cover points show as short ticks facing out
from their wall, taller for standing cover.

- In the editor: the viewport's **View > AI**. During Play it also shows each brain's Running
  path ("root > engage > demo_fire") over the agent's head, or why the brain does nothing.
- From the command line: `player --view ai`, for screenshots and CI. The Running path is
  editor-only, since the player has no text in the scene.

```sh
build/bin/player --project Tests/fixtures/ai --scene Tests/fixtures/ai/Scenes/guards.swscene \
    --view ai --fixed-step --frames 60 --screenshot ai.png
```

The editor's **Stats** window has an AI section during Play: agents, sight rays cast last
tick against the budget, and the AI's milliseconds last tick and on average over 120 ticks.
`--ai-report --json` carries the same numbers (and the peak searches in a tick). Performance records (`--perf-record`) don't
include AI time: their format rejects keys it doesn't know, so an older engine couldn't
read a newer record.

## Checking a scene

`player --check` reports:

| Code | Kind | Problem |
|---|---|---|
| `AISensesNoTransform` | error | `AISenses` without a `Transform`: it has nowhere to see from. |
| `AISightAngle` | error | `sight_angle` outside 1 to 360. |
| `AISenseRange` | error | `sight_range` or `forget_time` not positive. |
| `AINothingToNotice` | warning | Agents, but no `AIPerceivable` on another team in the scene. Fine when game code adds one, such as a spawned player. |
| `AIBrainNoTree` | error | An `AIBrain` with neither a tree nor a brain. |
| `AIBrainNeedsNavAgent` | error | Its tree uses `move_to`, `patrol` or `stop`, but the agent has no `NavAgent`. |
| `AIBrainUnknown` | warning | `AIBrain.brain` names a brain nothing has registered. |
| `AIPatrolPoint` | error | An `AIPatrol` point no entity is named, or no points. |
| `AITreeMissing` | error | The tree file can't be read. |
| `AITreeHeader`, `AITreeNoRoot`, `AITreeIndent`, `AITreeSyntax`, `AITreeUnknownKind` | error | The file isn't a tree as written above, with the line. |
| `AITreeChildren` | error | A decorator without exactly one child, a composite without children, or a leaf with them. |
| `AITreeUnknownAction`, `AITreeUnknownCondition`, `AITreeArguments`, `AITreeUnknownValue` | error | A leaf nothing has registered, the wrong number or kind of arguments, or a value that isn't declared. |
| `AITreeDuplicateValue`, `AITreeLimit` | error | A value declared twice, or more than 512 nodes, 32 levels or 32 values. |

Every `.swbt` in Content is checked by itself too (`ok Content/AI/guard.swbt`).

`player --ai-tree <file.swbt> [--json out]` prints a tree as parsed, and its problems with
their lines; it exits with 1 when there are any. The file is a Content path, or a path to
a file elsewhere.

## The AI report

`player --ai-report` runs a scene without a window for a number of ticks (300, or
`--frames N`) and prints what each agent ended up knowing:

```
player --ai-report --project Tests/fixtures/ai --frames 120 --renderer null
```

```
ai report: Scenes/guards.swscene, 120 ticks, AI on, 4 agents, rays 2/64 last tick (peak 2), 225 in all
agent 'Guard A': alerted, target Intruder, awareness 1.00, in sight, rays 1 last tick
  brain tree: root succeeded last tick
agent 'Guard B': unaware, target none, awareness 0.00, rays 1 last tick
agent 'Guard C': unaware, target none, awareness 0.00, rays 0 last tick
agent 'Walker': unaware, target none, awareness 0.00, rays 0 last tick
  brain tree: running root
events noticed: 1
events lost_sight: 1
events alerted: 1
```

An agent with an `AIBrain` gets a second line: its tree's Running path (the Walker's tree
is a single `patrol`, so just `root`; a deeper one reads like `root > fight > shoot > wait`),
how the root ended last tick, or what a registered brain says it's doing.

With `--json FILE` it also writes the numbers, including how long the AI's ticks
took, as JSON.

## Saves

`AIMemory` is saved with the scene's other components (except `visible`), so a loaded
game's guards still know what they knew, and `AIBrain.values` keeps their trees' values.
Everything else the AI keeps (which rays it was due to cast, partial awareness of things
other than the target, which nodes were Running) starts afresh after a load.

## Example

The ShippingDemo's sentries use it: they have `AISenses` and the player has
`AIPerceivable`, and each sentry's `AIBrain` runs `AI/guard.swbt`, which walks at the
player and fires only while its `AIMemory` says the player is in sight.
`Tests/fixtures/ai` has a guard with a small tree and a walker on patrol.

The test `ai_perception` (Tests/AIPerceptionTest.cpp) checks open ground, walls, the cone,
near range, forgetting, hearing, the ray budget and determinism. `ai_behavior`
(Tests/AIBehaviorTest.cpp) checks parse errors, every node kind's truth table, the
re-evaluation rule, values and saves, `move_to` on a navigation mesh, reloading,
determinism and a registered brain.
