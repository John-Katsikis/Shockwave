# sequence_render (CN2, CN3; docs/Sequences.md): player --render-sequence on the GPU.
#   cmake -DPLAYER=player -DPROJECT=Tests/fixtures/sequence -DTEMP=dir -P SequenceRenderCheck.cmake
# 1. Two renders of "Spin" give identical frames 0, 30 and 60 (deterministic pictures).
# 2. The frame one tick after "Cut" cuts to Cam B matches Cam B's own first frame: nothing of
#    Cam A's view smears into it (temporal history is reset at a cut).
# 3. --render-draft gives the full render's pictures.
foreach(var PLAYER PROJECT TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "SequenceRenderCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
include(${CMAKE_CURRENT_LIST_DIR}/GraphicsHelpers.cmake)
set(scene "${PROJECT}/Scenes/cut.swscene")

function(render name sequence)   # and more flags
    execute_process(COMMAND "${PLAYER}" --project "${PROJECT}" --no-user-graphics --scene "${scene}" --size 320x180
        --render-sequence ${sequence} --out "${TEMP}/${name}" --fps 30 ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0 OR NOT out MATCHES "Wrote [0-9]+ frames")
        message(FATAL_ERROR "[exit ${result}] --render-sequence ${sequence} failed: ${out}\n${err}")
    endif()
    message(STATUS "${sequence}: ${out}")
endfunction()

render(spin1 Spin)
render(spin2 Spin)
foreach(frame 000000 000030 000060)
    foreach(run spin1 spin2)
        if(NOT EXISTS "${TEMP}/${run}/frame_${frame}.png")
            message(FATAL_ERROR "${run} has no frame_${frame}.png")
        endif()
    endforeach()
    expect_same(spin1/frame_${frame} spin2/frame_${frame} "two renders of Spin differ at frame ${frame}")
endforeach()
# The box moves: frame 60 isn't frame 0.
image_diff(spin1/frame_000000 spin1/frame_000060 json)
string(JSON rmse GET "${json}" rmse)
if(rmse LESS 1)
    message(FATAL_ERROR "Spin didn't move the box between frames 0 and 60 (rmse ${rmse})")
endif()

# --render-draft skips frames, not time: with nothing that keeps history, its pictures are the
# full render's.
render(plain Spin --anti-aliasing none)
render(draft Spin --anti-aliasing none --render-draft)
foreach(frame 000000 000030 000060)
    image_diff(plain/frame_${frame} draft/frame_${frame} json)
    string(JSON rmse GET "${json}" rmse)
    message(STATUS "draft, frame ${frame}: rmse ${rmse} from the full render")
    if(NOT rmse LESS 1.0)
        message(FATAL_ERROR "--render-draft's frame ${frame} isn't the full render's (rmse ${rmse})")
    endif()
endforeach()

# Frames are 2 ticks apart, frame i at tick 1 + 2i: the cut at 0.5 s (tick 30) is first
# shown by frame 15 (tick 31).
render(cut Cut)
execute_process(COMMAND "${PLAYER}" --project "${PROJECT}" --no-user-graphics --scene "${scene}" --size 320x180
    --camera "Cam B" --fixed-step --frames 1 --screenshot "${TEMP}/camb.png"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "[exit ${result}] Cam B's first frame didn't render: ${out}\n${err}")
endif()
image_diff(cut/frame_000015 camb json)
string(JSON after GET "${json}" rmse)
image_diff(cut/frame_000014 camb json)
string(JSON before GET "${json}" rmse)
message(STATUS "after the cut: rmse ${after} from Cam B's own first frame; before it: ${before}")
if(NOT after LESS 1.0)
    message(FATAL_ERROR "the frame after the cut isn't Cam B's clean view (rmse ${after}): Cam A's view smears into it")
endif()
if(before LESS 5)
    message(FATAL_ERROR "the frame before the cut already looks like Cam B (rmse ${before}): the test sees nothing")
endif()
