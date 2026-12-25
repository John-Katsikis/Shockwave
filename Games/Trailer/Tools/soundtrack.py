#!/usr/bin/env python3
"""Writes a cut's sound: soundtrack.py trailer-90 <out.wav>.
The music is made here, from sums of waves and filtered noise (nothing is sampled, so there is nothing to
license). The effects are the engine's own library, placed by the events in the sequences: move a shot's event
and its sound moves too."""
import os
import re
import sys
import wave

import numpy as np

from cuts import ARENA, BAR, BEAT, CUTS, SEEDS, SLOW

RATE = 48000
HERE = os.path.dirname(os.path.abspath(__file__))
CONTENT = os.path.join(HERE, '..', 'Content')
rng = np.random.default_rng(96)


def time(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def hz(note):
    return 440.0 * 2 ** ((note - 69) / 12)


def band(sound, low=None, high=None, slope=2):
    """Keeps what is between two frequencies."""
    size = 1 << int(np.ceil(np.log2(len(sound) + 4096)))
    f = np.fft.rfftfreq(size, 1 / RATE)
    gain = np.ones_like(f)
    if high:
        gain /= np.sqrt(1 + (f / high) ** (2 * slope))
    if low:
        gain /= np.sqrt(1 + (low / np.maximum(f, 1e-3)) ** (2 * slope))
    return np.fft.irfft(np.fft.rfft(sound, size) * gain, size)[:len(sound)]


def sweep(sound, start, end):
    """A low-pass that opens (or closes) over the sound: a few fixed ones, faded from one to the next."""
    steps = 7
    where = np.linspace(0, steps - 1, len(sound))
    out = np.zeros_like(sound)
    for i in range(steps):
        out += band(sound, high=start * (end / start) ** (i / (steps - 1))) * np.clip(1 - abs(where - i), 0, 1)
    return out


def saw(f, t, voices=5, spread=0.006):
    out = np.zeros_like(t)
    for detune in np.linspace(-spread, spread, voices):
        out += 2 * ((t * f * (1 + detune) + rng.random()) % 1) - 1
    return out / voices


def shape(t, attack, release):
    return np.clip(t / attack, 0, 1) * np.clip((t[-1] - t) / release, 0, 1)


# ---- instruments
def kick():
    t = time(0.5)
    return np.tanh(2.2 * np.sin(2 * np.pi * (46 * t + 5.2 * (1 - np.exp(-t * 32)))) * np.exp(-t * 8)) + 0.25 * band(
        rng.normal(size=len(t)), 2500) * np.exp(-t * 220)


def snare():
    t = time(0.45)
    return 0.55 * band(rng.normal(size=len(t)), 900, 9000) * np.exp(-t * 13) + 0.5 * np.sin(
        2 * np.pi * (185 * t + 1.2 * (1 - np.exp(-t * 40)))) * np.exp(-t * 20)


def hat(length=0.05):
    t = time(length * 4)
    return band(rng.normal(size=len(t)), 7500) * np.exp(-t / length)


def boom(length=3.5):
    t = time(length)
    return np.tanh(1.8 * np.sin(2 * np.pi * (33 * t + 3.4 * (1 - np.exp(-t * 9)))) * np.exp(-t * 1.5)) + 0.5 * band(
        rng.normal(size=len(t)), 60, 700) * np.exp(-t * 4)


def tom(note):
    t = time(0.7)
    return np.sin(2 * np.pi * (hz(note) * t + 1.5 * (1 - np.exp(-t * 25)))) * np.exp(-t * 7) + 0.12 * band(
        rng.normal(size=len(t)), 300, 2500) * np.exp(-t * 30)


def bass(note, length):
    t = time(length)
    return np.tanh(1.7 * band(saw(hz(note), t, 3, 0.003), high=420) + 0.7 * np.sin(2 * np.pi * hz(note) * t)) * shape(
        t, 0.004, 0.05)


def pluck(note):
    t = time(0.9)
    f = hz(note)
    return (np.sin(2 * np.pi * f * t + 2.2 * np.exp(-t * 14) * np.sin(4 * np.pi * f * t)) + 0.3 * np.sin(
        6 * np.pi * f * t) * np.exp(-t * 18)) * np.exp(-t * 6.5) * np.clip(t / 0.002, 0, 1)


def pad(notes, length, high=1500):
    t = time(length)
    return band(sum(saw(hz(n), t, 5, 0.007) for n in notes) / len(notes), 90, high) * shape(t, 0.5, 0.6)


def brass(notes, length):
    t = time(length)
    return np.tanh(2 * sweep(sum(saw(hz(n), t, 5, 0.005) for n in notes) / len(notes), 2600, 350)) * shape(
        t, 0.015, 0.25) * np.exp(-t * 1.1)


def riser(length):
    t = time(length)
    x = t / length
    tone = np.sin(2 * np.pi * np.cumsum(110 * 2 ** (2 * x)) / RATE)
    return (sweep(rng.normal(size=len(t)), 300, 9000) * 0.6 + 0.2 * tone) * x ** 2.2


def ping():
    t = time(3)
    return sum(np.sin(2 * np.pi * f * t) * np.exp(-t * d) for f, d in ((587, 1.6), (1408, 2.6), (2217, 4), (3389, 6))) / 4


# ---- the mix: a dry bus, and one that goes through the reverb
class Mix:
    def __init__(self, seconds):
        self.length = int(seconds * RATE)
        self.dry = np.zeros((self.length + 6 * RATE, 2))
        self.wet = np.zeros_like(self.dry)

    def add(self, at, sound, gain=1.0, pan=0.0, wet=0.15):
        start = int(round(at * RATE))
        if start < 0:
            sound, start = sound[-start:], 0
        sound = sound[:max(0, len(self.dry) - start)]
        both = sound[:, None] * gain * np.array([np.cos((pan + 1) * np.pi / 4), np.sin((pan + 1) * np.pi / 4)]) * 1.414
        self.dry[start:start + len(sound)] += both
        self.wet[start:start + len(sound)] += both * wet

    def reverb(self, seconds=2.6):
        t = time(seconds)
        size = 1 << int(np.ceil(np.log2(len(self.wet) + len(t))))
        out = np.zeros_like(self.wet)
        for side in (0, 1):
            tail = band(rng.normal(size=len(t)), 180, 5200) * np.exp(-t * 6.9 / seconds) * np.clip(t / 0.012, 0, 1)
            tail /= np.sqrt(np.sum(tail ** 2))
            out[:, side] = np.fft.irfft(np.fft.rfft(self.wet[:, side], size) * np.fft.rfft(tail, size), size)[:len(out)]
        return out


# ---- the music. D minor: four chords, a bar each
CHORDS = [(38, (62, 65, 69)), (34, (58, 62, 65)), (41, (60, 65, 69)), (36, (60, 64, 67))]
ARP = (0, 1, 2, 1, 0, 2, 1, 2)


def music(cut, seconds):
    bus, drums = Mix(seconds), Mix(seconds)
    k, s, h, o = kick(), snare(), hat(), hat(0.16)
    marks, at = [], 0.0
    for shot, _, length, mood in cut:
        marks.append((at, length, mood, shot))
        at += length
    runs = []                                       # neighbours with the same mood play as one part
    for at, length, mood, _ in marks:
        if runs and runs[-1][2] == mood:
            runs[-1][1] += length
        else:
            runs.append([at, length, mood])
    for start, length, mood in runs:
        bars = length / BAR
        for b in range(int(np.ceil(bars))):
            t0 = start + b * BAR
            room = min(BAR, start + length - t0)
            root, notes = CHORDS[int(round(t0 / BAR)) % 4]
            beats = [i * BEAT / 4 for i in range(int(round(room / BEAT * 4)))]
            if mood == 'dark':
                bus.add(t0, pad((38, 45, 50), room + 0.6, 380), 0.34, wet=0.4)
                if b % 2 == 1 or bars < 3:
                    bus.add(t0 + BEAT, ping(), 0.07, 0.4 * (-1) ** b, 0.9)
            elif mood in ('wide', 'rise'):
                bus.add(t0, pad((root + 12,) + notes, room + 0.5, 2600), 0.42, wet=0.45)
                bus.add(t0, pad((root, root + 7), room + 0.3, 300), 0.4)
                for i, x in enumerate(beats[::2]):
                    bus.add(t0 + x, pluck(notes[ARP[i % 8]] + 12), 0.13 if mood == 'wide' else 0.17, 0.55 * (-1) ** i, 0.5)
                if mood == 'rise':
                    for x in beats[::4]:
                        drums.add(t0 + x, k, 0.42)
                    for x in beats[2::4]:
                        drums.add(t0 + x, h, 0.07, 0.2)
            elif mood in ('pulse', 'lift'):
                for i, x in enumerate(beats[::2]):
                    bus.add(t0 + x, bass(root, BEAT / 2 * 0.8), 0.24 if i % 4 else 0.34)
                bus.add(t0, pad(notes, room + 0.3, 700), 0.2, wet=0.4)
                for x in beats[::8]:
                    drums.add(t0 + x, k, 0.6)
                for x in beats[4::16]:
                    drums.add(t0 + x, s, 0.22, wet=0.5)
                for x in beats[2::4]:
                    drums.add(t0 + x, h, 0.06, 0.3)
                if mood == 'lift':
                    for i, x in enumerate(beats[::2] if room > BEAT * 2 else beats):
                        drums.add(t0 + x, tom(41 + i % 3 * 3), 0.12 + 0.045 * i, 0.4 * (-1) ** i, 0.3)
            elif mood in ('fight', 'drive'):
                full = mood == 'fight'
                for i, x in enumerate(beats):
                    if i % 4 != 3 or full:
                        bus.add(t0 + x, bass(root + (12 if i % 8 == 6 else 0), BEAT / 4 * 0.85), 0.3 if i % 4 == 0 else 0.2)
                    drums.add(t0 + x, h, 0.1 if i % 4 == 2 else 0.05, 0.25 * (-1) ** i)
                for x in beats[::4]:
                    drums.add(t0 + x, k, 0.78)
                for x in beats[4::8]:
                    drums.add(t0 + x, s, 0.5, wet=0.25)
                for x in beats[2::8]:
                    drums.add(t0 + x, o, 0.07, -0.3)
                bus.add(t0, pad(notes, room + 0.2, 1700 if full else 2600), 0.22, wet=0.35)
                if full:
                    bus.add(t0, brass((root + 12, root + 19) + notes, min(room, 1.5)), 0.26, wet=0.4)
                    if len(beats) > 10:
                        bus.add(t0 + 10 * BEAT / 4, brass((root + 12, root + 19), 0.4), 0.16, wet=0.3)
                else:
                    for i, x in enumerate(beats[::2]):
                        bus.add(t0 + x, pluck(notes[ARP[i % 8]] + 12), 0.18, 0.55 * (-1) ** i, 0.5)
            elif mood == 'hits':
                for x in beats[::4]:
                    drums.add(t0 + x, k, 0.8)
                    bus.add(t0 + x, brass((root + 12, root + 19) + notes, 0.5), 0.3, wet=0.4)
                    drums.add(t0 + x, tom(43), 0.4, wet=0.4)
            elif mood == 'slow':
                bus.add(t0, pad((root, root + 12) + notes, room + 0.4, 420), 0.42, wet=0.6)
                for x in beats[::8]:
                    drums.add(t0 + x, tom(33), 0.55, wet=0.5)
                    drums.add(t0 + x + 0.22, tom(33), 0.32, wet=0.5)
            elif mood == 'end' and b == 0:
                bus.add(t0, pad((38, 50, 57, 62, 65, 69), length + 1.5, 1300), 0.55, wet=0.6)
                bus.add(t0, brass((38, 50, 57, 62), 3), 0.4, wet=0.6)
                bus.add(t0 + BEAT, ping(), 0.1, 0.3, 0.9)
        if mood in ('wide', 'fight', 'end', 'slow', 'pulse', 'drive'):
            drums.add(start, boom(), 0.7 if mood != 'pulse' else 0.45, wet=0.25)
    for i, (start, length, mood) in enumerate(runs[1:], 1):         # what leads into a change
        before = runs[i - 1]
        if (before[2], mood) in (('dark', 'wide'), ('dark', 'rise'), ('rise', 'hits'), ('lift', 'fight'), ('slow', 'fight'),
                                 ('drive', 'end'), ('rise', 'lift')):
            long = min(BAR * (2 if before[1] > 5 else 1), before[1])
            bus.add(start - long, riser(long), 0.2, wet=0.3)
    title = next((a + (5.6 - f) for (a, _, _, _), (shot, f, _, _) in zip(marks, cut) if shot == 'open'), None)
    if title is not None:
        drums.add(title, boom(4), 0.75, wet=0.5)
        bus.add(title, brass((38, 45, 50), 2.5), 0.3, wet=0.7)
    # the kick makes room for itself: the rest dips under it
    level = np.abs(band(drums.dry.mean(axis=1), high=90))
    level = band(level, high=9)
    duck = 1 - 0.45 * np.clip(level / (level.max() + 1e-9) * 2, 0, 1)
    return (bus.dry + bus.reverb()) * duck[:, None] + drums.dry + drums.reverb(1.4)


# ---- the effects
def load(name):
    with wave.open(os.path.join(CONTENT, 'Audio', 'Library', name + '.wav')) as f:
        assert f.getnchannels() == 1 and f.getsampwidth() == 2
        sound = np.frombuffer(f.readframes(f.getnframes()), np.int16) / 32768.0
        old = f.getframerate()
    return np.interp(np.arange(0, len(sound), old / RATE), np.arange(len(sound)), sound)


def pitched(sound, speed):
    return np.interp(np.arange(0, len(sound), speed), np.arange(len(sound)), sound)


def events(shot):
    with open(os.path.join(CONTENT, 'Sequences', shot + '.swsequence')) as f:
        return [(float(t), name) for t, name in re.findall(r'^event (\S+) (\S+)', f.read(), re.M)]


# How loud a gun is in a shot: the close ones are the shot's subject. (left/right, gain)
NEAR = {'gunner': ('Blue1',), 'crates': ('Off1',), 'glass': ('Off2',), 'pillar': ('Off3',), 'slow': ('Off4',),
        'replay': ('Off4', 'Blue2'), 'rush': ('Blue1', 'Blue2', 'Blue3')}
WHAT = {'crates': 'impact_wood', 'glass': 'impact_glass', 'pillar': 'impact_concrete', 'slow': 'impact_flesh'}


def effects(cut, seconds):
    mix = Mix(seconds)
    rifle, big = load('rifle'), load('explosion_large')
    at = 0.0
    for shot, first, length, _ in cut:
        slow = SLOW.get(shot, 1)

        def put(t, sound, gain, pan=0.0, wet=0.3):
            when = t * slow - first
            if -0.05 <= when < length:                      # a shot's sounds end with it, but for a short tail
                room = int((length - when + 0.35) * RATE)
                sound = pitched(sound, 1 / slow ** 0.6)[:room].copy()
                fade = min(len(sound), int(0.3 * RATE))
                if room < int(1e9) and len(sound) == room:
                    sound[-fade:] *= np.linspace(1, 0, fade)
                mix.add(at + when, sound, gain, pan, wet)

        if shot not in SEEDS and shot != 'online':
            for t, name in events(shot):
                kind, _, who = name.partition('.')
                who = who.replace('Gun', '')
                if kind == 'fire':
                    near = who in NEAR.get(shot, ())
                    pan = -0.45 if who.endswith('1') else 0.45 if who.endswith('2') else 0.0
                    put(t, pitched(rifle, rng.uniform(0.94, 1.05)), 0.36 if near else 0.15, pan * (0.6 if near else 1), 0.25 if near else 0.6)
                    if near and shot in WHAT:
                        put(t + 0.03, pitched(load(WHAT[shot]), rng.uniform(0.85, 1.15)), 0.3, -pan * 0.5, 0.3)
                elif kind in ('boom', 'blast'):
                    put(t, big, 0.95, wet=0.4)
                    put(t, boom(2.5), 0.6)
                elif kind == 'break':
                    put(t + 0.12, pitched(load('explosion'), 0.6), 0.4, wet=0.5)
                    for i in range(14):
                        put(t + 0.35 + i * 0.13 + rng.uniform(0, 0.1), pitched(load('impact_concrete'), rng.uniform(0.45, 0.8)), 0.4 * 0.9 ** i, rng.uniform(-0.6, 0.6), 0.4)
                elif kind == 'hit':
                    put(t, load('impact_flesh'), 0.6)
                    put(t + 0.75, pitched(load('impact_dirt'), 0.6), 0.5, wet=0.4)
        if shot in ('walk', 'feet', 'stride'):              # a step each half second of the walk clip
            step = band(load('impact_concrete'), 60, 1400)
            for i in range(int(length / 0.52) + 1):
                put(0.2 + i * 0.52, pitched(step, rng.uniform(0.7, 0.85)), 0.55 if shot == 'feet' else 0.28, 0.15 * (-1) ** i, 0.4)
        if shot == 'reload':
            for t, speed, gain in ((1.05, 1.9, 0.22), (1.12, 1.3, 0.2), (1.85, 1.1, 0.28), (1.92, 1.7, 0.24), (2.3, 1.5, 0.24)):
                put(t, pitched(load('impact_metal'), speed), gain, 0.1, 0.2)
        if shot in ('open', 'walk', 'face', 'reload', 'end'):   # the fan turning behind it all
            t = time(length)
            mix.add(at, band(rng.normal(size=len(t)), 40, 260) * (0.7 + 0.3 * np.sin(2 * np.pi * 1.6 * t)) * shape(t, 0.6, 0.4), 0.16 if shot == 'open' else 0.09)
        if shot in ('drone', 'meadow', 'hours'):                # wind
            t = time(length)
            mix.add(at, band(rng.normal(size=len(t)), 250, 1100) * (0.6 + 0.4 * np.sin(2 * np.pi * 0.21 * t + at)) * shape(t, 0.4, 0.4), 0.07)
        if shot == 'online':
            for t in np.sort(rng.uniform(0, length, int(length * 5))):
                mix.add(at + t, pitched(rifle, rng.uniform(0.92, 1.08))[:int((length - t + 0.3) * RATE)], 0.07, rng.uniform(-0.8, 0.8), 0.5)
        at += length
    return mix.dry + mix.reverb(1.8)


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in CUTS:
        sys.exit(__doc__)
    cut = CUTS[sys.argv[1]]
    seconds = sum(shot[2] for shot in cut)
    out = (0.8 * music(cut, seconds) + effects(cut, seconds))[:int(seconds * RATE)]
    fade = np.ones(len(out))
    fade[-int(1.2 * RATE):] = np.linspace(1, 0, int(1.2 * RATE)) ** 1.5
    out = np.tanh(out * fade[:, None] * 1.15)
    out *= 0.89 / np.abs(out).max()
    with wave.open(sys.argv[2], 'wb') as f:
        f.setnchannels(2)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes((out * 32767).astype('<i2').tobytes())
    print('%s: %.1f s of sound' % (sys.argv[2], len(out) / RATE))


if __name__ == '__main__':
    main()
