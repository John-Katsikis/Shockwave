# Particles (A04) on the GPU, with the graphics fixtures:
#   - soft particles: where puffs meet the floor, every blend mode (alpha, add, subtract,
#     multiply) fades to the scene without them; soft_particles false leaves the hard edge;
#     the near fade fades a puff by the camera;
#   - distortion: the haze bends the wall behind it, the post in front of it stays sharp
#     and doesn't bleed into it, and particle_distortion false draws none of it, with no
#     scene copy and no memory for one;
#   - scene lighting: lamps either side tint the lit smoke red and blue, which simple
#     lighting doesn't;
#   - flipbook motion vectors (Effekseer patch 0001): a dot moving right, halfway between
#     its two cells, is one dot in the middle along its motion vectors, and two faint ones,
#     where the cells have it, cross-faded or with particle_motion_vectors false;
#   - particle shadows (PT1): a roof hides the lit puff's left half from the sun and a block
#     hides its middle from a lamp; particle_shadows off lights it all, sun darkens the left
#     half only, all darkens the middle too, and its right half stays lit throughout;
#   - normal maps (PT1): a lit card with a dome normal map is lit on the side facing the light
#     and dark on the other, a flat card evenly, with either particle_lighting;
#   - effect bundles (PT4): a bundle's light flash beside the wall brightens it on frame 1,
#     and by frame 40 the wall is as it is with no bundle played;
#   - UV distortion (PT2): a striped card's stripes wave with particle_detail full; basic draws
#     it exactly as its plain twin, and two full renders are identical;
#   - blend textures (PT2): an orange spot is laid over the card's middle with full, basic
#     draws the plain card exactly;
#   - falloff (PT2): a grey model sphere's edges turn cyan with full while its middle stays
#     grey; basic draws the plain sphere exactly;
#   - per-particle sorting (PT3): red and blue puffs through each other, sorted per_particle,
#     match each sprite drawn as an effect of its own (RMSE under 2); sorted in parts they
#     don't (made nearest first, they layer wrongly);
#   - GPU sprites (PT7): fixtures and the 16v16 stress scene look the same with
#     particle_gpu_sprites on and off;
#   - half-resolution smoke (PT7b): low_res puffs at half resolution stay close to full
#     (RMSE under 2), the post in front of them shows no smoke, two half renders are
#     identical, and full or a scene with no low_res effect has no half pass and no memory;
#   - the report's particles block and effective settings follow each setting.
cmake_policy(SET CMP0054 NEW)   # quoted strings in if() are never variables
file(MAKE_DIRECTORY "${TEMP}")
function(render scene name)
    execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --no-user-graphics
        --scene "${FIXTURE}/Scenes/${scene}.swscene" --fixed-step --size 640x360 --frames 5 ${ARGN}
        --screenshot "${TEMP}/${name}.png" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "[exit ${result}] ${scene} (${ARGN}) didn't render: ${out}\n${err}")
    endif()
endfunction()
function(report scene name)
    execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --no-user-graphics
        --scene "${FIXTURE}/Scenes/${scene}.swscene" --size 320x180 ${ARGN} --graphics-report --json "${TEMP}/${name}.json"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "[exit ${result}] --graphics-report (${scene} ${ARGN}) failed: ${out}\n${err}")
    endif()
    file(READ "${TEMP}/${name}.json" json)
    set(json "${json}" PARENT_SCOPE)
endfunction()
# RMSE between two screenshots over a region.
function(rmse a b region out)
    execute_process(COMMAND "${PLAYER}" --image-diff "${TEMP}/${a}.png" "${TEMP}/${b}.png" --tolerance 255
        --region "${region}" --json "${TEMP}/diff.json" OUTPUT_QUIET)
    file(READ "${TEMP}/diff.json" diff)
    string(JSON value GET "${diff}" rmse)
    set(${out} "${value}" PARENT_SCOPE)
endfunction()
# Mean colour over a region, in whole levels.
function(mean image region out)
    execute_process(COMMAND "${PLAYER}" --image-stats "${TEMP}/${image}.png" --region "${region}"
        --json "${TEMP}/stats.json" OUTPUT_QUIET)
    file(READ "${TEMP}/stats.json" stats)
    string(JSON r GET "${stats}" mean_rgb 0)
    string(JSON g GET "${stats}" mean_rgb 1)
    string(JSON b GET "${stats}" mean_rgb 2)
    foreach(c r g b)   # whole levels: math() has no floats
        string(REGEX REPLACE "\\..*" "" ${c} "${${c}}")
    endforeach()
    set(${out} "${r};${g};${b}" PARENT_SCOPE)
