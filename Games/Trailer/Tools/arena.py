#!/usr/bin/env python3
"""Makes a copy of Arena with the trailer's four cameras in it: arena.py <new folder>.
Arena itself isn't touched."""
import os
import shutil
import sys

here = os.path.dirname(os.path.abspath(__file__))
arena, views, to = os.path.join(here, '..', '..', 'Arena'), os.path.join(here, '..', 'Arena'), sys.argv[1]
shutil.rmtree(to, ignore_errors=True)
shutil.copytree(arena, to, ignore=shutil.ignore_patterns('Saved', 'Docs', 'Source', 'Tools', 'Tests'))
os.makedirs(os.path.join(to, 'Content', 'Trailer'))
for name in os.listdir(views):
    if not name.endswith('.part'):
        shutil.copy(os.path.join(views, name), os.path.join(to, 'Content', 'Trailer'))
with open(os.path.join(to, 'Scenes', 'arena-benchmark.swscene')) as f:
    scene = f.read()
for old, new in (('sky_color 0.15 0.22 0.3 1', 'sky_color 0.3 0.27 0.33 1'), ('rotation -50 -25 0', 'rotation -17 -58 0'),
                 ('color 1 0.9 0.76 1', 'color 1 0.66 0.38 1'), ('intensity 2.5', 'intensity 4')):
    assert scene.count(old) == 1, old
    scene = scene.replace(old, new)
with open(os.path.join(views, 'views.swscene.part')) as f:
    scene = scene.rstrip() + '\n\n' + f.read()
with open(os.path.join(to, 'Scenes', 'trailer.swscene'), 'w', newline='\n') as f:
    f.write(scene)
