"""The two cuts, as data: which shot, from which second of it, for how long, and what the music does.
96 beats a minute: a beat is 0.625 s and a bar is 2.5 s, so every cut lands on one."""

BEAT, BAR = 0.625, 2.5

# Shots whose picture isn't one sequence of the trailer's own two scenes.
SLOW = {'slow': 2}                                  # rendered at twice the frames, played at half the speed
SEEDS = {'seed1': 11, 'seed2': 23, 'seed3': 37, 'seed4': 58}
ARENA = ('view1', 'view2', 'view3', 'view4')        # tiled together as the shot 'online'
VALLEY = ('drone', 'meadow', 'hours') + tuple(SEEDS)

# (shot, from second, seconds, music)
FULL = [
    ('open', 0, 10, 'dark'),
    ('drone', 0, 5, 'wide'), ('meadow', 0, 5, 'wide'), ('hours', 0, 7.5, 'rise'),
    ('seed1', 0, BEAT, 'hits'), ('seed2', 0, BEAT, 'hits'), ('seed3', 0, BEAT, 'hits'), ('seed4', 0, BEAT, 'hits'),
    ('walk', 0, 5, 'pulse'), ('face', 0, 3.75, 'pulse'), ('reload', 0, 3.75, 'pulse'), ('feet', 0, 2.5, 'lift'),
    ('rush', 0, 5, 'fight'), ('gunner', 0, 2.5, 'fight'), ('crates', 0, 2.5, 'fight'), ('glass', 0, 2.5, 'fight'),
    ('pillar', 0, 5, 'fight'), ('slow', 0, 5, 'slow'), ('stride', 0, 2.5, 'fight'), ('replay', 0, 5, 'fight'),
    ('online', 2.5, 10, 'drive'),
    ('end', 0, 5, 'end'),
]
SHORT = [
    ('open', 5, 5, 'dark'),
    ('drone', 1, 2.5, 'rise'), ('hours', 1.25, 2.5, 'rise'), ('walk', 1.25, 2.5, 'lift'),
    ('rush', 1.25, 2.5, 'fight'), ('crates', 0, 1.25, 'fight'), ('glass', 0.6, 1.25, 'fight'), ('pillar', 0.6, 2.5, 'fight'),
    ('slow', 1.25, 2.5, 'slow'), ('stride', 0, 2.5, 'fight'), ('online', 5, 2.5, 'drive'),
    ('end', 0.6, 2.5, 'end'),
]
CUTS = {'trailer-90': FULL, 'trailer-30': SHORT}

for _name, _cut in CUTS.items():
    assert abs(sum(shot[2] for shot in _cut) - (90 if _name == 'trailer-90' else 30)) < 1e-6, _name
