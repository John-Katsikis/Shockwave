# Texture streaming by distance (texture_streaming, docs/Optimisation.md) on the
# texture-streaming fixture: a checkered crate 60 m away. After 150 frames with streaming
# on, the report counts its texture as streamed and the textures take less GPU memory than
# with it off, while the picture is the same (RMSE 0.5 or less: the levels dropped are
# ones the distance never samples). --check passes the scene.
#   -DPLAYER=player -DFIXTURE=Tests/fixtures/graphics -DTEMP=dir
file(MAKE_DIRECTORY "${TEMP}")
include(${CMAKE_CURRENT_LIST_DIR}/GraphicsHelpers.cmake)
set(SCENE "${FIXTURE}/Scenes/texture-streaming.swscene")
foreach(streaming true false)
    execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --no-user-graphics
        --scene "${SCENE}" --size 640x360 --fixed-step --frames 150 --graphics-set texture_streaming=${streaming}
        --screenshot "${TEMP}/streaming-${streaming}.png" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "[exit ${result}] texture-streaming (${streaming}) didn't render: ${out}\n${err}")
    endif()
    execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --no-user-graphics
        --scene "${SCENE}" --size 640x360 --fixed-step --frames 150 --graphics-set texture_streaming=${streaming}
        --graphics-report --json "${TEMP}/streaming-${streaming}.json" RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    file(READ "${TEMP}/streaming-${streaming}.json" report)
    string(JSON streamed_${streaming} GET "${report}" texture_residency streamed)
    string(JSON bytes_${streaming} GET "${report}" texture_residency resident_bytes)
    string(JSON on_${streaming} GET "${report}" texture_residency streaming)
endforeach()
message(STATUS "texture streaming: ${streamed_true} streamed, ${bytes_true} bytes against ${bytes_false} off")
if(NOT on_true OR on_false OR NOT streamed_true EQUAL 1 OR NOT streamed_false EQUAL 0)
    message(FATAL_ERROR "the far crate's texture isn't streamed (on: ${streamed_true}, off: ${streamed_false})")
endif()
if(NOT bytes_true LESS bytes_false)
    message(FATAL_ERROR "streaming freed no memory: ${bytes_true} bytes against ${bytes_false}")
endif()
image_diff(streaming-true streaming-false json)
string(JSON rmse GET "${json}" rmse)
if(rmse GREATER 0.5)
    message(FATAL_ERROR "streaming changed the picture (RMSE ${rmse})")
endif()
execute_process(COMMAND "${PLAYER}" --project "${FIXTURE}/Graphics.swproject" --check "${SCENE}"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "[exit ${result}] --check on texture-streaming: ${out}\n${err}")
endif()
file(REMOVE_RECURSE "${TEMP}")
