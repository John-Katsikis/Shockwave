#!/usr/bin/env python3
"""Renders the trailer, and edits it: every shot through the engine, then the cuts, with their sound, through ffmpeg.

    python3 Games/Trailer/Tools/render.py                              1080p, both cuts
    python3 Games/Trailer/Tools/render.py --size 3840x2160 --preset ultra
    python3 Games/Trailer/Tools/render.py --size 960x540 --draft --cut trailer-30

Run setup.py first. Pictures are kept in Games/Trailer/Saved/render, so a run that was stopped carries on, and only
the shots whose sequence, scene or look changed are drawn again. The videos are written next to them."""
import argparse
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys

from cuts import ARENA, CUTS, SEEDS, SLOW, VALLEY
from setup import ENGINE, HERE, PROJECT, bake

FPS = 30
FONT = os.path.join(ENGINE, 'Source', 'Runtime', 'GameUI', 'Fonts', 'NotoSans-Regular.ttf')


def read(path):
    with open(path, 'rb') as f:
        return f.read()


def duration(sequence):
    return float(re.search(rb'^duration (\S+)', read(sequence), re.M).group(1))


class Renderer:
    def __init__(self, options):
        self.size = tuple(int(n) for n in options.size.split('x'))
        self.preset = options.preset
        self.extra = options.set
        self.draft = options.draft
        self.player = os.path.abspath(options.player)
        self.out = os.path.join(PROJECT, 'Saved', 'render', options.size + '-' + options.preset + ('-draft' if options.draft else ''))
        os.makedirs(self.out, exist_ok=True)
        # The player wants a display; without one (a server), borrow a virtual one.
        bare = sys.platform.startswith('linux') and not os.environ.get('DISPLAY') and not os.environ.get('WAYLAND_DISPLAY')
        self.prefix = ['xvfb-run', '-a', '-s', '-noreset'] if bare and shutil.which('xvfb-run') else []

    def copy(self, name):
        return os.path.join(PROJECT, 'Saved', name)

    def draw(self, shot):
        """Draws one shot's pictures and returns (their folder, its seconds, its frames a second)."""
        project, scene, sequence, size, fps = PROJECT, 'hall', shot, self.size, FPS * SLOW.get(shot, 1)
        if shot in VALLEY:
            scene = 'valley'
        if shot in SEEDS:
            project, sequence = self.copy('seeds'), 'seeds'
        if shot in ARENA:
            project, scene = self.copy('arena'), 'trailer'
            subprocess.run([sys.executable, os.path.join(HERE, 'arena.py'), project], check=True)
            # a quarter of the picture each; the one with the HUD never so small that its words don't fit
            size = tuple(n // 2 for n in self.size)
            if shot == 'view1' and size[0] < 960:
                size = (960, 540)
        folder = os.path.join(project, 'Content', 'Trailer' if shot in ARENA else 'Sequences')
        path = os.path.join(folder if shot not in SEEDS else os.path.join(PROJECT, 'Content', 'Sequences'),
                            sequence + '.swsequence')
        scene_path = os.path.join(project if shot not in SEEDS else PROJECT, 'Scenes', scene + '.swscene')
        # Every camera is in the scene file, so a change to one draws all of its scene's shots again; so does a change
        # to a look (bloom, fog, exposure).
        looks = [read(look) for folder in ('Content/PostProcess', 'Arena')
                 for look in sorted(glob.glob(os.path.join(PROJECT, folder, '*.swpostprocess')))]
        # So is a change to the game code (how guns are held) or a model.
        code = [read(f) for f in [os.path.join(PROJECT, 'Source', 'Trailer.cpp')] +
                sorted(glob.glob(os.path.join(PROJECT, 'Content', 'models', '*.glb')))]
        key = hashlib.sha256(b'\0'.join([read(path), read(scene_path), *looks, *code,
                                         repr((size, fps, self.preset, self.extra)).encode()])).hexdigest()
        out, seconds = os.path.join(self.out, shot), duration(path)
        stamp = os.path.join(out, 'done.txt')
        if os.path.exists(stamp) and read(stamp).decode() == key:
            return out, seconds, fps
        if shot in SEEDS:
            self.seed(project, SEEDS[shot])
        shutil.rmtree(out, ignore_errors=True)
        command = self.prefix + [self.player, project, '--scene', os.path.join(project, 'Scenes', scene + '.swscene'),
                                 '--render-sequence', sequence, '--out', out, '--fps', str(fps), '--size',
                                 '%dx%d' % size, '--graphics-preset', self.preset, '--anti-aliasing']
        command += ['fxaa', '--render-draft'] if self.draft else ['taa']
        for value in self.extra:
            command += ['--graphics-set', value]
        print('drawing %s (%g s, %dx%d)' % (shot, seconds, *size), flush=True)
        with open(os.path.join(self.out, shot + '.log'), 'w') as log:
            if subprocess.run(command, stdout=log, stderr=log).returncode:
                sys.exit('render: %s failed; see %s' % (shot, log.name))
        with open(stamp, 'w') as f:
            f.write(key)
        return out, seconds, fps

    def seed(self, project, seed):
        """The valley again in a copy of the project, with other numbers in its two procedural volumes."""
        if not os.path.exists(os.path.join(project, 'Trailer.swproject')):
            shutil.copytree(PROJECT, project, ignore=shutil.ignore_patterns('Saved', 'Tools', 'Source', 'Arena'))
        for folder in ('Sequences', 'PostProcess'):
            shutil.copytree(os.path.join(PROJECT, 'Content', folder), os.path.join(project, 'Content', folder),
                            dirs_exist_ok=True)
        text = read(os.path.join(PROJECT, 'Scenes', 'valley.swscene')).decode()
        text, count = re.subn(r'^(\s+seed) \d+$', r'\1 %d' % seed, text, flags=re.M)
        assert count == 2, 'the valley should have two procedural volumes'
        with open(os.path.join(project, 'Scenes', 'valley.swscene'), 'w', newline='\n') as f:
            f.write(text)
        bake(self.player, project)

    def pictures(self, shot, first, seconds):
        folder, whole, fps = self.draw(shot)
        slow = SLOW.get(shot, 1)
        # Not the first picture (poses settle in it) nor the last (the sequence is over, and its camera with it).
        last = int(round(whole * fps)) - 1
        for i in range(int(round(seconds * FPS))):
            frame = min(max(int(round(first * fps / slow)) + i, 1), last)
            yield os.path.join(folder, 'frame_%06d.png' % frame)

    def encode(self, inputs, arguments, out):
        """Feeds lists of pictures to ffmpeg, one list for each video input."""
        lists = []
        for i, pictures in enumerate(inputs):
            path = os.path.join(self.out, 'list-%d.txt' % i)
            with open(path, 'w', encoding='utf-8') as f:
                f.write('ffconcat version 1.0\n')
                for picture in pictures:
                    f.write("file '%s'\nduration %.8f\n" % (picture.replace('\\', '/').replace("'", "'\\''"), 1 / FPS))
            lists += ['-r', str(FPS), '-f', 'concat', '-safe', '0', '-i', path]
        subprocess.run(['ffmpeg', '-y', '-v', 'error'] + lists + arguments + [out], check=True)

    def online(self, first, seconds):
        """Four views of one match, side by side, with the caption the other shots get from the engine."""
        folder = os.path.join(self.out, 'online')
        shutil.rmtree(folder, ignore_errors=True)
        os.makedirs(folder)
        w, h = self.size
        gap = max(2, h // 180)
        tiles = ''.join('[%d]scale=%d:%d:flags=area,setsar=1,crop=%d:%d[v%d];' % (i, w // 2, h // 2, w // 2 - gap, h // 2 - gap, i)
                        for i in range(4))
        filters = tiles + '[v0][v1][v2][v3]xstack=inputs=4:layout=0_0|w0_0|0_h0|w0_h0,pad=%d:%d:%d:%d:black' % (w, h, gap, gap)
        font = FONT.replace('\\', '/').replace(':', '\\:')
        shade = 'drawbox=x=0:y=%d:w=%d:h=%d:color=black@0.55:t=fill' % (h * 0.855, w * 0.46, h * 0.115)
        words = [('Built for multiplayer', 0.046, 0.868, 'f2f5f6'), ('Client prediction and lag compensation', 0.024, 0.927, 'c3ced2')]
        filters += ',' + shade
        for text, size, y, colour in words:
            filters += ",drawtext=fontfile='%s':text='%s':fontsize=%d:fontcolor=0x%s:x=%d:y=%d" % (
                font, text, h * size, colour, w * 0.08, h * y)
        self.encode([self.pictures(view, first, seconds) for view in ARENA], ['-filter_complex', filters], os.path.join(
            folder, 'frame_%06d.png'))
        return [os.path.join(folder, 'frame_%06d.png' % (i + 1)) for i in range(int(round(seconds * FPS)))]

    def cut(self, name):
        pictures = []
        for shot, first, seconds, _ in CUTS[name]:
            pictures += self.online(first, seconds) if shot == 'online' else self.pictures(shot, first, seconds)
        sound = os.path.join(self.out, name + '.wav')
        subprocess.run([sys.executable, os.path.join(HERE, 'soundtrack.py'), name, sound], check=True)
        video = os.path.join(self.out, name + '.mp4')
        # A high-density display (a Mac's) draws more pixels than asked for: scale them to the size of the video.
        scale = 'scale=%d:%d:flags=lanczos,setsar=1' % self.size
        self.encode([pictures], ['-i', sound, '-vf', scale, '-c:v', 'libx264', '-preset', 'slow', '-crf', '17',
                                 '-pix_fmt', 'yuv420p', '-r', str(FPS), '-c:a', 'aac', '-b:a', '256k', '-movflags', '+faststart', '-shortest'], video)
        print(video)


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('--size', default='1920x1080')
    options.add_argument('--preset', default='high', help='low, medium, high or ultra')
    options.add_argument('--draft', action='store_true',
                         help='several times faster and rougher: for a machine without a graphics card')
    options.add_argument('--set', action='append', default=['reflections_quality=off'], metavar='name=value',
                         help='another graphics setting (repeatable)')
    options.add_argument('--cut', choices=sorted(CUTS), help='only this one')
    options.add_argument('--shot', action='append', help='only draw this shot (repeatable), and edit nothing')
    options.add_argument('--player', default=os.path.join(ENGINE, 'build', 'bin', 'player'))
    options = options.parse_args()
    if not re.fullmatch(r'\d+x\d+', options.size) or any(int(n) % 4 for n in options.size.split('x')):
        sys.exit('render: --size takes WxH, both divisible by 4')
    if not os.path.exists(os.path.join(PROJECT, 'Content', 'models', 'hall.glb')):
        sys.exit('render: run Games/Trailer/Tools/setup.py first')
    renderer = Renderer(options)
    for shot in options.shot or ():
        print(renderer.draw(shot)[0])
    if not options.shot:
        for name in [options.cut] if options.cut else CUTS:
            renderer.cut(name)


if __name__ == '__main__':
    main()
