# Graphics verification

How renderer changes are measured: a fixed set of scenes, a recorded baseline, and
commands that compare a new build against it. Batch G00 of
[GraphicsImplementation.md](GraphicsImplementation.md) set this up; every later G and A
batch adds its evidence here.

## Fixtures

`Tests/fixtures/graphics` is a small project (game module `sample`) built for looking at
rendering, not for playing. Every scene is deterministic: motion comes from circuits that
rotate at a fixed rate, and `player --fixed-step` advances exactly one tick per frame, so
frame 30 is the same moment on every run.

| Scene | Cameras | What it's for |
|---|---|---|
| thin-geometry | Main Camera, Grazing | fences, wires and a fine checker floor at grazing angles (aliasing, shimmer) |
| room-doorway | Inside, Outside | a closed room with one opening (light leaks, AO, probes) |
| material-spheres | Main Camera | roughness/metallic rows and textured spheres (material fidelity) |
| transparency | Main Camera, Side | blended and alpha-tested panels over a checker floor |
| lights-overlap | Main Camera | many overlapping point and spot lights (clustered lighting) |
| motion | Orbit camera, Fixed | a moving camera, spinning, orbiting and skinned objects (motion vectors, TAA) |
| decal-wall | Main Camera | projected decals on a wall, a swinging door (receiver mask) and the floor (camera inside the box) |
| dense-occluder | Main Camera, Overhead | 1215 entities behind a wall (instancing, HZB culling) |
| materials | Main Camera | nine quads, each reading its maps through one material binding (G02) |
| materials-expected | Main Camera | the same quads with every binding baked into plain UV0: must match `materials` |
| material-instances | Main Camera | the `materials` quads, each part drawn through a `.swmaterial` that only names its source: must match `materials` exactly (A02) |
| material-layers | Main Camera | stone cubes plain, with a detail normal layer, and with moss as a second layer; masked foliage near and far (A02) |
| ambient-occlusion | Main Camera | a wall corner, a box on the floor, a thin pole 7 m in front of a far wall, a black glowing block and sky (G04); `-zero` has `ao_intensity 0`, `-direct` no ambient light |
| room-doorway-baked | Inside, Outside | `room-doorway` with its room as static lightmap receivers, the sun and lamp bounced, and a probe volume for the unbaked ball (G05, G06). Its bake isn't committed: the render test bakes a copy |

`Tools/generate.py` writes the textures, glTF models, material files, and the dense,
materials, material and ambient occlusion scenes with only the Python standard library; the other scenes are written by hand. `Content/LICENSE.md` covers
the content.

## Commands

```sh
# Look through a named camera, reproducibly:
build/bin/player --project Tests/fixtures/graphics/Graphics.swproject --no-user-graphics \
    --scene Tests/fixtures/graphics/Scenes/motion.swscene --camera "Fixed" \
    --fixed-step --frames 30 --screenshot /tmp/motion.png

# Numbers for an image (or part of it: x,y,width,height as fractions), and how far apart
# two are (exit 1 past the RMSE tolerance):
build/bin/player --image-stats /tmp/motion.png [--region 0.5,0,0.45,0.08]
build/bin/player --image-diff reference.png candidate.png --tolerance 1.0 [--region x,y,w,h] [--json out.json]

# Every scene, camera, size and render scale, plus paced and unpaced benchmarks:
python3 Tests/fixtures/graphics/Tools/capture.py --out /tmp/capture
# ...compared with the committed baseline:
python3 Tests/fixtures/graphics/Tools/capture.py --out /tmp/capture --compare
# ...or recorded as the new baseline (only for an intended change; say why in the commit):
python3 Tests/fixtures/graphics/Tools/capture.py --out /tmp/capture --record

# What the GPU supports, each setting as asked for and as running, GPU memory by category:
build/bin/player --project Tests/fixtures/graphics/Graphics.swproject --graphics-report [--json out.json]
```

The editor shows the same report in **Stats**: *Graphics settings* (opens by itself when a
setting fell back, with the reason in the tooltip), *GPU capabilities* and *GPU memory*.
`player --benchmark --json` now includes `gpu_memory_bytes`.

On a machine without a display, run these under `xvfb-run -a` with a software Vulkan
driver (llvmpipe), or set `SDL_VIDEO_DRIVER=offscreen`.

## Tests