endfunction()
# a < b * factor, for decimal numbers (math() has no floats): compared in thousandths.
function(less_than a b factor_permille out)
    foreach(v a b)
        string(REGEX MATCH "^[0-9]+" whole "${${v}}")
        string(REGEX MATCH "\\.([0-9]?[0-9]?[0-9]?)" frac "${${v}}")
        set(frac "${CMAKE_MATCH_1}000")
        string(SUBSTRING "${frac}" 0 3 frac)
        math(EXPR ${v}_m "${whole} * 1000 + 1${frac} - 1000")
    endforeach()
    math(EXPR limit "${b_m} * ${factor_permille} / 1000")
    if(a_m LESS limit)
        set(${out} TRUE PARENT_SCOPE)
    else()
        set(${out} FALSE PARENT_SCOPE)
    endif()
endfunction()

# ---- Soft particles ----
render(particles-soft-empty empty)
render(particles-soft soft-on --graphics-set soft_particles=true)
render(particles-soft soft-off --graphics-set soft_particles=false)
# Just above where each puff meets the floor (the floor is a few centimetres behind them
# there): alpha, add, subtract, multiply.
foreach(case "alpha;0.15" "add;0.36" "subtract;0.57" "multiply;0.77")
    list(GET case 0 mode)
    list(GET case 1 x)
    set(region "${x},0.629,0.07,0.004")
    rmse(soft-on empty "${region}" on)
    rmse(soft-off empty "${region}" off)
    message(STATUS "${mode} at the floor: soft ${on}, hard ${off} RMSE from no particles")
    less_than("${on}" "${off}" 300 ok)
    if(NOT ok OR off LESS 3)
        message(FATAL_ERROR "${mode} doesn't fade to the scene where it meets the floor: soft ${on}, hard ${off}")
    endif()
endforeach()
# The near puff, 1.3 m away, is a third of the way in (over 2 m from 0.5 m).
rmse(soft-on empty "0.815,0.29,0.06,0.05" near_on)
rmse(soft-off empty "0.815,0.29,0.06,0.05" near_off)
message(STATUS "near puff: soft ${near_on}, hard ${near_off}")
less_than("${near_on}" "${near_off}" 800 ok)
if(NOT ok OR near_off LESS 3)
    message(FATAL_ERROR "the near puff doesn't fade toward the camera: soft ${near_on}, hard ${near_off}")
endif()

# ---- Distortion ----
# Bloom off: it would spread the haze's changes onto the post.
render(particles-distortion haze-on --graphics-set particle_distortion=true --graphics-set bloom_quality=off)
render(particles-distortion haze-off --graphics-set particle_distortion=false --graphics-set bloom_quality=off)
rmse(haze-on haze-off "0.42,0.35,0.1,0.25" bent)
rmse(haze-on haze-off "0.575,0.45,0.02,0.4" post)
message(STATUS "distortion: wall behind the haze ${bent}, post in front ${post} RMSE from none")
if(bent LESS 5 OR NOT post EQUAL 0)
    message(FATAL_ERROR "distortion bent too little (${bent}) or touched the post in front of it (${post})")
endif()
# Right beside the post the haze shows the wall, never the post's red.
# (Without that, the bent look-ups pick up the post: about 20 levels more red than green here.)
mean(haze-on "0.552,0.40,0.014,0.2" beside)
list(GET beside 0 r)
list(GET beside 1 g)
math(EXPR red "${r} - ${g}")
if(red GREATER 8)
    message(FATAL_ERROR "the post bleeds into the haze beside it: mean ${beside}")
endif()

