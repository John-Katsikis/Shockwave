#!/usr/bin/env python3
"""Follows a tutorial literally (S15): every block marked for it, in order.

    python3 Tests/FollowTutorial.py docs/ShippingTutorial.md /absolute/path/to/new/TwoRooms
    python3 Tests/FollowTutorial.py docs/Tutorials/README.md docs/Tutorials/0*.md /path/to/new/Outpost

Run it from the engine folder, the tutorial's own working folder. Pages are followed one after
another in the same game folder, which must not exist yet: the first one starts from nothing. Markers, an HTML comment on the line before a
fenced block:

    <!-- tutorial: file Config/Levels.swlevels -->   writes the block to $GAME/<that path>
    <!-- tutorial: run -->                           runs the block with bash -e
    <!-- tutorial: run expect "regex" -->            ... and its output must match

Blocks without a marker are illustrations (opening the editor, sample output) and are
skipped. Each run block gets GAME in its environment, as the reader would have set it in
step 1. Exits 1 at the first step that fails, naming its line in the page.
"""
import os
import re
import subprocess
import sys

MARKER = re.compile(r'^<!-- tutorial: (file (?P<path>\S+)|run(?: expect "(?P<expect>[^"]+)")?) -->$')
FENCE = re.compile(r'^```')


def steps(text):
    """(line, kind, argument, expect, body) for every marked block, in order."""
    lines = text.split('\n')
    i = 0
    while i < len(lines):
        m = MARKER.match(lines[i].strip())
        if not m:
            i += 1
            continue
        marker_line = i + 1
        i += 1
        if i >= len(lines) or not FENCE.match(lines[i]):
            raise SystemExit(f'line {marker_line}: a tutorial marker must be followed by a fenced block')
        i += 1
        body = []
        while i < len(lines) and not FENCE.match(lines[i]):
            body.append(lines[i])
            i += 1
        if i >= len(lines):
            raise SystemExit(f'line {marker_line}: the block never ends')
        i += 1
        if m.group('path'):
            yield marker_line, 'file', m.group('path'), None, '\n'.join(body) + '\n'
        else:
            yield marker_line, 'run', None, m.group('expect'), '\n'.join(body) + '\n'


def follow(page, game):
    """Does every marked step of one page; how many there were."""
    with open(page, encoding='utf-8') as f:
        text = f.read()
    env = dict(os.environ, GAME=game)
    if sys.platform.startswith('linux') and not (env.get('DISPLAY') or env.get('WAYLAND_DISPLAY')):
        env.setdefault('SDL_VIDEO_DRIVER', 'offscreen')   # a reader has a screen; CI's machine may not
    count = 0
    for line, kind, path, expect, body in steps(text):
        count += 1
        where = f'{page}:{line}'
        if kind == 'file':
            target = os.path.normpath(os.path.join(game, path))
            if not target.startswith(game + os.sep):
                raise SystemExit(f'{where}: {path} is outside the game folder')
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with open(target, 'w', encoding='utf-8', newline='\n') as f:
                f.write(body)
            print(f'== {where}: wrote {path}', flush=True)
            continue
        print(f'== {where}: running\n{body}', flush=True)
        run = subprocess.run(['bash', '-e', '-c', body], env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, errors='replace')
        sys.stdout.write(run.stdout[-6000:])
        if run.returncode != 0:
            raise SystemExit(f'{where}: the commands failed (exit {run.returncode})')
        if expect and not re.search(expect, run.stdout):
            raise SystemExit(f'{where}: expected "{expect}" in the output')
    if count == 0:
        raise SystemExit(f'{page} has no tutorial steps')
    print(f'followed {count} steps of {page}: every one passed', flush=True)


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    pages, game = sys.argv[1:-1], os.path.abspath(sys.argv[-1])
    if os.path.exists(game):
        raise SystemExit(f'{game} already exists: the tutorial starts from an empty folder')
    for page in pages:
        follow(page, game)


if __name__ == '__main__':
    main()
