# ai_view_render (AI6; docs/AI.md#debug-view): player --view ai on the GPU.
#   cmake -DPLAYER=player -DPROJECT=Tests/fixtures/ai -DTEMP=dir -P AIViewCheck.cmake
# 1. Two --view ai renders of the guards scene are identical (deterministic pictures).
# 2. The AI view differs from the plain lit view: the sight cones and the line to the
#    intruder are drawn.
foreach(var PLAYER PROJECT TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "AIViewCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
include(${CMAKE_CURRENT_LIST_DIR}/GraphicsHelpers.cmake)

function(render name view)
    execute_process(COMMAND "${PLAYER}" --project "${PROJECT}" --no-user-graphics
        --scene "${PROJECT}/Scenes/guards.swscene" --size 320x180 --view ${view} --fixed-step --frames 60
        --screenshot "${TEMP}/${name}.png"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0 OR NOT EXISTS "${TEMP}/${name}.png")
        message(FATAL_ERROR "[exit ${result}] --view ${view} didn't render: ${out}\n${err}")
    endif()
endfunction()

render(lit lit)
render(ai1 ai)
render(ai2 ai)
expect_same(ai1 ai2 "two --view ai renders of the guards scene differ")
image_diff(lit ai1 json)
string(JSON rmse GET "${json}" rmse)
message(STATUS "--view ai against the lit view: rmse ${rmse}")
if(rmse LESS 1)
    message(FATAL_ERROR "--view ai draws nothing over the lit view (rmse ${rmse})")
endif()
