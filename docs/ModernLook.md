# Modern look

Six features that give scenes the look of a current engine: bounced light, a physical sky
with clouds, contact-hardening shadows, specular occlusion, parallax, and a filmic look
pass. Every one has a graphics setting that switches it off (`docs/GraphicsSchema.md`), and
each reports what it did in `player --graphics-report` (one row per setting, with the
reason when it fell back).

| Feature | Scene side | Graphics setting | Off means |
|---|---|---|---|
| Probe GI (bounced light) | `GiVolume` component | `global_illumination` | lit by the environment alone, no pass or memory |
| Screen-space GI | none | `screen_gi` | no pass, memory freed |
| Physical sky | Environment `sky_mode Atmosphere` | `sky_quality` | (scene chooses Classic instead) |
| Volumetric clouds | Environment `cloud_coverage` above 0 | `cloud_quality` | clear sky, no pass or memory |
| Contact-hardening sun shadows | sun Light `source_size` | `soft_shadows` | fixed-softness filtering, as before |
| Specular occlusion | none (needs ambient occlusion) | `ambient_occlusion` | reflections unoccluded |
| Parallax occlusion | material `parallax_scale` | `parallax` | surfaces drawn flat |
| Look pass | PostProcess `tonemapper`, `vignette_*`, `film_grain`, `chromatic_aberration`, `contrast`, `saturation` | `lens_effects` | no grain, aberration or vignette |

## Bounced light (probe GI)

Add one `GiVolume` (with a Transform) around the playable space. Each frame the renderer:

1. voxelizes the shadow-casting opaque draws inside the volume into a 3D grid
   (`voxel_size`), along three axes;
2. turns the grid into a distance field with a jump flood;
3. traces rays from a grid of probes (`probe_spacing`) through the field, shading hits
   with the sun, the previous frame's probes (so light keeps bouncing) and the sky on a
   miss;
4. blends the result into octahedral irradiance and depth maps (`hysteresis`: higher is
   smoother, lower follows changes sooner).

Probes inside walls are moved out of them, and probes the camera can't see through a wall
are weighted out, so light doesn't leak. Surfaces inside the volume take their ambient
light from the probes instead of the environment, fading back to the environment at the
volume's edge. Sky reflections inside the volume are dimmed as much as the probes found
the light dimmer than the sky, so a closed hall doesn't mirror a bright sky.

`global_illumination` low/medium/high traces 32/64/128 rays a probe a frame. The grid is
capped at 32768 probes and about 4 million voxels; `--check` warns about a missing
Transform, a second enabled GiVolume, and `voxel_size` larger than `probe_spacing`.

**Screen-space GI** (`screen_gi`) adds fine bounce and soft shadowing in corners from
what is on screen, at half resolution over the previous frame's lit image. It needs
screen-space reflections' history, so it only runs when `reflections_quality` is on.

## Physical sky and clouds

`sky_mode Atmosphere` replaces the gradient sky with a Rayleigh/Mie/ozone atmosphere
(Hillaire 2020): transmittance, multiple-scattering and sky-view tables are rebuilt when
the sun moves. The sun disc is drawn with limb darkening, its size taken from the sun's
`source_size` (degrees), and the sun's light colour is tinted by the air it travels
through, so sunsets turn orange on their own. `atmosphere_density` thickens the air,
`atmosphere_haze` adds aerosols.

With `cloud_coverage` above 0, a ray-marched cloud layer (`cloud_height`,
`cloud_thickness`, `cloud_density`, drifting by `cloud_speed` toward `cloud_direction`)
is rendered into a panorama with sun shadowing, a powder term and a two-lobe phase for
silver linings. `--check` warns when clouds are set on a Classic sky.

## Shadows and occlusion

With `soft_shadows on`, the sun's shadow uses percentage-closer soft shadows: a blocker
search sizes the filter from the gap between caster and receiver and the sun's angular
size (`source_size`), so shadows are sharp at contact and soften with distance. Other
lights keep their fixed filter.

When ambient occlusion runs, reflections are occluded too (Lagarde's specular occlusion),
so creases and the undersides of objects stop shining.

## Parallax

A material with `parallax_scale` above 0 (0 to 0.2, `surface` group) and a normal map
whose alpha holds height is ray-marched in its tangent space (8 or 24 steps, with relief
refinement), so bricks and cobbles show depth. Terrain layers with height blend by
height instead of a plain cross-fade when parallax is on.

## Look pass

The `Neutral` tonemapper keeps hues true at high brightness. `vignette_intensity`,
`vignette_smoothness`, `film_grain` and `chromatic_aberration` are lens effects that
`lens_effects off` removes; `contrast` and `saturation` grade the image.

## Polish

A second pass of smaller features, each with its own switch (the Low preset turns off the
first three; `texture_streaming` stays on everywhere because it saves memory):

| Feature | Scene side | Graphics setting | Off means |
|---|---|---|---|
| Normal and emissive decals | Decal `normal`, `emissive` ([Decals.md](Decals.md)) | `decal_detail` | those decals paint colour and roughness only; no extra buffers |
| Local fog volumes | `FogVolume` component ([Fog.md](Fog.md#fog-volumes)) | `fog_volumes` | the picture without them |
| Triplanar terrain | Terrain `triplanar` ([Terrain.md](Terrain.md#drawing)) | `triplanar` | slopes take the top-down projection |
| Distance-based texture streaming | none | `texture_streaming` | every texture at its `texture_quality` size |

**Texture streaming** looks at how far each texture's nearest use was from the camera last
frame. Past 16 m it drops the top mip level, and one more each time the distance doubles,
at most 3 levels (1/64 of the memory); coming closer brings them back straight away, going
away waits until 15% past the switch so a texture doesn't flicker between sizes. It stacks
with `texture_quality`. The graphics report's texture residency counts the textures it
shrank (`streamed`).

In the editor, the **Material window** draws a sphere with the material it edits in the
viewport, in the scene's light, like the Material graph window does (a checkbox turns it
off; it's never part of the scene). The **Material graph window** has copy, cut, paste and
duplicate ([MaterialGraph.md](MaterialGraph.md#the-editor)).

Packaged games also got proper native builds for Windows, macOS (an `.app` bundle) and
Linux, with the game's icon and a Linux app-menu entry: see [Packaging.md](Packaging.md).

## Showcase

`Games/Trailer/Tools/make_showcase.py` writes a before/after pair of the trailer hall in
daylight (`Scenes/showcase.swscene`, `Scenes/showcase-before.swscene`). Draw both with:

```
build/bin/player Games/Trailer/Trailer.swproject --scene Games/Trailer/Scenes/showcase.swscene \
    --screenshot showcase.png --frames 45 --graphics-preset ultra
```

GI and clouds converge over the first frames, so take at least 30.

## Limits

- Probe GI is one volume a scene; geometry outside it gives no bounce. Emissive surfaces
  don't light the probes yet.
- Contact-hardening shadows are for the sun only.
- Screen-space GI is still somewhat noisy on software Vulkan.
- No ground-truth AO (GTAO) or bent normals yet; SSAO plus specular occlusion is used.
