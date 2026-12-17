# AI

Shockwave's AI lets characters notice the player and other enemies, remember them, and
(in later parts) decide what to do about it. It lives in the `AI` module and runs as a
subsystem of each Play session, `game.ai()`.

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
| `Custom` | A behaviour tree's `emit` (from AI2). |

```cpp
for (const AIEvent& e : game.ai().events())
    if (e.kind == AIEventKind::Alerted) playBark(e.agent);
```

`game.ai().sees(agent, other)` says whether the agent's last ray to `other` got through.

## Settings

In the `.swproject` file ([Projects](Projects.md)):

| Key | Default | Meaning |
|---|---|---|
| `ai_enabled` | `true` | `false` turns the AI off. Agents keep their components but notice nothing. |
| `ai_rays_per_tick` | `64` | Sight rays the whole world casts per tick, 0 to 4096. |

`player --no-ai` turns the AI off for one run.

## In the editor

Select an agent and the viewport shows its senses: the sight cone at eye height, the near
range as a bright ring and the hearing range as a faint one. They show with the camera
and light icons (the viewport menu's "Camera and light icons").

## Checking a scene

`player --check` reports:

| Code | Kind | Problem |
|---|---|---|
| `AISensesNoTransform` | error | `AISenses` without a `Transform`: it has nowhere to see from. |
| `AISightAngle` | error | `sight_angle` outside 1 to 360. |
| `AISenseRange` | error | `sight_range` or `forget_time` not positive. |
| `AINothingToNotice` | warning | Agents, but no `AIPerceivable` on another team in the scene. Fine when game code adds one, such as a spawned player. |

## The AI report

`player --ai-report` runs a scene without a window for a number of ticks (300, or
`--frames N`) and prints what each agent ended up knowing:

```
player --ai-report --project Tests/fixtures/ai --frames 120 --renderer null
```

```
ai report: Scenes/guards.swscene, 120 ticks, AI on, 3 agents, rays 2/64 last tick (peak 2), 240 in all
agent 'Guard A': alerted, target Intruder, awareness 1.00, in sight, rays 1 last tick
agent 'Guard B': unaware, target none, awareness 0.00, rays 1 last tick
agent 'Guard C': unaware, target none, awareness 0.00, rays 0 last tick
events noticed: 1
events alerted: 1
```

With `--json FILE` it also writes the numbers, including how long the AI's ticks
took, as JSON.

## Saves

`AIMemory` is saved with the scene's other components (except `visible`), so a loaded
game's guards still know what they knew. Everything else the AI keeps (which rays it was
due to cast, partial awareness of things other than the target) starts afresh after a
load.

## Example

The ShippingDemo's sentries use it: they have `AISenses` and the player has
`AIPerceivable`, and a sentry shoots only while its `AIMemory` says the player is its
target and in sight.

The test `ai_perception` (Tests/AIPerceptionTest.cpp) checks open ground, walls, the cone,
near range, forgetting, hearing, the ray budget and determinism.