# ---- Scene lighting ----
render(particles-lit lit-scene --graphics-set particle_lighting=scene)
render(particles-lit lit-simple --graphics-set particle_lighting=simple)
foreach(case "red;0.40;0;2" "blue;0.55;2;0")
    list(GET case 0 lamp)
    list(GET case 1 x)
    list(GET case 2 hi)
    list(GET case 3 lo)
    mean(lit-scene "${x},0.4,0.05,0.15" scene)
    mean(lit-simple "${x},0.4,0.05,0.15" simple)
    list(GET scene ${hi} s_hi)
    list(GET scene ${lo} s_lo)
    list(GET simple ${hi} p_hi)
    list(GET simple ${lo} p_lo)
    math(EXPR tint_scene "${s_hi} - ${s_lo}")
    math(EXPR tint_simple "${p_hi} - ${p_lo}")
    message(STATUS "${lamp} side: scene lighting ${scene}, simple ${simple}")
    math(EXPR more "${tint_scene} - ${tint_simple}")
    if(more LESS 8)
        message(FATAL_ERROR "the ${lamp} lamp doesn't tint the smoke with scene lighting: ${scene} vs ${simple}")
    endif()
endforeach()

# ---- Flipbook motion vectors ----
render(particles-flipbook-lerp flipbook-lerp)
render(particles-flipbook-motion flipbook-motion --graphics-set particle_motion_vectors=true)
render(particles-flipbook-motion flipbook-motion-off --graphics-set particle_motion_vectors=false)
# Where the first cell has the dot, halfway, and where the second has it.
set(first "0.39,0.48,0.02,0.04")
set(middle "0.49,0.48,0.02,0.04")
set(second "0.585,0.48,0.02,0.04")
foreach(image flipbook-lerp flipbook-motion-off)
    mean(${image} "${first}" a)
    mean(${image} "${middle}" m)
    mean(${image} "${second}" b)
    list(GET a 0 a)
    list(GET m 0 m)
    list(GET b 0 b)
    if(a LESS 100 OR b LESS 100 OR m GREATER 60)
        message(FATAL_ERROR "${image} isn't a cross-fade of the two cells: ${a}, ${m}, ${b} across")
    endif()
endforeach()
mean(flipbook-motion "${first}" a)
mean(flipbook-motion "${middle}" m)
mean(flipbook-motion "${second}" b)
list(GET a 0 a)
list(GET m 0 m)
list(GET b 0 b)
message(STATUS "flipbook along motion vectors: ${a}, ${m}, ${b} across")
if(m LESS 150 OR a GREATER 60 OR b GREATER 60)
    message(FATAL_ERROR "the flipbook doesn't follow its motion vectors: ${a}, ${m}, ${b} across")
endif()
rmse(flipbook-motion-off flipbook-lerp "0,0,1,1" off)
less_than("${off}" "1" 1000 same)
if(NOT same)
    message(FATAL_ERROR "particle_motion_vectors false isn't the plain cross-fade (rmse ${off})")
endif()

# ---- Shadows (PT1) ----
render(particles-shadowed shadows-off --graphics-set particle_shadows=off)
render(particles-shadowed shadows-sun --graphics-set particle_shadows=sun)
render(particles-shadowed shadows-all --graphics-set particle_shadows=all)
set(roofed "0.40,0.42,0.06,0.12")   # under the roof, from the sun
set(blocked "0.47,0.42,0.02,0.12")   # behind the block, from the lamp
set(open "0.54,0.42,0.06,0.12")   # neither
foreach(image off sun all)
    foreach(region roofed blocked open)
        mean(shadows-${image} "${${region}}" ${image}_${region})
    endforeach()
    message(STATUS "particle_shadows ${image}: roofed ${${image}_roofed}, blocked ${${image}_blocked}, "
                   "open ${${image}_open}")
endforeach()
list(GET off_roofed 1 a)
list(GET sun_roofed 1 b)
math(EXPR darker "${a} - ${b}")
if(darker LESS 20)
    message(FATAL_ERROR "particle_shadows sun doesn't darken the puff under the roof: ${off_roofed} -> ${sun_roofed}")
endif()
list(GET off_open 1 a)
list(GET sun_open 1 b)
math(EXPR darker "${a} - ${b}")
if(darker GREATER 4 OR darker LESS -4)
    message(FATAL_ERROR "particle_shadows sun changed the puff in the open: ${off_open} -> ${sun_open}")
endif()
list(GET sun_blocked 0 a)
list(GET all_blocked 0 b)
math(EXPR darker "${a} - ${b}")
if(darker LESS 20)
    message(FATAL_ERROR "particle_shadows all doesn't darken the puff behind the block: ${sun_blocked} -> ${all_blocked}")
endif()

