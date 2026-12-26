#!/usr/bin/env python3
"""The modern-look showcase (M6, docs/ModernLook.md): the trailer's hall in daylight.

Writes Scenes/showcase.swscene and Scenes/showcase-before.swscene from Scenes/hall.swscene,
which stays as the trailer uses it. Both have the same sun through the high windows and the
same camera; "before" is what the engine drew before the modern look (gradient sky, no
bounced light, fixed-softness shadows, no lens), "showcase" turns all of it on:

    python3 Games/Trailer/Tools/make_showcase.py
    build/bin/player Games/Trailer/Trailer.swproject --scene Scenes/showcase.swscene --screenshot after.png
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
DROP = re.compile(r'^(Titles|Fan light|Window light \d+)$')


def blocks(text):
    """The scene's header, then each entity block as (name, text)."""
    head, rest = text.split('\nentity ', 1)
    out = []
    for chunk in ('entity ' + rest).split('\nentity '):
        chunk = chunk if chunk.startswith('entity ') else 'entity ' + chunk
        name = re.match(r'entity "([^"]*)"', chunk).group(1)
        out.append((name, chunk.rstrip() + '\n'))
    return head.rstrip() + '\n', out


def environment(modern):
    if modern:
        sky = ('    sky_mode Atmosphere\n    sky_intensity 1\n    atmosphere_haze 1.5\n'
               '    cloud_coverage 0.45\n    cloud_speed 25\n')
    else:
        sky = '    sky_color 0.45 0.55 0.7 1\n    ground_color 0.25 0.22 0.2 1\n'
    return ('entity "Environment"\n  Environment\n' + sky +
            '    ambient_intensity 1\n    shadow_distance 45\n    ao_radius 0.5\n    ao_intensity 1.1\n'
            '    tonemapper ' + ('Neutral' if modern else 'ACES') + '\nend\n')


def extra(modern):
    sun = ('entity "Sun"\n  Transform\n    rotation -26 62 0\n  Light\n    type Directional\n'
           '    color 1 0.94 0.84 1\n    intensity 10\n' + ('    source_size 0.8\n' if modern else '') + 'end\n')
    if not modern:
        return [sun]
    gi = ('entity "Bounced light"\n  Transform\n    position 0 4 0\n  GiVolume\n'
          '    half_extents 7.6 4.3 22.8\n    probe_spacing 1.4\n    voxel_size 0.2\n    intensity 1.4\nend\n')
    return [sun, gi]


def profile(modern):
    text = ('swpostprocess 1\nexposure 0\nauto_exposure true\nbloom_intensity 0.03\nfog_density 0.005\n'
            'fog_height_falloff 0.05\nfog_color 0.6 0.58 0.55\nfog_albedo 0.9\nfog_anisotropy 0.6\n'
            'fog_volumetric_distance 48\n')
    if modern:
        text += ('vignette_intensity 0.3\nfilm_grain 0.025\nchromatic_aberration 0.15\n'
                 'contrast 1.05\nsaturation 1.05\n')
    return text


def make(modern):
    head, entities = blocks((ROOT / 'Scenes/hall.swscene').read_text())
    name = 'showcase' if modern else 'showcase-before'
    out = [head]
    for entity, text in entities:
        if DROP.match(entity) or '\n  SequencePlayer\n' in text:   # the trailer's shots
            continue
        if entity == 'Environment':
            text = environment(modern)
        elif entity == 'Look':
            text = re.sub(r'profile "[^"]*"', f'profile "PostProcess/{name}.swpostprocess"', text)
        out.append(text)
    out += extra(modern)
    (ROOT / f'Content/PostProcess/{name}.swpostprocess').write_text(profile(modern))
    (ROOT / f'Scenes/{name}.swscene').write_text('\n'.join(out))
    print(f'Scenes/{name}.swscene')


if __name__ == '__main__':
    make(False)
    make(True)