| ctest | Needs a GPU | Checks |
|---|---|---|
| `render_graph` | no | barriers for mip chains, compute to fragment/vertex/indirect, reads in several stages, read-only depth, history ping-pong; contradictory uses in one pass are refused |
| `graphics_fixtures` | no | every fixture scene passes `--check` |
| `graphics_fixtures_render` | yes | every scene renders (not black); two `--fixed-step` runs are identical; frame 10 and 40 differ; `--graphics-report` has memory and settings, and every draw has a stable instance key; FXAA brings thin-geometry closer to a 2x supersampled image, touches under 10% of pixels and keeps the brightness; `anti_aliasing none` matches the default; bloom and FXAA off leave no pass and no memory, each bloom tier has both |
| `graphics_materials_render` | yes | `materials` matches `materials-expected` in the unlit, normals and lit views; `material-instances` matches `materials` exactly in all three; `material_quality low` changes `material-layers` (the detail goes) but under 10% of it; `texture_quality low` shrinks material textures, settles, and changes the image |
| `graphics_occlusion_render` | yes | the surface prepass and ambient occlusion (below) |
| `graphics_bake_render` | yes | baked lighting and reflection captures, in a copy of the fixtures (below) |
| `graphics_decals_render` | yes | decals (below) |
| `graphics` | no | every settings key round-trips; `taa` is accepted, an unknown anti-aliasing and out-of-range `bloom_scale` are refused; presets set FXAA and bloom and keep bloom strength; only the Low preset sets `material_quality low`; hand-tuned settings read as Custom; `status()` |
| `graphics_cli` | no | `--graphics-set`, `--anti-aliasing`, refused values with file and line, `--graphics-info --json` |
| `graphics_materials_info` | no | `--material-info` on materials.glb: KHR_texture_transform values as authored, UV sets (including KHR's own `texCoord`), colour spaces, wrap and filter modes; a missing UV1 warns on import and fails `--check`; `--texture-info` sizes and bytes per quality; `--material-info` on `.swmaterial` files: the parent chain, inherited and overridden values, slots, features and what low quality drops; a missing parent, a loop and a typo each fail with the right kind of problem; `--material-schema` |
| `screen_space` | no | the screen-space contract (G03): the view's corners land on UV (0, 0) and (1, 1) with v down; positions come back from reverse-Z depth at the near plane, far away, at every corner, for tall and wide views and orthographic ones; depth 0, negative and NaN depth are background; a texel centre at render scale 0.5, 1 and 2 lands within a texel; octahedral normals round-trip, also through 16 bits |
| `materials` | no | the `.swmaterial` parser: a valid file, canonical writing that reads back the same, exact float round trips, and 19 kinds of mistake each rejected with its line; inheritance order, determinism, imported parents found by name after their materials are reordered, missing references, loops, the 16-file limit; features, low-quality omissions and warnings; reoriented normal mapping's identities and unit length; Toksvig widening; coverage-keeping mipmaps against plain ones; cache keys; `material` and `materials` scene fields round-trip; hot reload (a parent edit reaches the child, a half-written file keeps the last good version, a missing parent goes magenta and recovers with the same handle) |
| `texture_quality` | no | exact BC7 and RGBA8 chain bytes, the 32-pixel floor, explicit LOD mapping, CPU tails averaged in linear light, sliced chains, UV transform maths, the sampler cache; then low, a reload at low, three changes in one frame, a change while one is running, and back to ultra, on the null renderer |
| `texture_quality_vulkan` | yes | the same transitions with real images swapped in while they're drawn |
| `graphics_report_null` | no (runs under Xvfb, so Linux only, like the other headless play tests) | the report works on the null renderer |
| `temporal` | no | the motion and TAA contract (G09, G10): Halton jitter and its projection, motion and both history reads, reset rules, YCoCg, box clipping, history weights, depth tolerance |
| `graphics_temporal_render` | yes | the motion and reactive views' values, TAA against a 2x supersampled image, determinism with `--fixed-step`, TAA's passes and memory in the report, none of them with it off |
| `clusters` | no | the clustered lighting contract (G11): the grid and its memory budget, logarithmic slices at extreme near and far planes, every jittered pixel of a tile inside its cluster's box at every distance of its slice, the light sphere test, reverse-Z near planes (none for orthographic), and the `light_culling` setting |
| `graphics_clusters_render` | yes | clustered and brute force identical (max difference 0) on many-lights (main camera, overhead, with TAA), light-overflow, lights-overlap and transparency; the report's pass, memory and counts, overflow reported, nothing with `brute_force`, auto choosing by light count; the cluster view's magenta overflow |
| `graphics_clusters_timing` | yes (label `timing`) | the scene and cluster passes take less GPU time clustered than brute force on many-lights |
| `particles` | no | the particle contract (A04): the soft fade against Effekseer's formula (far, near and offset, a distance of 0 turning each off, clamped to 0..1), `particle_lighting` names, the three settings round-tripping, Low turning them off and the other presets on |
| `effects` | no | now also the support report: the upstream distortion ring found by node, lit and distortion batches, the `soft_distance` override and 0 turning it off, the near fade, back-to-front order between effects, and `sorting whole` against `parts` |
| `graphics_particles_render` | yes | soft particles fade every blend mode at the floor (under 30% of the hard edge's change) and the near puff toward the camera; heat haze bends the wall behind it, leaves the post in front of it exactly unchanged and doesn't bleed its red beside it; scene lighting tints smoke by the red and blue lamps, simple doesn't; the report's particles block, and off settings with no background copy and less memory; GPU sprites match the triangle path (PT7); `particle_resolution half` stays within RMSE 2 of full, keeps the post in front of the smoke clean, repeats exactly, and full (or no `low_res` effect) has no half pass and no memory (PT7b) |
| `network_session` | no | includes the fixed-step clock: one tick a frame whatever the real time |

The checks below that say `graphics_fixtures_render` were written when it was one test. Since
T1b it is five, each run on its own so CI can run them side by side: the fixture scenes,
FXAA and the off paths stay in `graphics_fixtures_render`, and materials, occlusion, baked
lighting with reflections, and decals moved to the four tests in the table. Their shared
helpers (`image_diff`, `region_luma`, `expect_same`, `region_red_excess`) are in
`Tests/GraphicsHelpers.cmake`.

## Baseline (G00)

`Tests/fixtures/graphics/Reference` holds `baseline.json` (every image's statistics and
SHA-256, and the benchmarks) and the 1280x720, render scale 1, first-camera image of each
scene. It was captured from commit 656d447, before any G00 renderer change, on llvmpipe
(LLVM 20.1.2, Mesa 25.2.8, Vulkan 1.4). Software and hardware drivers rasterize
differently: compare only captures made on the same driver, which `baseline.json` records.

Benchmarks at 1280x720 on llvmpipe (4 CPU cores), average frame time:

| Scene | Unpaced | Paced at 60 fps | Draws |
|---|---|---|---|
| thin-geometry | 319 ms | 336 ms | 20 |
| room-doorway | 162 ms | 165 ms | 11 |
| material-spheres | 124 ms | 125 ms | 16 |
| transparency | 395 ms | 391 ms | 6 |
| lights-overlap | 156 ms | 141 ms | 3 |
| motion | 106 ms | 110 ms | 4 |
| decal-wall | 117 ms | 106 ms | 3 |
| dense-occluder | 163 ms | 173 ms | 1211 |

These say how a software rasterizer copes, not how a GPU will: use them to spot large
regressions on this machine, and record hardware numbers alongside when a GPU is available.

## G00 groundwork

- **Render graph** (`RHI/RenderGraph.h`): storage image reads and writes, read-only and
  sampled depth, buffer uses (compute, vertex shader, index, indirect, transfer), and
  per-mip/per-layer tracking. A pass that declares two layouts for the same subresource
  throws. Barriers for consecutive mips and layers are merged. The skinning pass's output
  is now a graph buffer, so its barrier to the shadow and scene passes comes from the graph.
- **Identity**: `RenderViewId` (one per camera view: player, sandbox, editor fly camera and
  editor scene camera) and `RenderInstanceKey` (world lifetime, entity, generation, model
  part, mesh generation). Every draw from `renderWorld` carries one; Stats and
  `--graphics-report` count draws without one.
- **Capabilities and fallbacks**: `Renderer::capabilities()`, `effectiveSettings()` (a
  fallback is logged once each time it changes, never silently) and `memoryReport()`.
- **Plugin ABI** is now 3: renderer plugins must be rebuilt.

Result: `capture.py --compare` after these changes found all 52 images pixel-identical to
the baseline (8 by `--image-diff`, RMSE 0; the other 44 by SHA-256), so G00 changed no
output, as the plan requires.

## A00 + G01: settings table and FXAA

- **One table** (`graphicsSettingInfo()`) describes every setting: files, the schema,
  `--graphics-set key=value`, editor Preferences and Arena's menu all read it. Presets and
  "Custom" come from its `preset` flag.
- **Off means free.** Bloom off and anti-aliasing `none` add no frame-graph pass and hold no
  GPU memory (checked by `graphics_fixtures_render`). Bloom memory at 1280x720: off 0, low
  0.59 MiB, medium and high 2.35 MiB; the FXAA input image is 3.52 MiB.
- **No GPU idle on a change.** Bloom, FXAA and shadow-map images are rebuilt at the frame
  boundary into spare bindless slots; the old ones are freed once the frames using them
  finish.
- **FXAA** runs after tone mapping, before game UI, on display-encoded values (read and
  written through UNORM views, so nothing is encoded twice). On thin-geometry (640x360)
  against a render-scale-2 reference: RMSE 4.95 without, 4.84 with; 1.1% of pixels change
  and mean luma moves 0.14 of 255. On edges alone (1280x720) the error falls from 11.03 to
  10.43. Cost on llvmpipe at 1280x720: about 40-60 ms on a 550-600 ms frame; measure on a
  GPU before drawing conclusions.
- **Plugin ABI** is now 4.

Result: `capture.py --compare` found all 52 images identical to the G00 baseline: the
defaults (`anti_aliasing none`, `bloom_quality high`, `bloom_scale 1`) reproduce the old
output exactly.

## G02 + A01: material bindings and texture quality

- **Bindings.** Every material slot (base colour, normal, metallic-roughness, emissive,
  occlusion) has its own UV set (0 or 1), UV transform and sampler, from import to the
  shaders. The transform is `uv' = offset + R(rotation) * (scale * uv)` with
  `R = [[cos, sin], [-sin, cos]]` applied as rows, as the Khronos glTF sample renderer and
  three.js do it (the GLSL in the KHR_texture_transform README reads the other way round
  if taken as column-major; the sample renderer is what its test models are checked
  against). An identity transform leaves UVs bit for bit, so untextured and plain scenes
  are unchanged.
- **Importer facts, checked with fixtures** (Assimp 6.0.5): texture `texCoord`, wrap modes
  and glTF filters arrive per slot. KHR_texture_transform arrives rewritten into Assimp's
  convention and then flipped by `FlipUVs`; the importer undoes both and gets the
  authored numbers back exactly. Assimp drops KHR_texture_transform's own `texCoord`, so
  the importer reads it from the glTF JSON itself. Other formats' UV transforms are
  reported and ignored. TEXCOORD_1 becomes `MeshData::uv1`, an optional stream next to the
  64-byte vertex, for static and skinned meshes.
- **Normal maps** use the vertex tangents when they follow UV0 as modelled. Read through
  UV1, rotated or mirrored, they use a tangent frame built from the screen derivatives of
  their own UVs (`mesh.frag`, `derivativeTangents`). Where those derivatives are
  degenerate (UVs that don't change across the pixel) the map is skipped and the
  interpolated normal is used, rather than a made-up frame.
- **One copy of the shared code.** `Shaders/draw.glsl` holds the draw table, vertex layout,
  slot UVs and sampling, and the alpha test; the scene and shadow passes both include it,
  so a cut-out casts exactly the shadow it shows.
- **Samplers** are cached by description (at most 64; the default is handle 0) and made
  once per material, never per draw. `anisotropy` caps them, the device caps that, and
  nearest-filtered or unmipmapped samplers never get it. Changing it builds a second bank
  and retires the first; no GPU idle.
- **Texture quality** keeps the tail of each material texture from level 0 (ultra), 1, 2 or
  3 (low), never below 32 pixels. Multi-level textures (BC7 from `.ktx2`) are sliced; a lone
  RGBA8 level is halved on the CPU in linear light, then the GPU makes the rest of the
  chain as before. Changes run on workers (8 started a frame, 16 at once), and each new
  image goes into a spare bindless slot at a frame boundary while the old one is retired.
  The logical texture id never changes. If no spare slot is free, the swap falls back to a
  device wait (and says so in the log); 256 spares make that rare.
- **Measured.** `materials` against `materials-expected` on llvmpipe at 640x360: unlit RMSE
  0.69-1.14 (the nearest-sampled quad rounds texel edges a pixel either way), normals 0.01,
  lit 0.76, with the alpha-tested shadows identical. On transparency, `texture_quality low`
  reduces 3 of its 14 material textures (the rest are 32 pixels or smaller already) and
  holds 19,072 bytes of them on the GPU against 114,560 at ultra; all are BC7 from the
  texture cache, so the CPU copies are the cached chains (114,560 bytes).
- **Plugin ABI** is now 5.

Result: `capture.py --compare` found all 52 images identical to the G00 baseline (8 by
`--image-diff`, RMSE 0; 44 by mean colour). The defaults (`texture_quality ultra`,
`anisotropy 16`, identity bindings, the default sampler) reproduce the old output exactly.

## A02: material instances, detail and layers

- **Material files.** `.swmaterial` (format in [MaterialSchema.md](MaterialSchema.md),
  generated from the same descriptors the parser reads) names a parent and the values it
  changes. Imported parents are found by material name, never index; unnamed or
  duplicate names can't be referred to, and say so. Resolving gives one immutable
  `MaterialDesc`; every material, imported or authored, is then turned into what the
  renderer draws by the same `buildDrawMaterial`, which is why an instance that changes
  nothing draws bit for bit like its source.
- **Hot reload and failure.** A parse error keeps the last good version (the error shows
  in Content and the Material window); a missing reference draws flat magenta with the
  reason. Editing a parent, model or texture reloads every material that depends on it.
  Handles never change, so scenes and undo history keep pointing at the right material.
- **Colour space per slot.** Each slot decodes its texture as its own kind of data: a PNG
  used as colour by one material and as a mask by another is decoded (and compressed and
  cached) once for each. The variants are made on workers, cached as `.ktx2` like other
  textures, and freed when no material reads them.
- **Detail layer.** Colour multiplies around neutral white; normals combine with
  reoriented normal mapping (`composeNormals`, also in `mesh.frag`), in the detail's own
  tangent frame, so mirrored or rotated detail UVs work. It fades by camera distance and
  can be masked. `material_quality low` skips it in the shader, and nothing else changes.
- **Second layer.** Its own colour, roughness, metallic and normals, mixed in by a texture
  channel or a vertex colour channel. A vertex-colour mask stops the vertex colours tinting
  (they're paint data then); vertex alpha still multiplies alpha.
- **Specular anti-aliasing.** Where a normal map's filtered mip is shorter than unit
  length, roughness widens to match (Toksvig, through the Blinn-Phong equivalence
  `s = 2/a^2 - 2`). It only acts once the map is minified (`textureQueryLod`), and allows
  for 8-bit quantisation, so close-up and magnified normal maps are unchanged.
- **Coverage-keeping mipmaps.** For a masked material's base colour, each mip's alpha is
  scaled so the same share of texels passes the cutoff as at full size (Castano's
  bisection). Done on the CPU for uncompressed textures, and before encoding for
  compressed ones; the cutoff is part of the cache key.
- **Measured** on llvmpipe at 640x360: `material-instances` against `materials`, RMSE 0 in
  the unlit, normals and lit views. `material-layers` at `material_quality low` against
  high: RMSE 1.10, 0.66% of pixels changed, all on the detailed cube. Coverage on a
  64-pixel random mask stays within 0.06 of the original down to 8 x 8 with the new
  mipmaps; plain box filtering loses more than 0.15 of it.
- **Plugin ABI** is now 6 (`DrawMaterial` gained its layers, `MeshRenderer` and
  `ModelRenderer` their material fields).

Result: `capture.py --compare` found all 52 existing images identical to the baseline (8
by `--image-diff`, RMSE 0; 44 by mean colour). Neither Toksvig nor the coverage mipmaps
changed any of them at these sizes, so the baseline stands. `material-layers` is new; its 1280x720 image and
entries were added to the baseline without re-recording the others.

## G03 + G04: surface prepass and ambient occlusion

- **Coordinate contract.** `Renderer/ScreenSpace.h` (and its GLSL twin
  `Shaders/screen.glsl`): screen UV is u right, v down, (0, 0) the top-left of the image;
  `screenUv = (0.5 ndc.x + 0.5, 0.5 - 0.5 ndc.y)`. Positions come back from reverse-Z depth
  through the inverse of the camera's own projection, so perspective (infinite far
  plane), orthographic and any aspect or render scale work the same way; depth 0 is
  background and has no position. `screen_space` checks the C++ side; the GLSL side is the
  same expressions and is checked by the ambient occlusion fixtures, whose occlusion would
  land in the wrong place if either disagreed.
- **Surface prepass.** Only when ambient occlusion is on (or its debug view is shown).
  Opaque and alpha-tested surfaces are drawn with the scene's own vertex shader
  (`invariant gl_Position`) and the same alpha test (`baseAlpha`), writing reverse-Z
  depth and the geometric normal in view space, octahedral in `RG16_SNORM` (`RG16F` where
  that can't be rendered to). Blended surfaces aren't in it. The scene then shades those
  surfaces with depth compare EQUAL and no depth writes, over a read-only depth
  attachment; blended surfaces, the sky and the grid test the same depth as before. No
  receiver-flags target: nothing reads one yet.
- **Ambient occlusion.** `Shaders/ssao.comp` at half resolution: each texel stands for the
  nearest (greatest reverse-Z depth) of its four pixels; 8, 16 or 32 cosine-weighted
  directions over the normal's hemisphere with distances stratified and biased towards
  the point; a fixed rotation per pixel from a 4 x 4 Bayer tile, so a still camera sees
  still occlusion. A sample counts as blocked when the surface seen there is nearer than
  it by more than a bias that grows with distance, weighted down the further that
  surface is from the point (so a pole far in front of a wall doesn't darken the wall);
  samples off the screen don't count either way; `AO = 1 - blocked / counted`, then
  `pow(AO, ao_intensity)`. Two 9-tap bilateral blurs (across, down) weigh depth and
  normals, and `mesh.frag` upsamples with the four nearest texels weighted the same way.
  It darkens only the light from the surroundings' irradiance (diffuse, and its
  multiple-scattering share), combined with the material's occlusion map by the minimum.
  Reflections keep only the map's; direct light, shadows and emission are untouched.
- **Settings and scene fields.** `ambient_occlusion` off (default), low, medium, high;
  presets Low off, Medium low, High medium, Ultra high. Environment `ao_radius` (0.3 m)
  and `ao_intensity` (1). `player --view ao` and the editor's *Ambient occlusion* view
  show it alone, white where nothing occludes (the sky included), computed at medium when
  the setting is off. The report shows the sample count, resolution, radius, normal
  format and memory, under *surface buffers* and *ambient occlusion*.
- **Plugin ABI** is now 7 (`RenderBackend::setAmbientOcclusion`, `LightingDesc` and
  `Environment` gained their ambient occlusion fields).

`graphics_fixtures_render` now also checks, on `ambient-occlusion` at 640x360 with
ambient occlusion high: in the AO view the sky and open floor are white and the box's
contact with the floor is darker, and the far wall beside the thin pole isn't (no halo);
frames 10 and 40 are identical; render scale 0.5 stays within RMSE 4 of 1; off matches
the default exactly; `ao_intensity 0` with it on, and a scene with no ambient light with
it on, both match off exactly (RMSE 0: the prepass and EQUAL shading change no pixel by
themselves); on changes the lit image; the black glowing block is unchanged; off has no
prepass, no AO pass and no memory for either, and on has all of them.

**Measured** on llvmpipe at 640x360, ambient occlusion high: AO view sky and open floor
255, the box's contact 242, the far wall beside the pole 255; render scale 0.5 against 1,
RMSE 1.33 (0.7% of pixels changed, at edges). Lit, against off: RMSE 0.62 / 0.58 / 0.54
for low / medium / high on `ambient-occlusion` (ambient 0.8, so occlusion is a gentle
darkening of fill light), and 1.21 on `room-doorway` (Inside). At 1280x720 the report
says 32 samples at 640x360, 3.5 MiB of surface buffers and 3.5 MiB for occlusion.

Result: `capture.py --compare` with the default settings (ambient occlusion off) found
all 52 baseline images identical (8 by `--image-diff`, RMSE 0; 44 by mean colour), so the
baseline stands. The ambient occlusion scenes aren't in the capture: with the setting
off they'd only show the old frame, and `graphics_fixtures_render` covers them on.

## G05 + G06: lightmaps and diffuse probe volumes

- **Identity.** `BakeGeometry` (static receivers and occluders), `BakeLight`,
  `DiffuseProbeVolume` and `BakedLighting` components; persistent 128-bit `binding_id`s
  made when the component is added or an object duplicated, and a `bake_id` on prefab
  copies from which their parts' ids are derived (namespace `shockwave.bake.prefab.1`).
  `lighting_identity` checks that ids survive saving and reordering, that missing,
  malformed and duplicate ids are reported and only `assign` fixes them, that two copies
  of one prefab get distinct ids by the documented derivation, and that a receiver's hash
  covers mirrored and stretched transforms and its colour but not its name.
- **Files.** `Content/Lighting/<scene>.swlighting` (strict text manifest, errors with
  file:line), `Lightmap_NNN.ktx2` (standard KTX2, RGBA16F, one level),
  `Receivers.swbake` and `Probes.swprobe` (bounded binary readers); docs/LightingSchema.md
  is generated from the code. Published through a hidden folder and swapped only when
  every file reads back with its hash; `lighting_format` covers the round trips, every
  truncation, wrong magic and overflowing counts, and JSON export/import giving back the
  same bytes.
- **Bake.** xatlas per receiver at its texels_per_meter, shelf-packed into power-of-two
  atlases; a binned-SAH BVH; cosine-weighted paths with Hammersley first bounces, seeded
  from binding, texel and seed only. `lighting_bake` checks, against closed forms:
  a constant environment bakes that constant, black bakes zero, the receiver's own direct
  light is never baked, a red wall bounces red, 0/1/2 bounces order correctly, a closed
  box bakes zero, alpha-masked holes let light through, the same seed gives the same bytes
  on 1 and 4 threads, cancel leaves the last bake, and editing one receiver invalidates it
  alone while a light change invalidates all.
- **Probes.** SH9 irradiance / pi plus 8 x 8 octahedral distance moments per probe;
  probes with a quarter of their rays on backfaces are invalid. Sampling is trilinear x
  validity x Chebyshev visibility, normalised, falling back to the nearest valid visible
  probe; volumes by priority then size, with boundary blending to the environment.
  `diffuse_probes` checks interpolation, invalid and hidden probes, the wall (no leak
  through), priorities, blending, rotated volumes and a doorway walk with no jump or black
  frame.
- **Rendering.** `mesh.frag`'s `surroundingsIrradiance` reads the lightmap (level 0,
  clamped half a texel in) or the draw's probe SH instead of the irradiance cube, in the
  same units; nothing else in shading changes. Receivers draw a re-indexed copy of their
  mesh with lightmap UVs; everything else samples probes at its bounds centre. The
  `baked_lighting` setting (default true) strips both in `Renderer::drawMesh`, so false is
  the old path. `player --view indirect` and the editor's *Indirect diffuse* view show it.
- **Tools.** `player --bake-lighting`, `--lighting-info [--json]`, `--lighting-assign-ids`,
  `--lighting-schema`, `--lighting-export`/`--lighting-import`; `--check` fails on missing,
  malformed or duplicate ids and damaged bakes, and warns about missing or stale ones.
  Window > Lighting bakes a copy of the scene on a thread with progress and cancel.
- **Plugin ABI** is now 8 (`RenderBackend::setMeshLightmapUv`, `DrawMaterial::indirect`).

`graphics_fixtures_render` now also bakes a copy of `room-doorway-baked` (preview, seed 7)
twice and requires identical lightmap bytes; `--lighting-info` says missing, then ready;
`--check` passes without bake warnings; `baked_lighting false` matches `room-doorway`
exactly (RMSE 0); the bake changes the lit image (RMSE over 2); in the indirect view the
ceiling beside the red wall is at least 10 steps redder than beside the green one, and
not red unbaked; the ball (not baked) changes through the probes; and after moving the
box, `--lighting-info` says stale while the rest of the room keeps its light.

**Measured** on llvmpipe at 640x360 (Inside): baked against unbaked, RMSE 24.8 with 95%
of pixels changed (the room's inside is lit by its own bounces, not the open sky); the
ceiling beside the red wall reads red minus green 28 baked and 5 unbaked (1 beside the green wall); off against
unbaked RMSE 0. The bake takes 0.22 s preview and 1.2 s final on 4 threads: 9 receivers,
8899 texels in one 512 x 512 atlas (2 MiB), 324 probes (85 inside walls, invalid),
198 KiB.

Result: `capture.py --compare` (baked_lighting on, no baseline scene has a bake) found all
56 baseline images identical (9 by `--image-diff`, RMSE 0; 47 by mean colour), so the
baseline stands. `room-doorway-baked` isn't in the capture: its bake is made by the test.

## G07: local reflection probes

- **Contract.** `Renderer/ReflectionProbes.h` holds the CPU side of every rule and
  `Shaders/reflection.glsl` the same in GLSL: cube faces in the global environment's
  orientation, slab box projection with the unnormalised ray (no exit, a point outside or
  a zero ray gives weight 0, never a NaN), the linear fade over `blend_distance`, up to two
  probes a draw (priority, then smaller box, then binding id), and the blend (equal
  priorities share and cover min(sum, 1); a higher one goes over the lower; the rest is
  the global cube). `reflection_probes` checks all of it without a GPU, plus the cube
  `.ktx2` (round trip, deterministic bytes, wrong face or level count, truncation), JSON
  export/import back to the same bytes, capture resampling through each face camera from
  a stretched image, the prefilter (uniform stays uniform, deterministic, level 0 kept,
  rougher levels blur) and the `.swreflection` manifest (round trip, file:line errors).
- **Renderer.** `TextureShape::Cube` textures (RGBA16F, 6 faces, 6 levels) get their own
  descriptor array (binding 7, 128 slots) apart from the 2D bindless table; the probe
  table (up to 64) lives in the frame buffer; `DrawData.reflections` packs the draw's two
  probe indices, and is 0 when the setting is off, on a capture frame, or with no probes,
  which leaves `mesh.frag` on the old path. `Renderer::requestSceneCapture` reads the HDR
  scene target back after the scene pass (before particles, exposure, bloom and AA) with
  the grid skipped and Lit forced. Cubes count under *reflection probes* in
  `--graphics-report`. The null renderer refuses cubes and captures with a reason.
- **Capture.** `ReflectionCapture` (frame-driven, six frames a probe, cancellable) draws
  only static renderers, prefilters on the CPU with `environment_filter.comp`'s
  estimator, writes each cube atomically and then the manifest; the old capture stays
  until the new one has loaded completely. Each probe's hash covers its placement and
  settings; the scene hash covers captured renderers, lights, the Environment and the
  lighting bake. `player --capture-reflections`, Window > Lighting > *Capture
  reflections* (progress and cancel), `--lighting-info` (a `reflections` section, also
  in `--json`), `--check` (fails on damaged captures, warns on missing or stale ones and
  on bad probes), `--lighting-export`/`--lighting-import` for cubes, `--view
  reflections`, the editor's *Reflection probes* view, and the selected probe's box and
  capture point in the viewport.
- **Plugin ABI** is now 9 (texture shapes, `setReflectionProbes`, `setLocalReflections`,
  scene capture).

`graphics_fixtures_render` now also captures a copy of `reflection-rooms` (two rooms
through a doorway, one probe and one dynamic mirror ball each): `--lighting-info` says
missing, then ready; capturing twice gives identical cube bytes; `--check` passes without
reflection warnings; the west cube's face means put the lamp-lit ceiling on +Y, the green
floor on -Y, the red wall on -X and the blue one on -Z; `reflection_probes false` after
capturing matches the uncaptured image exactly (RMSE 0); the capture changes the image
(RMSE over 2); the west ball reflects red and the east ball doesn't; and after moving the
west probe it's stale and left out (the ball reflects the sky again).

**Measured** on llvmpipe at 640x360 (West camera): captured against off, RMSE 13.1 with
19% of pixels changed (the ball, and the glossy walls and floor, now reflect the room
instead of the sky); the west ball's red minus green is +47 with probes and -16 without.
Two 64-pixel probes capture in 2.5 s (llvmpipe; the cost is twelve frames plus the CPU
filter) and take 0.5 MiB of GPU memory, 513 KiB on disk.

Result: `capture.py --compare` (reflection_probes on; no baseline scene has probes) found
all 56 baseline images identical (9 by `--image-diff`, RMSE 0; 47 by mean colour), so the
baseline stands. `reflection-rooms` isn't in the capture: its probes are captured by the
test.

## G08 + A03: projected decals and decal authoring

- **Contract.** `Renderer/Decals.h` holds the CPU side of every rule and
  `Shaders/decal.glsl`/`decal.frag`/`mesh.frag` the same in GLSL: the unit box projected
  along local -Z, u along +X and v down -Y, the grazing fade (full to `angle_fade`, linear
  in cosine to nothing side-on, nothing facing away), premultiplied "over" in drawing order
  and one application before lighting (`albedo = base (1 - A) + C`, in linear colour),
  receiver layers, culling against the view (camera inside a box included), and the budget
  (essential, then nearest, then order; drawn by sort order, then order). `decals` checks
  all of it without a GPU against hand-worked values, plus the Decal component's
  translation, validation, impact marks (orientation, the seed, sticking to a moving
  receiver, lifetime and fade, a destroyed or reused receiver, eviction of the oldest past
  the cap), registration and the `decals_quality` setting and presets.
- **Renderer.** A *decals* pass after the surface prepass draws each decal's box (far
  faces only, no depth test, one instanced draw) into two RGBA8 buffers (colour, and
  roughness/metallic with shared coverage); opaque surfaces read them in `mesh.frag`. The
  prepass also writes each draw's receiver layers (R8, blended draws 0). The prepass runs
  for decals even with ambient occlusion off (the AO compute pass doesn't). Decal buffers
  count under *surface buffers*; `--graphics-report` gives submitted, visible, drawn and
  over-budget counts. With `decals_quality off`, or no decals submitted, there's no decal
  pass, no buffers and (AO off) no prepass: the frame is the old one.
- **Engine and tools.** `Decal`, `DecalReceiver` and `DecalLifetime` components;
  `renderWorld` submits decals with their presented (interpolated) hierarchy transform;
  `spawnImpactDecal` and the *DecalLifetime* system (Engine/Decals.h); `player --view
  decals`, `--check` for decals; the editor's *Decals* shading view, the selected decal's
  box and projection arrow, and Alt-drop of a material or texture to place an aligned,
  undoable decal on the surface under the cursor. docs/Decals.md is the user guide.
- **Plugin ABI** is now 10 (`DrawMaterial::decalLayers`, `drawDecals`, `setDecalQuality`).

`decal-wall` now has decals (an intended baseline change, re-recorded): a blue poster under
a partly transparent yellow stripe (sort order 1), a stone patch from a material changing
roughness and metallic, a red sign parented to the swinging door's hinge whose box also
covers the wall beside the door but whose mask matches only the door's receiver layer, and
grime on the floor in a box the camera is inside. `graphics_fixtures_render` checks that
`decals_quality off` matches the scene with every decal disabled exactly (RMSE 0), that
low draws the same as high (five decals fit every budget), that the decals change the
image (RMSE over 2), the poster is blue and the stripe is on top where they overlap, the
sign reddens the door (+40 or more) but not the wall inside its box beside it (2 or
less; with `receiver_mask 255` the same region gains +94, so the region is inside the
box), the floor grime is there with the camera inside its box, `--view decals` shows its
coverage, decals off has no *decals* or *surface prepass* pass and 0 bytes of surface
buffers, and `--check` passes the scene and fails a copy with a zero-height decal.

**Measured** on llvmpipe at 640x360: decals against off, RMSE 16.0 with 28% of pixels
changed (mostly the floor grime); five decals, all visible and drawn; decal buffers
2.0 MiB at that size (two RGBA8 targets plus the R8 layer target).

Result: `capture.py --compare` found the 52 images of every other scene identical (RMSE 0
or mean colour off by 0.000) and the 4 decal-wall images changed (RMSE 16.1, 28% of
pixels at 1280x720), as intended. With `decals_quality off`, decal-wall at 1280x720 matches
the old committed reference exactly (RMSE 0). decal-wall's reference image and its
baseline.json entries were then re-recorded from that capture; nothing else was.

## Polish: normal and emissive decals, decals on skinned characters

- **Contract.** `Renderer/Decals.h` adds `kDecalNormal` and `kDecalEmissive`, the decal's
  tangent frame (`decalNormal`: the box's X made perpendicular to the surface, Y following
  the box's +Y) and normal composition (`applyDecalNormal`), mirrored in `decal.glsl`.
- **Renderer.** Normal and emissive decals don't go through the decal buffers: up to 64 a
  frame sit in a table after the frame data, and opaque shading (`mesh.glsl`) tests each
  against its own pixel, composes their normals and glow "over" in order and renormalizes
  before lighting. `--view decals` shows them in blue. No new targets, passes or memory.
- **Engine and tools.** Decal fields `normal`, `normal_texture`, `normal_strength`,
  `emissive`, `emissive_color`, `emissive_intensity`, `emissive_texture` and `joint`; a
  material's normal and emissive maps feed those channels. `decalJointMatrix` and
  `decalWorldMatrix` place a joint decal from its parent's ModelPose; `spawnImpactDecal`
  on a posed receiver rides the nearest joint. `--check` rejects a normal decal with no
  map, out-of-range strength or intensity, and a joint the parent's model lacks.

| Check | Result |
|---|---|
| `decals` (unit) | channels and their rules, the tangent frame against hand-worked normals (flat, +u, +v), composition at 0, 0.5 and 1 coverage, a joint decal following a pose that moves and turns, an unknown joint falling back to the parent, an impact on a posed character riding the nearest joint and moving with it |
| `graphics_decals_render`, decal-channels | decals off matches no decals exactly (RMSE 0); the emissive panel is +25 or more red and warm over off; the normal decal changes its box (RMSE 62.7 on Apple M2 Max) and not the wall below (0.29); the report counts both as drawn; `--check` fails a copy whose normal decal has no map |

A first version wrote normals and glow to two more decal targets; it read back wrong on
MoltenVK (below). Applying them in opaque shading needs no extra targets or passes, so
that design stayed after the real cause was found.

### Colour reads on Apple GPUs (MoltenVK)

`shadows.glsl` sampled the bindless `textures[]` array through a comparison sampler. SPIRV-Cross
then declares the whole array `depth2d` in the Metal shader, so every colour read from it in
`mesh.frag` and `particle.frag` returned the red channel in all three: material textures,
decal buffers and particle sprites came out grey on Macs (decal-wall's blue poster rendered
white). The shadow look-up now gathers the four depths with `textureGather` and blends the
comparisons bilinearly itself, which is what the comparison sampler did; the sampler and
`fog.comp`'s use of it are unchanged.

On Apple M2 Max this fixed `graphics_decals_render`, `graphics_screen_effects_render` and
`graphics_terrain_render`, which failed on master there. `graphics_occlusion_render`
(ao_intensity 0 differs by RMSE 0.02), `graphics_modern_look_render` (probe GI on the ceiling)
and `graphics_drawing_render` (occlusion culling with TAA, RMSE 0.1) fail on that Mac both
before and after, and weren't looked into here. On llvmpipe the shadow result should be the
same within filtering precision; the CI baselines will say.

Not done: joint decals are rigid (they don't bend with the skin across a joint), and
normal and emissive decals past 64 a frame draw colour only.

## Polish: texture streaming by distance

- **Contract.** `Renderer/TextureStreaming.h`: a mesh's UV density (square root of UV area
  over surface area) and bounding sphere, the per-draw level bias from tiling, scale and
  pixels per metre at the draw's nearest point, and the first level a texture needs with one
  safety level. `kStreamingDropFrames` (90) frames before levels go; they come back at once.
- **Renderer.** Mesh draws note the finest level each texture needs this frame; at the next
  frame's start each material texture's wanted first level is the larger of the quality's
  and the distance's, and the existing residency queue rebuilds it on workers.
- **Engine and tools.** Graphics setting `texture_streaming` (off by default, on in every
  preset); import key `streaming` (`false` pins a texture; `--check` rejects it on a `ui`
  texture); the Optimisation window's *Streaming* checkbox and streamed count;
  `--graphics-report` and its JSON (`texture_residency.streaming`, `streamed`).

| Check | Result |
|---|---|
| `texture_streaming` (null), `texture_streaming_vulkan` | UV density and bounding sphere of a unit cube; pixels per metre; levels for far, tiled, scaled, near, inside and UV-less draws by hand; then frames: the far texture keeps nothing until kStreamingDropFrames, then holds 32 pixels and up (level 4 of a 512), the near one level 1, a pinned one level 0; moving close brings levels back within 2 s; off restores all |
| `optimisation` | `streaming false` is written and read back; on a `ui` texture it fails on its line; `streaming maybe` fails |
| `graphics_streaming_render` (texture-streaming fixture) | after 150 frames, 1 texture streamed with it on and 0 off; less GPU memory (0.16 against 0.24 MiB on Apple M2 Max); the picture identical (RMSE 0) |

Not done: visibility (a texture behind a wall still keeps what its distance needs) and
dropping levels of textures nothing draws any more.

## G09 + G10: motion vectors and temporal anti-aliasing

- **Contract.** `Renderer/Temporal.h` holds the CPU side of every rule: the centred
  Halton(2, 3) jitter over eight frames, the jittered projection (J pixels right and down,
  depth untouched, perspective and orthographic), unjittered motion (`current - previous`
  UV), reading a raw previous frame (`previousHistoryUv`, with both jitters) and reading
  the resolved history (`resolvedHistoryUv = uv - motion`), the history reset rules in
  order (first frame, view, size, projection, camera cut, mode), and the resolve's maths
  (YCoCg, clipping along the line to the box centre, the 0.9 / 0.7 / reactive weights, the
  depth tolerance). `temporal` checks all of it against hand-worked values, including a
  camera moving 0.5 m reading exactly 12.5 pixels and a jittered sample reprojecting onto
  last frame's jittered sample.
- **Renderer.** With `anti_aliasing taa` (or the motion or reactive view), `setCamera`
  jitters the projection (culling keeps the unjittered one); each keyed draw finds its
  previous model matrix by `RenderInstanceKey`, and skinned draws are skinned a second
  time with last frame's joints; the surface prepass writes RGBA16F motion (uv motion,
  previous view distance, validity) as a third target; a *reactive mask* pass (R8, MAX
  blended) draws blended meshes' coverage and particles' change after the particles; the
  *taa* compute pass resolves into one of two RGBA16F histories (plus R32F view
  distances) and *taa resolve copy* puts it back in the scene image, so bloom and tone
  mapping read the resolved image. History images go through the render graph like any
  other image (the reads not discarded). Memory counts under *temporal history*. The
  report's `temporal` block and the `anti_aliasing` detail give the last reset and why.
  With `none` or `fxaa` there's no jitter, no prepass for it, no passes and no memory.
- **Spec note.** 13.3's formula with both jitters is right for reading a previous *raw*
  frame. TAA's history is the resolved image on the unjittered grid, so it's read at
  `uv - motion`; the first version used the jittered formula and drifted and blurred the
  checker floor (RMSE against the supersampled image 12.2, against 4.95 without TAA).
- **Engine and tools.** `anti_aliasing` accepts `taa` (presets keep FXAA);
  `Renderer::cutCamera` and `GameContext::cutCamera` (Arena calls it on the local
  player's respawn); `Renderer::temporalStats`; `player --view motion|reactive`,
  `--anti-aliasing taa`; `--image-diff --region`; the editor's *Motion vectors* and
  *Reactive mask* shading views; Arena's menu cycles none, FXAA, TAA.
  docs/TemporalAntiAliasing.md is the user guide.
- **Plugin ABI** is now 11 (`RenderBackend::cutCamera`, `temporalStats`, `DebugView`,
  `AntiAliasing::Taa`).

`graphics_temporal_render` checks, on the fixtures: the motion view reads still (127, 127,
255) across the fixed camera's floor, the bending skinned strip moves (red under 125, so
its previous pose was used), and the orbiting camera's floor isn't still; the reactive
view is over 50 on the transparent panel and 0 on the floor; TAA brings thin-geometry's
geometry (the top 42%, above the floor) closer to the 2x supersampled image than no
anti-aliasing and keeps the mean brightness within 2; two TAA runs of the moving scene
with `--fixed-step` are identical; with TAA the report shows the *motion vectors*,
*reactive mask* and *taa resolve copy* passes, temporal memory, no reset after the first
frames and every draw with a previous pose; with `none` there's no temporal pass, no
prepass (AO off) and 0 bytes.

**Measured** on llvmpipe. thin-geometry at 640x360, 10 frames, against the same view at
render scale 2, geometry region: none RMSE 4.64, TAA 3.29 (29% closer). The whole image is
further (4.95 none, 5.76 TAA): the floor's checker texture near the horizon is sharper at
the 2x reference's finer mip, and TAA's jitter softens it a little more. The orbiting
motion scene at 320x180, 40 frames: none 3.47, TAA 3.70 against its 2x render, the gap
being a moving shadow on the still floor, which has no motion of its own (a known limit).
Temporal memory is 33 bytes a pixel: 1.8 MiB at 320x180, 7.3 MiB at 640x360.

Result: `capture.py --compare` with the default settings (FXAA, so no TAA) found all 52
images identical to the baseline (RMSE 0): with TAA off nothing changed, and no baseline
entry was re-recorded.

## G11: clustered local lighting

- **Contract.** `Renderer/Clusters.h`: 32-pixel tiles and 16 logarithmic slices from the
  near plane to the scene's `cluster_far` (Environment, 250 m by default), the tile size
  doubling past a 16 MiB budget; 64 lights a cluster, packed four a word after a count
  whose top bit is the overflow flag; each cluster's view-space box grown by a pixel (TAA
  jitter) and 0.1% in depth; the sphere test; the near plane of a reverse-Z projection
  (0 for orthographic). `clusters` checks them against hand-worked values, including the
  spec's 60 x 34 x 16 grid at 1080p and every jittered pixel of sampled tiles landing in
  its box.
- **Renderer.** The light table now starts with its directional lights (a stable
  partition, so shadow assignment keeps its order). A *light clusters* compute pass (one
  thread a cluster, lights tested in table order) writes the lists after the shadow
  passes; `mesh.frag` adds the directional lights, then either its cluster's list or,
  without lists, past `cluster_far` or on overflow, every local light. One function
  shades a light for both loops, so they add the same values in the same order. Opaque
  and transparent surfaces read the same full-volume lists. Orthographic views and
  reflection captures don't cluster. Lists and GPU counters per frame in flight count
  under *light clusters*; the counters come back a frame or two late.
- **Setting and tools.** `light_culling auto|clustered|brute_force` (not a preset key;
  auto clusters from 8 point and spot lights); `cluster_far` on Environment;
  `player --view clusters` and the editor's *Light clusters* view; the report's
  `clusters` block and the setting's detail line. `brute_force` has no pass and no memory.
  The light limit stays 256. Plugin ABI 12. docs/ClusteredLighting.md is the user guide.
- **Spec note.** 15.3 suggests one workgroup a cluster; the first version did that (64
  threads, the first appending in order) and the pass took 60 ms at 720p on llvmpipe, more
  than it saved. One thread a cluster, looping over the lights in order, takes 3.5 ms and
  needs no shared memory or barriers.

New fixtures: `many-lights` (200 point and 4 spot lights, 2 shadowed, a sun, boxes, the
glass panels, `cluster_far` 40 so the far floor tests every light) and `light-overflow`
(96 lights crowding a pillar). Both are generated by Tools/generate.py and aren't in
`capture.py`'s baseline set; their check is clustered against brute force.

**Measured** on llvmpipe at 1280x720, many-lights: scene pass 168 to 178 ms brute force,
101 to 104 ms clustered, plus 3.5 ms for the lists (frame 262 ms against 201). With 4
lights (lights-overlap) the scene pass is the same either way and the lists add 2.5 ms,
which is why auto waits for 8. The lists take 64 KiB a frame in flight at 320x180, 1 MiB at 720p
and 2.1 MiB at 1080p.

Result: `capture.py --compare` with the default settings (`light_culling auto`; no baseline
scene has 8 point and spot lights, so none clusters) found every image identical to the
baseline (RMSE 0): putting directional lights first in the light table changed nothing, and
no baseline entry was re-recorded. Clustered against brute force on the baseline scenes
with lights is `graphics_clusters_render`'s job.

## A04: particles

- **Contract.** `Renderer/Particles.h`: `softParticleFade` is Effekseer's (the smaller of
  the fade in front of geometry and the near fade, clamped to 0..1, a distance of 0
  turning that fade off), `ParticleSettings` (`soft_particles`, `particle_distortion`,
  `particle_lighting simple|scene`), the batch's soft distances and distortion
  intensity, and the vertex's packed tangent. `particles` checks them by hand.
- **Soft particles.** The fade scales alpha before each blend mode uses it, so alpha,
  add, subtract and multiply all fade; solid batches don't. When the particle pass reads
  depth it keeps the scene depth read-only (sampled through a bindless slot), so solid
  parts that write depth go first in a *particles (depth writing)* pass and see-through
  parts with ZWrite stop writing it (the report says so for those parts).
  `ParticleEffect.soft_distance` overrides an effect's distance, 0 turns it off.
- **Heat haze.** Effekseer's BackDistortion: the texture's red and green scaled by the
  vertex colour and intensity, in metres along the particle's tangent and binormal,
  projected to the screen. It reads a *particle background copy* of the scene taken just
  before particles (two bindless slots, retired like the AO targets, freed with the
  setting off). Look-ups are bounded to 0.1 of the screen, and one that lands off the
  image or on something nearer than the particle uses the undisplaced pixel, so nothing
  in front bleeds into the haze. It counts as coverage in the reactive mask.
- **Scene lighting.** Lit parts take every directional light, the point and spot lights
  of their pixel's cluster (every light without lists or on overflow) and hemisphere
  ambient, with `mesh.frag`'s range falloff; no shadows. The normal faces the camera, so
  the side you see is lit (Effekseer's back-face flip lit billboards from behind).
- **Sorting.** Each effect is a group whose batches never merge with another's; groups
  draw back to front by the middle of their bounds, or each batch by its own with
  `sorting parts`, ties kept in the made order.
- **Tools.** `player --effect-info [--json]` lists each node's parts as supported,
  approximated or unsupported with the setting that turns it off; `--check` warns per
  unsupported node. The report's `particles` block and effective-settings rows; heat
  haze's copy counts under *particles* memory. Plugin ABI 13.

New fixtures (all generated by Tools/generate.py, Effekseer files written directly):
`particles-soft` and `particles-soft-empty` (four puffs sunk into the floor in each blend
mode, and one 1.3 m from the camera), `particles-distortion` (a haze in front of a
checker wall, a red post between them) and `particles-lit` (smoke between a red and a
blue lamp). `effects/upstream/distortion.efk` is Effekseer's own distortion sample (MIT),
used for the support report. None are in `capture.py`'s baseline set.

**Measured** on llvmpipe at 640x360 (`graphics_particles_render`): at the floor the soft
puffs differ from no particles by under 30% of what the hard edges do in every blend
mode; the haze changes the wall behind it by RMSE 5 or more while the post in front stays
exactly the same, and right beside the post the haze's red over green is 1 level (21 with
the depth rejection taken out).

Result: `capture.py --compare` with the default settings found every image identical to
the baseline (RMSE 0): no baseline scene has particles, and no baseline entry was
re-recorded.

## A05 + A06: colour grading, exposure and fog

- **Contract.** `Renderer/PostProcess.h`: Bradford white balance (`whiteBalanceMatrix`,
  D65 the identity, cone gains limited to 4x), `.cube` parsing and writing (17, 33, 65;
  domains; 1D refused) with `sampleLut` the reference for the shader's look-up and
  `lutTexture` resampling other domains onto 0..1, the histogram's bins and metering
  weights, `meteredExposure` and `adaptExposure`, height fog's optical depth and
  `analyticFog`, Henyey-Greenstein, segment composition and the froxel grid.
  `postprocess` checks them by hand (white balance on known illuminants, an identity LUT
  round trip, height-fog integrals against numeric ones, composition in any split).
- **Profiles and volumes.** `Engine/PostProcess.h`: the `.swpostprocess` schema, strict
  parsing with parents (depth 8, loops refused), `PostProcessLibrary` (half-second
  reload), `PostProcessVolume` blending (priority order, equal priorities by weight,
  continuous keys lerped, discrete keys from the heaviest setter covering half, LUT
  layers, two at most). `updatePostProcess` runs after the camera in the player and the
  editor; base values are the Environment's exposure and bloom, so a scene without
  volumes renders exactly as before.
- **Exposure.** `exposure histogram` (16x16 groups, shared bins, every other pixel) and
  `exposure adapt` (one thread: percentiles, target, adaptation, and a copy for the CPU)
  run before bloom on a persistent state buffer; tonemap reads its exposure directly, so
  the screenshot frame uses the exposure metered from it. Off, the buffers are freed.
- **Grading.** In tonemap: bloom mix, white balance, exposure, curve, then up to two LUTs
  blended by weight (sRGB-encoded or linear). Skipped in debug views.
- **Fog.** `fog volume` (one thread per tile, front to back) fills froxels before the
  scene; `mesh.frag`, `sky.frag` and `particle.frag` fog each surface. Without an
  environment map, the background is drawn by the sky pass when fogged, so it fogs too.
  Debug view 12 (`--view fog`) shows transmittance.
- **Tools.** `player --postprocess-schema`, `--postprocess-info [--json]`,
  `--lut-export-neutral`, `--check` (volumes and every profile and its LUT); the report's
  `postprocess` block, the three effective-settings rows, *fog* and *exposure* memory;
  editor Create > Postprocess volume, profile picker and box. Plugin ABI 14.

New fixtures (generated by Tools/generate.py): `postprocess-fog` and `postprocess-fog-none`
(pillars down an avenue to 150 m, an orange lamp 12 m out), `postprocess-grade`,
`postprocess-neutral` and `postprocess-chart` (a ramp and six swatches), and
`postprocess-dark`, `postprocess-bright` and their `-manual` twins (one room lit 32x
apart). None are in `capture.py`'s baseline set.

**Measured** on llvmpipe at 640x360 (`graphics_postprocess_render`): `fog_quality off`,
`color_grading false` and `auto_exposure false` each render exactly the scene without its
volume (RMSE 0), with no pass and no memory for them. Fog changes the far floor by RMSE 66
and the floor a few metres away by 33; froxel and analytic fog differ by 1.2 there, while
around the lamp the volume is 11 levels warmer (red over blue) than analytic fog. The
neutral profile differs from none by RMSE 0.003. Auto exposure brings the two rooms from
a mean luma of 20 and 171 to 65 and 66, and the warm grade moves a grey ramp from
101, 101, 101 to 122, 106, 77.

Result: `capture.py --compare` with the default settings found every baseline image identical
(RMSE 0): no baseline scene has a PostProcessVolume, and no baseline entry was
re-recorded.

## A07 + A08 + A09: clearcoat, glass, skin and hair cards

- **Contract.** `Renderer/Shading.h`: the coat's Schlick split and base weight, dielectric
  Fresnel (total internal reflection included), Snell refraction, absorption from
  `attenuation_color` and `attenuation_distance`, anisotropic GGX (D, Smith lambda,
  the specular), the skin kernel, its projected radius and taps per quality. `shading`
  checks them: coat 0 is the identity, a full coat never adds energy in a white furnace
  and loses at most 15%, Fresnel at normal and grazing incidence, Snell's law, the
  anisotropic D normalized and equal to the isotropic one at 0, albedo at most one.
- **Materials.** `family` and the clearcoat, transmission, skin and hair groups, the
  `clearcoat`, `clearcoat_normal` and `transmission` slots; `--check` warns about another
  family's values, blending on glass, `transmission 0`, solid double-sided glass and
  glTF clearcoat or transmission it can't import. `materials` checks each family's
  feature, what it draws as on each setting, and the warnings.
- **Frame.** The scene splits only when glass or skin is drawn: *scene* (opaque), then
  *skin*, *skin blur across*, *skin blur down* and *skin composite* inside the skin's
  rectangle, then *transmission background copy* (with mips), then *scene (see-through)*
  for blended surfaces and glass. Without them the graph is the one before. The copy
  and skin targets are made on first need and freed 300 frames after the last; their
  pipelines are compiled on first need too. Plugin ABI 15.
- **Tools.** `--material-info`'s `shading` block, `--view transmission` and `--view
  shading` (and the editor's views), the report's `shading` block and *transmission* and
  *skin* memory, the Material window grouped by family.

New fixtures (generated by Tools/generate.py): `shading-coat`, `shading-coat-plain` and
`shading-coat-zero` (three red spheres), `shading-glass` and `shading-glass-none` (thin,
solid and frosted glass in front of a checker wall and a blue box), `shading-skin` and
`shading-skin-flat` (two head-sized spheres lit from the side) and `shading-hair`
(three alpha-tested cards). None are in `capture.py`'s baseline set.

**Measured** on llvmpipe at 640x360 (`graphics_shading_render`): `clearcoat 0` and
`clearcoat false` each render exactly the uncoated scene (RMSE 0); the coat changes its
sphere by RMSE 8.3 and its neighbours by 0. Solid glass on medium differs from thin
glass by RMSE 55 where it bends the wall and box behind it, leaves the wall away from it
unchanged (0), and the transmission view marks it green (on screen). `skin_quality off`
renders exactly `skin_strength 0` (RMSE 0); diffusion changes the sphere by 1.6 (a
reddened, softer terminator) and the sky by 0, and its mean brightness stays within 6 levels.
`hair_quality high` changes the cards by 1.6. With each setting off the report shows no
pass and 0 bytes; on, skin at 320x180 holds 1,152,000 bytes (20 a pixel). A scene with
none of these materials has no split pass and no memory, whatever the settings.
Compiling the glass and skin pipelines on first need saves about 2 s at start-up on
llvmpipe. The larger mesh shader still costs about 1 s there: a 10-frame fixture run
takes 4.9 to 5.3 s against 3.8 to 4.2 s before this batch. The 40 fixture scenes made
`graphics_fixtures_render` take about 530 s alone, so its timeout is now 900 s.

Result: `capture.py --compare` with the default settings found every baseline image identical
(RMSE 0): no baseline scene uses these families, and no baseline entry was re-recorded.

## G12: batching, occlusion culling, indirect draws and the pipeline cache

- **Contract.** `Renderer/Culling.h` defines:
  - the depth pyramid's reduction (the farthest depth of each texel's pixels, with odd
    sizes rounded up);
  - the screen rectangle of a bounding sphere's cube, with a pixel's margin;
  - the level picked;
  - the occlusion test.

  `culling` checks:
  - odd sizes;
  - a one-pixel sky gap reaching every level;
  - near-plane and behind-camera bounds always being drawn;
  - 300 random walls with gaps against a brute-force reference.
- **Frame.** With `occlusion_culling on` and a prepass, an *occlusion culling* compute pass
  runs between the prepass (and AO) and the scene. Without either, the graph is the one
  before. Plugin ABI 16.
- **Tools.**
  - The report's `drawing` block: objects, calls, instanced, whether culling ran and why
    not, tested and occluded, pyramid bytes, and the pipeline cache.
  - *Hzb* memory.
  - *Effective* rows for `instancing` and `occlusion_culling`.
  - `player --no-pipeline-cache` and `--clear-pipeline-cache`.

New fixture (generated by Tools/generate.py): `crowded-city`. It has 12 walled yards of
props along an avenue, with gaps toward the street; sky over and between the buildings;
masked hedges; glass panels; and a tower behind the camera whose shadow falls in view. It's
viewed from the street and from overhead. It isn't in `capture.py`'s baseline set.

**Measured** on llvmpipe (`graphics_drawing_render`):

- The crowded city renders exactly the same picture (RMSE 0) in every combination of
  instancing and occlusion culling. That holds with ambient occlusion and with TAA, at
  640x360 and at the odd 643x359, and from overhead. `dense-occluder` and `transparency`
  match too.
- At 640x360, with ambient occlusion medium, the report shows 6949 objects in 154 calls,
  with 1497 of 1592 tested draws occluded and a pyramid of 2.7 MB.
- With both settings off, it shows one call per object, 0 bytes and no pass.
- Without a prepass, culling says why it didn't run and adds neither a prepass nor a
  culling pass.

docs/Drawing.md has the frame timings.

While building the batch, the crowded city caught two bugs that `dense-occluder` hadn't:

- The pyramid asked for more mip levels than Vulkan allows for its size.
- `textureSize` with a level that differs between threads returned one level's size for
  all of them on lavapipe.

Both made coarse levels read the wrong texels, so far-off masked hedges and a cutout panel
were culled. The pyramid is now a power of two on each side, and `cull.comp` works out each
level's size itself.

Result: `capture.py --compare` with the default settings found every baseline image
identical (RMSE 0).

## G13 + A10: presets, memory budget, combat load and packaging

The last batch of the graphics overhaul. It checks that everything works together, in a
packaged game, at shooter scale.

- **Memory budget.** New setting `graphics_memory_budget_mb` (0 = off, the default;
  docs/GraphicsBudget.md).
  - Over budget, effects are turned down one step a frame, in a fixed order: TAA's history
    first, then skin, glass, fog, AO, reflection probes, the depth pyramid and bloom.
  - Only effects holding memory are turned down.
  - The player's settings stay theirs: each step shows as a fallback with its reason.
  - `graphics_test` checks the order, the skipping and the setting's range.
  - The report has a `memory_budget` block.
- **Presets** are measured below and fit the memory targets in section 17.3 of the spec, so
  they are unchanged.
  - `player --graphics-preset low|medium|high|ultra` picks a preset for one run.
  - `--graphics-set` changes single settings on top of it.
- **Combat load.** New fixtures `combat-1v1`, `combat-6v6`, `combat-16v16` and
  `combat-32v32`, generated by Tools/generate.py. Each side has animated skinned actors with
  rifles. Every actor has a muzzle effect and two impact decals on the cover. There are 8
  lamps, and the sun casts every shadow.
- **Packaging.** `graphics_package_render`:
  - bakes lighting and captures reflections in a copy of the fixtures, then packages it
    through the real CLI;
  - renders 9 scenes from the packaged game: baked lighting, reflection probes, layered
    materials, grading with a LUT, lit particles, decals, glass, skin and 6v6 combat;
  - each must match the project's render exactly (RMSE 0);
  - the package must be byte-for-byte unchanged after playing: no first-launch bake,
    compression or cache.

**Measured** on llvmpipe, 8-second benchmarks, run one at a time. Low is at 1280x720;
Medium and High are at 1920x1080. "Optional" is what the budget counts; "GPU" is all GPU
memory.

| Preset | Scene | Objects / calls | Frame | 1% low | Optional | GPU |
| --- | --- | --- | --- | --- | --- | --- |
| Low | 1v1 | 191 / 101 | 61.6 ms | 9.6 fps | 11.3 MiB | 74.7 MiB |
| Low | 32v32 | 990 / 296 | 71.6 ms | 10.8 fps | 11.3 MiB | 74.7 MiB |
| Medium | 1v1 | 191 / 101 | 244 ms | 3.6 fps | 38.8 MiB | 217 MiB |
| Medium | 32v32 | 990 / 296 | 289 ms | 3.0 fps | 38.8 MiB | 217 MiB |
| High | 1v1 | 191 / 101 | 386 ms | 2.2 fps | 52.2 MiB | 238 MiB |
| High | 32v32 | 990 / 304 | 426 ms | 1.7 fps | 52.2 MiB | 238 MiB |

The 6v6 and 16v16 rows fall between these. Going from 1v1 to 32v32 (5x the objects)
costs 10 to 18% more frame time on every preset: instancing keeps calls to about a third
of objects. Optional effects stay within the targets: Low 11.3 of 32 MiB at 720p, Medium
38.8 of 128 MiB and High 52.2 of 256 MiB at 1080p.

llvmpipe renders on the CPU, so these frame times only say how cost scales. They are not
what a GPU would do. The same runs on real hardware are still to be done; the protocol is
the one in section 6.9 of docs/Graphics/06-Verification.md.

### What the overhaul delivers

| Batch | What it added | Switch it off with | PR |
| --- | --- | --- | --- |
| G00 | Fixtures, baseline, `capture.py`, `--graphics-report` | n/a | #32 |
| A00 + G01 | One settings table for files, menus, CLI and editor; FXAA; bloom quality | `anti_aliasing none`, `bloom_quality off` | #33 |
| G02 + A01 | Per-slot texture bindings (UVs, samplers, transforms); texture residency | `texture_quality` | #34 |
| A02 | `.swmaterial` assets, instances, detail and second layers, foliage | `material_quality low` | #35 |
| G03 + G04 | Depth/normal prepass; SSAO | `ambient_occlusion off` | #36 |
| G05 + G06 | Baked lightmaps and probe volumes | `baked_lighting false` | #37 |
| G07 | Local reflection probes | `reflection_probes false` | #38 |
| G08 + A03 | Projected decals | `decals_quality off` | #39 |
| G09 + G10 | Motion vectors; TAA | `anti_aliasing fxaa` | #40 |
| G11 | Clustered local lighting | `light_culling brute_force` | #41 |
| A04 | Soft, distorting and lit particles | `soft_particles`, `particle_distortion`, `particle_lighting` | #42 |
| A05 + A06 | White balance, LUTs, auto exposure, height and froxel fog | `color_grading`, `auto_exposure`, `fog_quality off` | #43 |
| A07 to A09 | Clearcoat, glass, skin, hair cards | `clearcoat`, `transmission_quality`, `skin_quality`, `hair_quality` | #44 |
| G12 | Instancing, occlusion culling, indirect draws, pipeline cache | `instancing`, `occlusion_culling`, `--no-pipeline-cache` | #45 |
| G13 + A10 | Memory budget, preset flag, combat load, packaged verification | `graphics_memory_budget_mb 0` | this |

No batch needs an upscaler, and none uses Lumen- or Nanite-style systems.

## V1 to V4: screen effects

Contact shadows (V4), screen-space reflections (V1), motion blur (V3) and depth of field
(V2), each switchable off: `contact_shadows off`, `reflections_quality off`,
`motion_blur 0`, `depth_of_field false`.

- **Contract.** `Renderer/ContactShadows.h`, `ScreenReflections.h`, `MotionBlur.h` and
  `DepthOfField.h` hold the constants and the CPU twins of the shaders (`ScreenEffects.cpp`).
  `screen_effects_test` ray-traces boxes into a reverse-Z depth buffer and checks them:
  a box shadows the floor behind it towards the sun and nothing in front; reflections hit
  a wall at the right place, miss the sky, fade with roughness and confidence; motion blur
  is zero for still pixels, capped, and scales with the setting; the circle of confusion
  is zero in the sharp range, grows past it and reaches `dof_blur`.
- **Frame.** Contact shadows and reflections need the surface prepass (on whenever either
  is, or depth of field). The new passes are *contact shadows* and *screen reflections*
  after AO, *reflection history copy* after particles, *motion blur* and *motion blur
  copy* after the TAA resolve, and *depth of field downsample*, *gather* and *composite*
  before exposure. Each target is made only while its effect runs, and freed once the
  frames using it finish after it's switched off. Plugin ABI 24; `FrameData` is 496 bytes.
- **Tools.** `--view contact_shadows` and `--view screen_reflections` (and the editor's
  views), the report's four setting rows with fallback reasons and four memory
  categories, the Graphics preferences in the editor, the depth of field fields in the
  Post-process window, and a `--check` error for a focus distance nearer than a camera's
  near plane. The memory budget can turn reflections, contact shadows and depth of
  field off (docs/GraphicsBudget.md).

New fixtures (written by hand): `contact-shadows` (a fence and cubes on a floor),
`ssr-floor` (red, green and blue pillars on a metallic floor, glossy on the left, rough
on the right), `motion-blur` (a cube spinning at 720 degrees a second) and
`postprocess-dof` / `postprocess-dof-none` (posts at 2, 10 and 40 m, focus 10 m). None
are in `capture.py`'s baseline set.

**Measured** on llvmpipe at 320x180 (`graphics_screen_effects_render`), every effect off
renders exactly the scene without the setting (RMSE 0) and two `--fixed-step` runs with
it on render the same pixels:

- Contact shadows change 1.0% of the image (RMSE 6.8), only darkening; 57,600 bytes.
  Without sun shadows they stay off with a reason and the image is unchanged.
- Reflections (high, 64 steps) redden the glossy floor under the red pillar from a mean
  red of 100 to 149 (RMSE 49 there) and leave the rough half alone (RMSE 0.06). A wall
  whose reflection is off screen keeps its probe's (RMSE 0.03); 277,248 bytes.
- Motion blur 1 smears the cube's edges (1.5% of its region changed, RMSE 2.8) and
  leaves the still floor (RMSE 0.02); 460,800 bytes. Without TAA it stays at 0 with a
  reason and no memory.
- Depth of field leaves the post in focus within RMSE 0.9 and blurs the far post (RMSE
  2.6) and the near one (RMSE 2.2); 235,520 bytes.

Frame times weren't measured on a real GPU. `graphics_fixtures_render` now renders the
five new scenes too, about 860 s alone, so its timeout is 1200 s.

Result: `capture.py --compare` with the default settings found every baseline image
identical (RMSE 0): every new setting defaults to off, and no baseline entry was re-recorded.

Not done: the memory budget has no step for motion blur (it's a number, not a
level), near-field depth of field doesn't spread over sharp things behind it, and
reflections have no ray jitter. The GPU checks are one file,
`Tests/GraphicsScreenEffectsCheck.cmake`, rather than additions to the temporal and
post-process checks.

## W1a: heightmap terrain

Heightmap terrain (docs/Terrain.md): a `.swterrain` header and its `.r16` heights, a
`Terrain` component, a Jolt height field collider, navigation input and the editor's
Terrain window. It is switchable off the way any component is: a level without a
`Terrain` draws, collides and navigates exactly as before, and `visible false` stops one
drawing.

- **Contract.** `Assets/TerrainData.h` holds the format, sampling, chunk meshes, brushes
  and undo records. The `terrain` unit test covers every parse error's line, heights
  between and beyond points, chunk counts and levels, skirts, brushes changing only
  inside their radius, undo restoring the exact bytes, and `.r16` and PNG reading.
- **Frame.** No new pass: each chunk is one `drawMesh` with two simpler levels picked by
  the renderer's own LOD rule, so terrains are culled, batched and shadowed like models.
- **Tools.** Window > Terrain (create, sculpt, import, save, one undo journal with the
  scene), `player --terrain-info` and `--terrain-import`, a `terrain` row in
  `--graphics-report`, and `--check` rules for missing or short heights, bad headers,
  unloaded materials, rotated or scaled terrains and non-static Terrain colliders.

New fixtures (generated by `Tests/fixtures/graphics/Tools/terrain.py`): `terrain-hills`
and `terrain-hills-sky` (the same 257-point hills under a magenta sky). Neither is in
`capture.py`'s baseline set.

**Measured** on llvmpipe at 320x180 (`graphics_terrain_render`): two `--fixed-step` runs
render the same pixels; grey and magenta skies match below the horizon (max channel
difference 19 with `--lod-colors`), so no crack shows the sky; with the skirts' drop set
to 0 as a sabotage check the same comparison fails (max difference 111). The report
counts 16 chunks, 14 drawn at a simpler level, 29,184 of 147,456 full-detail triangles;
`lod_error_pixels 0` draws none at a simpler level. `physics`: spheres rest on flat and
sloped terrain within 2.1 cm (Jolt's 2 cm penetration slop). `navigation`: a path goes
round a steep ridge. `terrain_flow`: Reactor Run's training level with a terrain passes
`--check` and plays through its whole-run flow.

Frame times weren't measured on a real GPU.

Not done: painted layers (W1b), holes, rotated or scaled terrains and streaming past
2049 points. Deviations from the plan: chunk detail uses the renderer's existing
screen-error LOD rule rather than a separate distance table (the switch distances in
docs/Terrain.md come from it); Jolt's padding samples are "no collision" rather than the
edge height, so nothing collides past the edge; texture coordinates are terrain-space
metres over `uv_metres`.

## W1b: painted terrain layers

Up to four materials painted onto a terrain (`swterrain 2`, docs/Terrain.md), blended per
pixel by an RGBA8 weights image, with `terrain_quality low` or `high`. A terrain with one
material (version 1) draws exactly as in W1a: it never enters the new family, so nothing
changes for it at either quality.

- **Contract.** `Assets/TerrainData.h`: the version 2 format, weights normalising (each
  point sums to 255), the Paint brush, adding and removing layers, chunk layer masks and
  undo records. The `terrain` unit test's `layers` part covers them, and the store-only
  PNG writer (`encodePngRgba8`) round-trips through the decoder.
- **Frame.** No new pass and no new target. Painted chunks draw in shading family
  `terrain` (`ShadingFamily::Terrain`, `MaterialFamily::Terrain`): their `ShadingData`
  points at a `TerrainShadingData` entry (240 bytes) in a per-frame table, like probes and
  layers. `mesh.glsl` reads the weights, skips layers the chunk's mask leaves out and
  those under 1% at the pixel, and blends colour, roughness, metallic and normals. Low
  keeps the two heaviest and no normal maps. Plugin ABI 25.
- **Tools.** The Terrain window's Paint section (layer picker, Paint brush, Add layer,
  Remove), `terrain_quality` in the graphics settings (presets: Low and Medium low), its
  report row and the report's painted draws and layers sampled, `--view shading`
  showing each layer's share, `--terrain-info` listing layers and their shares, and
  `--check` rules for missing or wrong-sized weights and unloaded layer materials.

New fixture (generated by `Tests/fixtures/graphics/Tools/terrain.py`): `terrain-layers`,
65 points 2 m apart, one layer per quadrant (red, green, blue, yellow flat materials in
`materials/terrain/`) and all four mixed in a disc at the centre, seen from above. Not in
`capture.py`'s baseline set.

**Measured** on llvmpipe at 320x180 (`graphics_terrain_render`): two `--fixed-step` runs
render the same pixels; the quadrants' mean colours are red (233, 115, 102), green (150,
215, 138), blue (108, 129, 221) and yellow (223, 218, 143); `terrain_quality low` against
high differs by at most 1 outside the centre (RMSE 0.05) and by up to 59 inside the
four-layer disc (RMSE 11.6, 22% of its rectangle changed); the report counts one painted
draw sampling four layers.

Frame times weren't measured on a real GPU.

Not done: no blending by height between layers, no per-layer detail maps, and at most four
layers (triplanar layers came later, in
[Polish: triplanar terrain layers](#polish-triplanar-terrain-layers)). The weights PNG is written without compression (exact and simple; about 1 MB for 513 points,
16 MB for 2049). The layer textures read through each material's base colour sampler,
for all three of its maps.

## W2a: foliage

Tens of thousands of small meshes from one `.swfoliage` asset and a `Foliage` component
(docs/Foliage.md), drawn in 16 m cells with distance, fade, density and wind. A level
without a Foliage draws exactly as before, and `foliage_density 0` draws none and makes no
draw calls: the picture matches the same scene without the component, pixel for pixel.

- **Contract.** `Assets/FoliageData.h`: the header format and its errors, the 24-byte
  instances, sorting into cells, the fixed random number per instance, density and fade.
  The `foliage` unit test covers them; `foliage_check` puts the meadow in Reactor Run's
  training level and checks `--check` and `--asset-dependencies`, then that `--check`
  catches a 25-byte instances file, a type the header doesn't have and a missing model.
- **Frame.** No new pass and no new target. `Renderer::drawMeshInstances` works the
  material out once and writes each instance straight into the frame's draw table, so
  instances batch (G12), cull, cast shadows and keep TAA history like other draws, each
  under its own key. `DrawMaterial::wind` sways vertices in `mesh.vert` and `shadow.vert`
  (the depth prepass uses `mesh.vert`), with last frame's time for motion vectors.
  `DrawData` grew to 552 bytes (`wind`, `windPhase`, `previousWindPhase`). Plugin ABI 26.
- **Tools.** The Foliage component in the inspector (asset picker), `foliage_density`
  and `foliage_distance` in the graphics settings (Low 0.4, Medium 0.7 density), a foliage
  line and object in the graphics report, `player --foliage-info` and the `--check` rules.

New fixtures (generated by `Tests/fixtures/graphics/Tools/foliage.py`): `foliage-meadow`
(20,000 tufts and pebbles over 120 m, seen from a low camera), `foliage-meadow-still` (wind
0) and `foliage-meadow-none` (no Foliage). Not in `capture.py`'s baseline set.

**Measured** on llvmpipe at 320x180 (`graphics_foliage_render`, 4 cores): of the 20,000
instances, 8,125 in range and view were drawn from 48 of 92 cells in range, in 4
`drawMeshInstances` calls and 75 GPU draw calls for the whole frame; two `--fixed-step`
runs render the same pixels; density 0 matches the meadow without foliage exactly. With
wind 0 and no anti-aliasing, frames 30 and 31 are identical; with TAA they differ by RMSE
2.0 (1.4% of pixels, at blade edges: TAA's jitter), with every draw keeping its history.
The swaying meadow under TAA differs between those frames by RMSE 1.7. Submitting the
8,125 instances took 1.0 to 1.6 ms of CPU in a Release build (`graphics_foliage_timing`,
under 2 ms).

Frame times weren't measured on a real GPU.

Not done: painting in the editor (W2b), per-instance fade distance (a 16 m cell thins out
as one), baked probe lighting for instances, skinned meshes in foliage models, gusts. The
submission runs on one thread: shared across the job system it was slower on the 4-core
test machine with llvmpipe busy on the other cores.

## W2b: foliage painting

The editor's Window > Foliage (docs/Foliage.md, "Painting"): create a foliage asset, add and
tune types, Paint and Erase brushes with a density, one undo step per stroke in the shared
journal, and instances re-dropped when terrain is sculpted under them. Nothing changes at
run time: a painted foliage draws exactly as W2a, and a level without one is untouched.

- **Contract.** `Assets/FoliageData.h`: `swfoliage 2` (per-type `max_slope`, `scale_min`,
  `scale_max`), `scatterFoliage`, `eraseFoliage`, `redropFoliage`, `FoliageEdit` with
  `makeFoliageEdit` and `applyFoliageEdit`, and a total sort order with `renumberFoliage`
  so the editor's instances are what the saved file reads back as. The `foliage` unit test's
  `version2`, `scatter`, `erase`, `undo` and `redrop` parts cover them: the same seed gives
  the same instances, density 2 in a 10 m circle adds 628 within 10%, 60-degree ground is
  skipped at max slope 45 and painted at 70, erase leaves other types alone, undo and redo
  of paint then erase give back each state exactly.
- **Editor.** `FoliagePanel.cpp`; strokes drop instances through a physics copy of the
  scene (`PhysicsWorld::raycast` straight down). `UndoKind::Foliage` beside terrain strokes.
  Save scene saves foliage too.
- **Smoke test.** `foliage_paint_editor`: `editor --foliage-stroke` on a flat collider
  painted 143 instances in three 4 m dabs at 2 per square metre, erased 23, and every undo,
  redo and the save agreed; `--foliage-info` reads the 143 back.

Not done: removing types, painting several types at once, a brush that follows colliders
moved since the stroke began, and an editor test of the terrain re-drop (the rule itself is
unit tested).

## W3: water

Water is a material family (docs/Water.md): a see-through surface drawn in the glass pass
over the copy of the scene, reading the scene's depth behind it for its colour, clarity
and shoreline foam, rippled by a normal map drifting with the frame clock, reflecting with
F0 0.02. A scene without water is untouched; `transmission_quality off` draws a blended
stand-in with no pass and no memory.

- **Contract.** `family water` and its eight values (`water_*`, `texture water_normal`) in
  `Assets/Material.h`, the `water` group refused on other families; `ShadingFamily::Water`
  and `MaterialShading`'s water fields in `Renderer/Shading.h`; `water_quality` low/high in
  the graphics settings. The `materials` unit test parses, inherits and refuses the values
  and checks the draw material the renderer gets.
- **Built in.** The `water` material (with its `water-ripples` map) and the editor's
  Hierarchy Create > Water plane.
- **GPU check.** `graphics_shading_render`, scene `shading-water` (Tools/water.py): the
  deep area is closer to `water_deep_color` and the shallow one to `water_shallow_color`;
  the shoreline strip is brighter than open water (221 vs 185 levels) and not on low (192);
  around the post's waterline the rippled water differs 3.8 RMSE from water without ripples
  (8.9 with the nearer-surface guard taken out); two fixed-step runs are identical; low
  differs; the built-in material draws; with transmission off there's no pass or memory and
  one stand-in draw, and `--check` warns about it.

Deviations from the plan: the plan made water in view run the surface prepass for the
depth behind it; the see-through pass already has the scene's depth bound read-only and
sampled (glass reads it for its foreground guard), so no prepass is forced. The built-in
material is named `water`, not `builtin:materials/water.swmaterial`: a name with an
extension is a Content file to the asset graph, so the built-in follows the built-in
meshes' naming. Water isn't in screen-space reflections, which only opaque surfaces have.

Not done (as planned): waves that move the mesh, buoyancy, swimming, an underwater view,
waterfalls.

## W4a: material graphs

A material can be built from a node graph (docs/MaterialGraph.md): a `.swmatgraph` compiles
to one GLSL function spliced into the scene's fragment shader at `@material_graph`, compiled
to SPIR-V with glslangValidator and kept in `Saved/Cache/Shaders/<hash>.spv`. A `.swmaterial`
draws with one through `graph` and changes its params with `graph_param`.

- **Contract.** `Assets/MaterialGraph.h` (format, 26 node types, checks, GLSL) and
  `Assets/ShaderCompiler.h` (compiling and the cache); `Renderer::createSurfaceShader` and
  `MaterialGraphShading` in `Renderer/Shading.h`; `GraphShadingData` in a per-frame table
  like terrain's, pointed at by `ShadingData::graph`; the Vulkan renderer's graph
  pipelines (solid, mesh and depth EQUAL variants, built as needed). The `material_graphs`
  graphics setting turns it off.
- **Unit test.** `material_graph`: parse and write, every check (each naming its node),
  generated GLSL, cache names, the `.swmaterial` records and inheritance, and loading
  through an AssetFolder on the null renderer, including a broken graph and a hot reload.
- **GPU check.** `graphics_material_graph_render`: a graph recomputing `plain.swmaterial`'s
  values draws the same picture (RMSE 0.0012, one pixel one level apart); with
  `material_graphs false` the lava scene is identical to its plain material (RMSE 0); the
  lava glow changes the box by 26 RMSE and `graph_param glow 0 0 0` takes it away; two
  fixed-step runs are identical; the report counts two graph draws, and none when off.
- **Tools.** `--material-graph [--dump]`, `--material-graph-schema` (docs/MaterialGraphNodes.md),
  `--check` compiling every graph and counting graphs per scene (warning past 64), the
  graph's compiled shader as a required asset (so the cook refuses a stale one), and the
  packager shipping `Saved/Cache/Shaders`. The Material window has a Graph field (a drop
  target for the Content browser's new material graph tiles) with each param's value.

Deviations from the plan: the plan spliced the graph into a preprocessed copy of
`mesh.glsl`; the generated shader instead defines `MATERIAL_GRAPH` and includes `mesh.glsl`,
which declares the graph function and calls it at `@material_graph`, so there's one copy of
the scene shader to maintain. Per the decision taken before starting, there's no fixed graph
cap: a level builds only its own graphs while it loads, and `--check` and the report count
them, with a warning past 64.

Not done: graphs on families other than standard; graph normals and opacity in the depth
prepass, shadows and screen-space effects (they see the material's own); vertex offsets.

## W4b: the material graph editor

Window > Material graph (docs/MaterialGraph.md#the-editor): a node editor on imgui-node-editor
like the Circuits window, with a Surface node for the outputs, numbers on unwired inputs,
problems shown on their node, a background compile half a second after the last edit that keeps
the last working shader, a preview sphere in the viewport, undo and redo, and saving with
`# layout` lines. Opened from the Window menu, a double-click in Content, or the Material
window's Edit graph button.

| Check | Result |
|---|---|
| `material_graph_editor` (`editor --material-graph-test`) | adds a constant wired to roughness, the background compile makes a new shader, an unwired `add` shows its problem on that node and leaves the shader alone, undo removes it, the saved file is canonical with the node, its output and its layout line, `player --material-graph` accepts it, and the preview sphere draws with the graph (1 or more graph draws in a scene with none) |
| Screenshot (Xvfb, the lava graph) | the window lists the graph, "Read from the cache in 1 ms", the glow param and no problems; every node and wire of the lava graph is drawn |

Switchable off: the window does nothing until opened; the preview sphere has its own checkbox and
isn't drawn while looking through the scene camera; with `material_graphs false` it draws plain.

Not done: the preview is a sphere in the viewport rather than its own picture (the renderer
draws one view per frame; asked Yianni which they prefer). Copy and paste came later
([Polish](#polish-motion-blur-in-play-material-copy-and-paste-material-window-undo-and-preview)).

## Polish: motion blur in Play, material copy and paste, Material window undo and preview

- **Motion blur in Play only.** `Renderer::setScenePlaying` is set by the editor from Play;
  while it's false motion blur is skipped, the report says it's *paused*, and the
  picture is exactly `motion_blur 0`. `player --editing` renders that way.
- **Material graph copy and paste.** `copyMaterialGraphNodes` and `pasteMaterialGraphNodes`
  (Assets) behind Ctrl+C, Ctrl+V and Ctrl+D in the graph window; the clipboard holds
  `.swmatgraph` text.
- **Material window.** Every save is a step on the editor's undo journal, and a preview sphere
  draws the material in the viewport (a checkbox, and a button to bring it in front of the
  camera).

| Test | What it proves |
|---|---|
| `graphics_screen_effects_render`, motion blur | `--editing` with `motion_blur 1` matches `motion_blur 0` exactly, the report has no motion blur pass and says *paused* |
| `material_graph` | a copy keeps its inner links and drops outer ones, reads back as text, pastes as `glow2`/`hot2` with links following and the original untouched, and the result compiles with one problem, on the node whose input was left behind |
| `material_graph_editor` | the Material window's save is undone by the editor's undo and the preview sphere draws |

## Polish: circuits read and set materials

A `Material` pin type (a quoted `.swmaterial` path, or a material handle passed along) makes
the reflected `Component.MeshRenderer.Get/Set.material` nodes available, and
`Material.SetPart`, `Material.GetPart` and `Material.Name` set and read which material a
model's part draws with. `circuit_gameplay` runs them in a Play session:
`Set.material` sets a MeshRenderer's material by path and `Get.material` with
`Material.Name` reads it back; `SetPart` puts gold on a statue's body, succeeds only with a
ModelRenderer, `GetPart` reads it, and `SetPart` with no material puts the model's own back.

## Polish: triplanar terrain layers

`layer <i> "<material>" <metres> triplanar` in a `.swterrain`, and a checkbox in the
Terrain panel. Flat ground reads once; steep pixels blend three projections by slope;
`terrain_quality low` draws from above only. The graphics report counts triplanar layers.
`terrain` (unit) reads the flag on one layer only, writes it back, and refuses another word there. `graphics_terrain_render` renders a 36 m checker
cliff with and without it: the flat ground in front stays the same (RMSE 2 or less), at
least 25% of the cliff face changes from streaks to squares, `terrain_quality low` draws the
two identically, and the report counts 0 and 1 triplanar layers.

## Polish: local fog volumes

A `FogVolume` component adds density, light and albedo inside its Transform's box, faded
over an edge, sampled by the froxel march (see [Fog](Fog.md#fog-volumes)). Analytic and off
fog quality leave volumes out, with a reason in the report. `player --check` reports a
volume without a Transform, too many volumes, and density 0. `graphics_post_process_render`
renders a volume over the left pillars: RMSE 8 or more in its half, 1 or less in the other,
`fog_quality off` and `analytic` identical to the scene without it, and the report shows one
volume, or none with the reason under analytic.

## Known limits

- The overhaul's frame times were all measured on llvmpipe, a CPU renderer. Timings on
  real GPUs (including the 8 GB shared-memory device in the spec) are still to be done.
- The combat load uses the fixtures' generated strip character, not shipped character art.
  Arena itself is 6v6, enforced by its rules.
- The memory budget measures after allocating, so a budget step costs one frame of the
  larger allocation. It also doesn't count shadow maps or textures, which have their own
  settings.

- Normal-map mips are still box-filtered; Toksvig widens roughness from their length in
  the shader instead of baking it into a roughness map.
- A `.ktx2` texture keeps its own mipmaps, so a masked material reading one gets no
  coverage adjustment (it warns), and one stored as the wrong colour space for its slot
  is used as stored (it warns).
- Linear and coverage variants of a texture are decoded on the CPU from the source file
  the first time (then cached), which costs memory and import time for every extra use.
- No `--material-bake`. Saving a material rewrites the file in canonical order and drops
  comments.
- Shading families other than standard (clearcoat, skin, hair) are refused until A07-A09.
- Decals have no dedicated asset type (a prefab with a Decal is the reusable form), and
  decals on a skinned character ride one joint rigidly.
- Fog volumes are boxes inside the froxel volume only (none past its far end), without
  noise. `decals_quality off` draws
  essential decals neither.
- The first frame a scene has decals draws them a frame late: the decal buffers are made
  at the start of a frame from the previous frame's submissions.
- Texture streaming works by distance from mesh draws only (not visibility, and not
  textures that only decals, particles or terrains use), and every material texture keeps
  a CPU copy while it's loaded (shown in the report and the Optimisation window).
- A MeshRenderer with a material ignores its own texture, roughness and metallic but still
  applies its tint and tiling.
- The editor grid is drawn in the scene pass, so FXAA smooths it too.
- Images waiting to be freed after a change aren't counted in the memory report.
- Ambient occlusion follows geometric normals only: normal maps don't add occlusion of
  their own (their material occlusion map still does). There's no specular occlusion,
  no temporal accumulation of its own (TAA smooths it when it's on) and no bent normals.
- With ambient occlusion on, opaque geometry's vertices are processed twice (prepass and
  shading). Blended surfaces never receive it.
- Baked lighting: lightmaps are non-directional (one colour a texel), moving objects take
  one probe sample at their centre, the bake ignores emissive textures and samples base
  colour textures with wrap at full size, copies of one mesh each get their own lightmap
  space, and lightmaps are read at level 0 only. Preview bakes (64 paths) are visibly
  noisy; there's no denoiser.
- TAA: surfaces whose shading changes without moving (a shadow moving over a still floor,
  animated emissive) have zero motion, so colour clipping alone limits their ghosting;
  emissive changes aren't in the reactive mask. Orthographic views skip depth rejection.
  No first-person weapon view of its own, no finer texture mip under TAA, and it isn't an
  upscaler (render scale below 1 resolves at the lower size). Camera cuts need the game to
  say so (`cutCamera`); only a new view, size, projection or mode resets by itself.
- Clustered lighting lists spot lights by their range sphere (the cone is tested while
  shading), caps lists at 64 (more falls back to every light for that cluster), and
  doesn't cluster orthographic views or reflection captures. Particles aren't lit by
  point and spot lights until A04.
- The AO debug view writes occlusion to the display as it is, so the sRGB encoding shows
  middling values lighter than their number (0.5 reads as about 188 of 255). The fog view
  does the same with transmittance.
- Fog: no local density volumes, no froxel history, lamps light it unshadowed, and the
  closed form past the volume is lit by the sun unshadowed. Auto exposure meters before
  bloom. Postprocess volumes are evaluated at the camera only.

- Synchronization validation (`VK_LAYER_KHRONOS_validation` with sync checks) was not run
  for G00: the layer isn't installed on the machine that recorded the baseline. The render
  graph's barriers are covered by `render_graph` instead. Run it where the layer exists.
- Baseline images and timings are llvmpipe only.

## Modern look (M1-M6), 2026-12-25

Recorded on lavapipe (llvmpipe), `--graphics-preset ultra`. `graphics_modern_look_render`
checks that:

- probe GI lights the closed room's ceiling (`modern-gi`), and `global_illumination off`
  renders exactly `modern-gi-none` (no GiVolume);
- the physical sky is blue at noon and warm at sunset, and `cloud_quality off` changes it;
- a sun `source_size` softens the shadow, and `soft_shadows off` renders exactly the scene
  without one;
- the report's `global_illumination`, `sky_quality`, `cloud_quality` and `soft_shadows`
  rows follow the settings.

Seen by eye, not checked by a test: parallax depth on bricks, screen-space GI (still some
noise on lavapipe), the showcase before/after (`Games/Trailer/Tools/make_showcase.py`).
Specular occlusion changes every scene with ambient occlusion slightly; baselines that
moved for that reason were re-recorded.