# ---- Normal maps (PT1) ----
set(flat "0.25,0.4,0.08,0.2")   # the flat card
set(towards "0.62,0.4,0.06,0.2")   # the mapped card's side facing the light
set(away "0.7,0.4,0.05,0.2")   # and its far side
foreach(lighting scene simple)
    render(particles-normal normal-${lighting} --graphics-set particle_lighting=${lighting})
    mean(normal-${lighting} "${flat}" f)
    mean(normal-${lighting} "${towards}" t)
    mean(normal-${lighting} "${away}" w)
    message(STATUS "normal map (${lighting}): flat ${f}, mapped towards the light ${t}, away ${w}")
    list(GET f 1 f)
    list(GET t 1 t)
    list(GET w 1 w)
    math(EXPR shade "${t} - ${w}")
    if(shade LESS 60 OR f LESS 60)
        message(FATAL_ERROR "the normal map doesn't shade the card with particle_lighting ${lighting}: "
                            "flat ${f}, towards ${t}, away ${w}")
    endif()
endforeach()

# ---- UV distortion (PT2) ----
render(particles-uv-distortion uv-full --graphics-set particle_detail=full)
render(particles-uv-distortion uv-full-again --graphics-set particle_detail=full)
render(particles-uv-distortion uv-basic --graphics-set particle_detail=basic)
render(particles-uv-plain uv-plain --graphics-set particle_detail=full)
set(card "0.35,0.3,0.3,0.4")
rmse(uv-full uv-plain "${card}" waved)
rmse(uv-basic uv-plain "0,0,1,1" basic)
rmse(uv-full uv-full-again "0,0,1,1" again)
message(STATUS "UV distortion: full ${waved} RMSE from the plain card, basic ${basic}, two full renders ${again}")
if(waved LESS 20 OR NOT basic EQUAL 0 OR NOT again EQUAL 0)
    message(FATAL_ERROR "UV distortion: full should wave the stripes (${waved}), basic match the plain card (${basic}), "
        "and renders repeat (${again})")
endif()

# ---- Blend texture (PT2) ----
render(particles-blend-texture blend-full --graphics-set particle_detail=full)
render(particles-blend-texture blend-full-again --graphics-set particle_detail=full)
render(particles-blend-texture blend-basic --graphics-set particle_detail=basic)
rmse(blend-full uv-plain "0.45,0.45,0.1,0.1" spot)
rmse(blend-basic uv-plain "0,0,1,1" basic)
rmse(blend-full blend-full-again "0,0,1,1" again)
mean(blend-full "0.45,0.45,0.1,0.1" middle)
list(GET middle 0 r)
list(GET middle 2 b)
message(STATUS "blend texture: full ${spot} RMSE from plain in the middle (rgb ${middle}), basic ${basic}, again ${again}")
math(EXPR orange "${r} - ${b}")
if(spot LESS 20 OR orange LESS 60 OR NOT basic EQUAL 0 OR NOT again EQUAL 0)
    message(FATAL_ERROR "blend texture: full should lay orange over the middle (${spot}, rgb ${middle}), basic match "
        "the plain card (${basic}), and renders repeat (${again})")
endif()

# ---- Falloff (PT2) ----
render(particles-falloff falloff-full --graphics-set particle_detail=full)
render(particles-falloff falloff-full-again --graphics-set particle_detail=full)
render(particles-falloff falloff-basic --graphics-set particle_detail=basic)
render(particles-falloff-plain falloff-plain --graphics-set particle_detail=full)
rmse(falloff-full falloff-plain "0.345,0.47,0.03,0.06" rim)
rmse(falloff-full falloff-plain "0.485,0.47,0.03,0.06" centre)
rmse(falloff-basic falloff-plain "0,0,1,1" basic)
rmse(falloff-full falloff-full-again "0,0,1,1" again)
mean(falloff-full "0.345,0.47,0.03,0.06" edge)
list(GET edge 0 r)
list(GET edge 2 b)
message(STATUS "falloff: full ${rim} RMSE from plain at the edge (rgb ${edge}), ${centre} in the middle, "
    "basic ${basic}, again ${again}")
math(EXPR cyan "${b} - ${r}")
if(rim LESS 40 OR cyan LESS 60 OR NOT centre LESS 10 OR NOT basic EQUAL 0 OR NOT again EQUAL 0)
    message(FATAL_ERROR "falloff: full should turn the edge cyan (${rim}, rgb ${edge}) and keep the middle (${centre}), "
        "basic match the plain sphere (${basic}), and renders repeat (${again})")
