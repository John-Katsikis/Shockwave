# Input replays (developer tool)

**This is a developer tool for reproducing bugs, not a player feature.** It records what an
offline run's devices gave the game, frame by frame, and plays it back. It promises agreement
only for the same build on the same machine. For match replays, see [Replays](Replays.md).

Games that play through the network layer have match replays; offline games (Reactor Run,
the Sample) use this.

## Recording

```sh
build/bin/player --project Games/ShippingDemo --level training --record-inputs bug.swinputs
# or scripted, with a flow test driving the input:
build/bin/player --project Games/ShippingDemo --renderer null --level training \
    --flow-test Games/ShippingDemo/Tests/flow/input-record.json --record-inputs bug.swinputs
```

Both input flags run one fixed tick a frame (`--fixed-step`). Each frame, the recording keeps
what changed at the device boundary, in the binding vocabulary flow tests use
([FlowTest.md](FlowTest.md)): keys, mouse buttons and motion, and one gamepad's buttons and
sticks. Every 300 frames it writes a checksum of the world: the SHA-256 of the scene text a
save would write. Quitting writes the frame count and closes the file.

```
shockwave_inputs 1
project Reactor Run
level training
0 check ac1593c3...
1 hold 1 key W
64 hold 0 key W
78 look -19 0
300 check 5d0e2b...
end 1145
```

`hold <value> <binding>` holds a binding at a value (0 lets go; sticks are `pad_axis ... full`,
0..1 with 0.5 at rest), `look <x> <y>` moves the mouse in pixels, and `check <sha256>` is the
world's checksum after that frame.

## Replaying

```sh
build/bin/player --project Games/ShippingDemo --level training --replay-inputs bug.swinputs
```

The replay starts the same level fresh (it refuses another one and says which `--level` to
use) and feeds each frame's input through `Input::inject` before that frame's update. At every
checkpoint it compares the world's checksum. The first one that differs stops it with exit
code 1 and `the world differs at tick N`; a replay that reaches the end prints
`inputs replayed: N frames, M checksums agreed`.

- It records device input, not UI clicks: a flow test's `click` doesn't replay. Start where
  the bug is with `--level`.
- It can't combine with online play, match replays or tool modes, and `--replay-inputs`
  doesn't take `--flow-test` (the recording is the input).
- Real devices still work during a replay; run it with `--renderer null`, or keep your hands
  off, so they don't add to the recording's input.

## Tests

`input_replay` (integration) records a scripted 20 s run of Reactor Run's first room, replays
it with every checksum agreeing, and checks that a recording with one checksum changed stops
at that tick.
