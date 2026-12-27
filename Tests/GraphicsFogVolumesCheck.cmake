# Local fog volumes (the polish pass, fog_volumes) on fog-volumes.swscene: a box of sunlit
# mist and a glowing ball of haze in a scene with no fog of its own.
#   cmake -DPLAYER=player -DFIXTURE=Tests/fixtures/graphics -DTEMP=dir -P GraphicsFogVolumesCheck.cmake
# fog_volumes false must be exactly the scene without them (no fog pass at all, since the
# scene has no fog), and with it on each volume must show where it is.
file(MAKE_DIRECTORY "${TEMP}")
include(${CMAKE_CURRENT_LIST_DIR}/GraphicsHelpers.cmake)
set(SCENE "${FIXTURE}/Scenes/fog-volumes.swscene")
file(READ "${SCENE}" scene_text)
string(REPLACE "\n  FogVolume\n" "\n  FogVolume\n    enabled 0\n" scene_text "${scene_text}")
file(WRITE "${TEMP}/fog-volumes-none.swscene" "${scene_text}")
function(render name scene)
    execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --no-user-graphics
        --scene "${scene}" --size 640x360 --fixed-step --frames 30 ${ARGN}
        --screenshot "${TEMP}/${name}.png" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "[exit ${result}] fog-volumes (${ARGN}) didn't render: ${out}\n${err}")
    endif()
endfunction()
render(on "${SCENE}")
render(off "${SCENE}" --graphics-set fog_volumes=false)
render(none "${TEMP}/fog-volumes-none.swscene")
render(analytic "${SCENE}" --graphics-set fog_quality=analytic)
expect_same(off none "fog_volumes false differs from the scene without fog volumes")
expect_same(analytic none "analytic fog must leave fog volumes out (they're drawn in the froxel volume only)")
# The mist takes the fog's cool ambient light and hides the warm grey wall behind it.
region_red_excess(on 0.22,0.38,0.12,0.2 mist_on)
region_red_excess(off 0.22,0.38,0.12,0.2 mist_off)
if(NOT mist_on LESS mist_off)
    message(FATAL_ERROR "the mist box doesn't show over the wall (red excess ${mist_off} -> ${mist_on})")
endif()
# The ball of haze glows orange.
region_red_excess(on 0.63,0.42,0.08,0.12 glow_on)
region_red_excess(off 0.63,0.42,0.08,0.12 glow_off)
math(EXPR glow_gain "${glow_on} - ${glow_off}")
if(glow_gain LESS 20)
    message(FATAL_ERROR "the glowing haze doesn't glow (red excess ${glow_off} -> ${glow_on})")
endif()
# Between them the wall is untouched.
region_luma(on 0.47,0.45,0.04,0.1 between_on)
region_luma(off 0.47,0.45,0.04,0.1 between_off)
string(REGEX REPLACE "\\..*" "" between_on "${between_on}")
string(REGEX REPLACE "\\..*" "" between_off "${between_off}")
math(EXPR between_change "${between_on} - ${between_off}")
if(between_change GREATER 3 OR between_change LESS -3)
    message(FATAL_ERROR "the wall between the volumes changed (luma ${between_off} -> ${between_on})")
endif()
# The report: drawn when on, and the reason when the fog isn't volumetric.
foreach(value true analytic)
    if(value STREQUAL "analytic")
        set(args --graphics-set fog_quality=analytic)
    else()
        set(args)
    endif()
    execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --no-user-graphics
        --scene "${SCENE}" --size 320x180 ${args} --graphics-report --json "${TEMP}/report-${value}.json"
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    file(READ "${TEMP}/report-${value}.json" report)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "--graphics-report (${value}) failed")
    endif()
    if(value STREQUAL "true" AND NOT report MATCHES "2 fog volumes given last frame, 2 drawn")
        message(FATAL_ERROR "the report should say both volumes were drawn:\n${report}")
    endif()
    if(value STREQUAL "analytic" AND NOT report MATCHES "froxel volume only")
        message(FATAL_ERROR "the report should say why analytic fog draws no volumes:\n${report}")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