endif()

# ---- Per-particle sorting (PT3) ----
render(particles-sort-per-particle sort-per-particle)
render(particles-sort-parts sort-parts)
render(particles-sort-reference sort-reference)
rmse(sort-per-particle sort-reference "0,0,1,1" sorted)
rmse(sort-parts sort-reference "0,0,1,1" unsorted)
message(STATUS "per-particle sorting: ${sorted} RMSE from the reference, ${unsorted} sorted in parts")
less_than("${sorted}" "2" 1000 ok)
if(NOT ok OR unsorted LESS 3)
    message(FATAL_ERROR "per-particle sorting: per_particle should match the reference (${sorted}, under 2) and "
        "parts not (${unsorted})")
endif()

# ---- Effect bundle flash (PT4) ----
render(particles-soft-empty flash-none --frames 1)
render(particles-soft-empty flash-1 --frames 1 --play-bundle effects/flash.swfx 0 1.5 -1.5)
render(particles-soft-empty flash-40 --frames 40 --play-bundle effects/flash.swfx 0 1.5 -1.5)
set(wall "0.4,0.3,0.2,0.2")
mean(flash-none "${wall}" none)
mean(flash-1 "${wall}" first)
mean(flash-40 "${wall}" later)
message(STATUS "flash on the wall: none ${none}, frame 1 ${first}, frame 40 ${later}")
list(GET none 0 n)
list(GET first 0 f)
list(GET later 0 l)
math(EXPR brighter "${f} - ${n}")
math(EXPR left "${l} - ${n}")
if(brighter LESS 30 OR left GREATER 2 OR left LESS -2)
    message(FATAL_ERROR "the bundle's flash doesn't light the wall on frame 1 (${first}) or is still there on "
                        "frame 40 (${later}, none ${none})")
endif()

# ---- Reports ----
report(particles-soft soft-on --graphics-set soft_particles=true)
string(JSON soft_draws GET "${json}" particles soft_draws)
if(soft_draws EQUAL 0)
    message(FATAL_ERROR "soft_particles true faded nothing: ${json}")
endif()
report(particles-soft soft-off --graphics-set soft_particles=false)
string(JSON soft_draws GET "${json}" particles soft_draws)
if(NOT soft_draws EQUAL 0)
    message(FATAL_ERROR "soft_particles false still faded ${soft_draws} draws")
endif()
report(particles-distortion haze-on --graphics-set particle_distortion=true)
string(JSON graph GET "${json}" frame_graph)
string(JSON draws GET "${json}" particles distortion_draws)
string(JSON bytes GET "${json}" memory categories particles bytes)
if(NOT graph MATCHES "particle background copy" OR draws EQUAL 0)
    message(FATAL_ERROR "particle_distortion true drew no distortion: ${json}")
endif()
set(bytes_on ${bytes})
report(particles-distortion haze-off --graphics-set particle_distortion=false)
string(JSON graph GET "${json}" frame_graph)
string(JSON skipped GET "${json}" particles skipped_distortion)
string(JSON bytes GET "${json}" memory categories particles bytes)
if(graph MATCHES "particle background copy" OR skipped EQUAL 0 OR NOT bytes LESS bytes_on)
    message(FATAL_ERROR "particle_distortion false still copies the scene or keeps memory for it "
                        "(${bytes} vs ${bytes_on} bytes, ${skipped} skipped):\n${graph}")
endif()
report(particles-lit lit-simple --graphics-set particle_lighting=simple)
string(JSON lit GET "${json}" particles scene_lit_draws)
if(NOT lit EQUAL 0)
    message(FATAL_ERROR "particle_lighting simple still lit ${lit} draws by every light")
endif()
report(particles-lit lit-scene --graphics-set particle_lighting=scene)
string(JSON lit GET "${json}" particles scene_lit_draws)
if(lit EQUAL 0)
    message(FATAL_ERROR "particle_lighting scene lit nothing by every light: ${json}")
endif()
report(particles-flipbook-motion flipbook-on --graphics-set particle_motion_vectors=true)
string(JSON motion GET "${json}" particles motion_draws)
if(motion EQUAL 0)
    message(FATAL_ERROR "particle_motion_vectors true blended no flipbook along motion vectors: ${json}")
