#!/usr/bin/env python3
"""Makes everything the trailer shows that isn't in git: about 80 MB of models, textures, skies, terrain and forest.
Run it once after cloning (it needs numpy and Pillow, and a built player), and again after changing make_assets.py:

    python3 Games/Trailer/Tools/setup.py [--player build/bin/player]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
ENGINE = os.path.dirname(os.path.dirname(PROJECT))
CONTENT = os.path.join(PROJECT, 'Content')
PIECES = (('pillar', 34, 5), ('pane', 40, 9), ('crate', 16, 3))     # model, how many pieces, seed


def bake(player, project):
    """Places the forest and the grass: the valley scene's two procedural volumes."""
    subprocess.run([player, project, '--pcg-bake', '--scene', os.path.join(project, 'Scenes', 'valley.swscene')],
                   check=True, stdout=subprocess.DEVNULL)


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('--player', default=os.path.join(ENGINE, 'build', 'bin', 'player'))
    player = os.path.abspath(options.parse_args().player)
    if not shutil.which(player):
        sys.exit("setup: can't find the player at " + player + ' (build it first, or pass --player)')

    print('copying the character and the effect library')
    models = os.path.join(CONTENT, 'models')
    os.makedirs(models, exist_ok=True)
    for source, name in (('Games/Arena/Content/models/Mannequin.glb', 'Mannequin.glb'),
                         ('Games/Sample/Content/models/Mannequin.glb', 'MannequinWalk.glb')):
        shutil.copyfile(os.path.join(ENGINE, source), os.path.join(models, name))
    for folder in ('Audio', 'Decals', 'Effects'):
        shutil.copytree(os.path.join(ENGINE, 'Templates', 'Effects', folder, 'Library'),
                        os.path.join(CONTENT, folder, 'Library'), dirs_exist_ok=True)

    print('making models, textures, skies and the valley')
    subprocess.run([sys.executable, os.path.join(HERE, 'make_assets.py')], check=True)

    print('cutting the breakable things into pieces')
    for name, pieces, seed in PIECES:
        subprocess.run([player, '--fracture', os.path.join(models, name + '.glb'), '--pieces', str(pieces), '--seed',
                        str(seed), '--output', os.path.join(models, name + '-pieces.glb')], check=True,
                       stdout=subprocess.DEVNULL)

    print('importing the terrain')
    terrain = os.path.join(CONTENT, 'terrain', 'valley.swterrain')
    with open(terrain, encoding='utf-8') as f:      # the import writes one of its own, without our three layers
        kept = f.read()
    try:
        subprocess.run([player, '--terrain-import', os.path.join(CONTENT, 'terrain', 'valley.png'), '--output', terrain,
                        '--spacing', '1.5', '--height-range', '0', '90'], check=True, stdout=subprocess.DEVNULL)
    finally:
        with open(terrain, 'w', encoding='utf-8', newline='\n') as f:
            f.write(kept)

    print('growing the forest')
    # The committed .swfoliage names these three; the bake can only load it, and fill them, once they exist.
    foliage = os.path.join(CONTENT, 'Foliage')
    with open(os.path.join(foliage, 'valley.swfoliage'), encoding='utf-8') as f:
        named = re.findall(r'"([^"]+\.instances)"', f.read())
    for path in {os.path.join(foliage, 'valley.instances')} | {os.path.join(CONTENT, name) for name in named}:
        open(path, 'ab').close()
    bake(player, PROJECT)
    print('done: python3 Games/Trailer/Tools/render.py --help')


if __name__ == '__main__':
    main()