endif()
report(particles-flipbook-motion flipbook-off --graphics-set particle_motion_vectors=false)
string(JSON motion GET "${json}" particles motion_draws)
if(NOT motion EQUAL 0)
    message(FATAL_ERROR "particle_motion_vectors false still blended ${motion} flipbooks along motion vectors")
endif()
report(particles-shadowed shadows-all --graphics-set particle_shadows=all)
string(JSON shadowed GET "${json}" particles shadowed_draws)
string(JSON setting GET "${json}" particles shadows)
if(shadowed EQUAL 0 OR NOT setting STREQUAL "all")
    message(FATAL_ERROR "particle_shadows all shadowed no draws: ${json}")
endif()
report(particles-shadowed shadows-off --graphics-set particle_shadows=off)
string(JSON shadowed GET "${json}" particles shadowed_draws)
if(NOT shadowed EQUAL 0)
    message(FATAL_ERROR "particle_shadows off still shadowed ${shadowed} draws")
endif()
report(particles-uv-distortion uv-report --graphics-set particle_detail=full)
string(JSON uv_draws GET "${json}" particles uv_distortion_draws)
string(JSON detail GET "${json}" particles detail)
if(NOT uv_draws EQUAL 1 OR NOT detail STREQUAL "full")
    message(FATAL_ERROR "expected one UV distortion draw with particle_detail full: ${json}")
endif()
report(particles-blend-texture blend-report --graphics-set particle_detail=full)
string(JSON blend_draws GET "${json}" particles blend_texture_draws)
if(NOT blend_draws EQUAL 1)
    message(FATAL_ERROR "expected one blend texture draw: ${json}")
endif()
report(particles-falloff falloff-report --graphics-set particle_detail=full)
string(JSON falloff_draws GET "${json}" particles falloff_draws)
if(NOT falloff_draws EQUAL 1)
    message(FATAL_ERROR "expected one falloff draw: ${json}")
endif()
report(particles-falloff falloff-report-basic --graphics-set particle_detail=basic)
string(JSON falloff_draws GET "${json}" particles falloff_draws)
if(NOT falloff_draws EQUAL 0)
    message(FATAL_ERROR "particle_detail basic still drew falloff: ${json}")
endif()
report(particles-uv-distortion uv-report-basic --graphics-set particle_detail=basic)
string(JSON uv_draws GET "${json}" particles uv_distortion_draws)
if(NOT uv_draws EQUAL 0)
    message(FATAL_ERROR "particle_detail basic still drew UV distortion: ${json}")
endif()
report(particles-normal normal --graphics-set particle_lighting=scene)
string(JSON mapped GET "${json}" particles normal_mapped_draws)
if(NOT mapped EQUAL 1)
    message(FATAL_ERROR "expected one normal-mapped draw, got ${mapped}: ${json}")
endif()

# ---- GPU sprites (PT7) ----
# Plain sprites built by particle_sprite.vert look as they do on the triangle path: the
# fixtures and the 16v16 stress scene match with particle_gpu_sprites on and off.
set(sprite_total 0)
foreach(scene particles-soft particles-distortion particles-lit particles-flipbook-motion particles-sort-reference)
    render(${scene} ${scene}-sprites --graphics-set particle_gpu_sprites=true)
    render(${scene} ${scene}-triangles --graphics-set particle_gpu_sprites=false)
    rmse(${scene}-sprites ${scene}-triangles "0,0,1,1" diff)
    less_than("${diff}" 0.5 1000 close)
    if(NOT close)
        message(FATAL_ERROR "${scene}: GPU sprites differ from the triangle path by RMSE ${diff} (want under 0.5)")
    endif()
    report(${scene} ${scene}-sprites-report --graphics-set particle_gpu_sprites=true)
    string(JSON sprites GET "${json}" particles sprites)
    math(EXPR sprite_total "${sprite_total} + ${sprites}")
    message(STATUS "GPU sprites: ${scene} ${diff} RMSE on against off, ${sprites} sprites")
endforeach()
if(sprite_total EQUAL 0)
    message(FATAL_ERROR "no fixture drew a GPU sprite")
endif()
report(particles-soft sprites-off-report --graphics-set particle_gpu_sprites=false)
string(JSON sprites GET "${json}" particles sprites)
if(NOT sprites EQUAL 0)
    message(FATAL_ERROR "particle_gpu_sprites false still drew ${sprites} sprites")
endif()
get_filename_component(sample "${FIXTURE}/../../../Games/Sample" ABSOLUTE)
foreach(mode true false)
    execute_process(COMMAND "${PLAYER}" --project "${sample}/Sample.swproject" --no-user-graphics
        --scene "${sample}/Scenes/particle-stress-16v16.swscene" --fixed-step --size 640x360 --frames 30
        --graphics-set particle_gpu_sprites=${mode} --screenshot "${TEMP}/stress-${mode}.png"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "[exit ${result}] the 16v16 stress scene didn't render: ${out}\n${err}")
    endif()
endforeach()
rmse(stress-true stress-false "0,0,1,1" diff)
less_than("${diff}" 0.5 1000 close)
if(NOT close)
    message(FATAL_ERROR "16v16 stress scene: GPU sprites differ by RMSE ${diff} (want under 0.5)")
endif()
message(STATUS "GPU sprites: 16v16 stress scene ${diff} RMSE on against off")

# ---- Half-resolution smoke (PT7b) ----
# low_res puffs behind a post: half stays close to full, the post stays clean (as close
# to the smoke-free picture as full is), and nothing changes where no effect is low_res.
render(particles-half half-full --graphics-set particle_resolution=full)
render(particles-half half-half --graphics-set particle_resolution=half)
render(particles-half half-half-again --graphics-set particle_resolution=half)
render(particles-half-empty half-empty)
rmse(half-half half-full "0,0,1,1" diff)
rmse(half-full half-empty "0,0,1,1" smoke)
less_than("${diff}" 2.0 1000 close)
less_than("${smoke}" 3.0 1000 faint)
if(NOT close OR faint)
    message(FATAL_ERROR "particle_resolution half: RMSE ${diff} from full (want under 2), the smoke itself "
                        "${smoke} (want over 3)")
endif()
rmse(half-half half-half-again "0,0,1,1" repeat)
less_than("${repeat}" 0.001 1000 repeat_zero)
if(NOT repeat_zero)
    message(FATAL_ERROR "particle_resolution half: two --fixed-step renders differ by RMSE ${repeat}")
endif()
set(post "0.47,0.3,0.05,0.45")
rmse(half-half half-empty "${post}" post_half)
rmse(half-full half-empty "${post}" post_full)
less_than("${post_half}" 1.5 1000 clean)
if(NOT clean)
    message(FATAL_ERROR "particle_resolution half: the post differs from the smoke-free picture by RMSE "
                        "${post_half} (full: ${post_full}; want under 1.5): smoke bled onto it")
endif()
message(STATUS "Half-resolution smoke: ${diff} RMSE from full (smoke ${smoke}), post ${post_half} (full ${post_full})")
render(particles-soft soft-res-full --graphics-set particle_resolution=full)
render(particles-soft soft-res-half --graphics-set particle_resolution=half)
rmse(soft-res-half soft-res-full "0,0,1,1" same)
less_than("${same}" 0.001 1000 same_zero)
if(NOT same_zero)
    message(FATAL_ERROR "particle_resolution half changed a scene with no low_res effect (RMSE ${same})")
endif()
report(particles-half half-report-on --graphics-set particle_resolution=half)
string(JSON graph GET "${json}" frame_graph)
string(JSON half_draws GET "${json}" particles half_draws)
string(JSON bytes GET "${json}" memory categories "half-resolution particles" bytes)
if(NOT graph MATCHES "particles \\(half\\) composite" OR half_draws EQUAL 0 OR bytes EQUAL 0)
    message(FATAL_ERROR "particle_resolution half drew no half pass (${half_draws} draws, ${bytes} bytes):\n${graph}")
endif()
foreach(case "particles-half;--graphics-set;particle_resolution=full" "particles-soft;--graphics-set;particle_resolution=half")
    list(GET case 0 scene)
    list(SUBLIST case 1 -1 args)
    report(${scene} half-report-off ${args})
    string(JSON graph GET "${json}" frame_graph)
    string(JSON half_draws GET "${json}" particles half_draws)
    string(JSON bytes GET "${json}" memory categories "half-resolution particles" bytes)
    if(graph MATCHES "particles \\(half\\)" OR NOT half_draws EQUAL 0 OR NOT bytes EQUAL 0)
        message(FATAL_ERROR "${scene} ${args}: a half pass or memory with nothing at half resolution "
                            "(${half_draws} draws, ${bytes} bytes):\n${graph}")
    endif()
endforeach()
