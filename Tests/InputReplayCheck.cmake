# input_replay (docs/InputReplays.md): the developer tool on Reactor Run's first room.
#   cmake -DPLAYER=player -DPROJECT=Games/ShippingDemo -DTEMP=dir -P InputReplayCheck.cmake
# 1. A scripted 20 s run (Games/ShippingDemo/Tests/flow/input-record.json) is recorded with
#    --record-inputs.
# 2. --replay-inputs plays it back: every checksum agrees.
# 3. A recording with one checksum changed stops there and names the tick.
foreach(var PLAYER PROJECT TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "InputReplayCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")

function(run name expect)
    execute_process(COMMAND "${PLAYER}" --project "${PROJECT}" --renderer null --level training ${ARGN}
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL ${expect})
        message(FATAL_ERROR "${name}: exit ${code}, expected ${expect}:\n${out}\n${err}")
    endif()
    set(output "${out}${err}" PARENT_SCOPE)
endfunction()

run(record 0 --user-dir "${TEMP}/record" --record-inputs "${TEMP}/run.swinputs"
    --flow-test "${PROJECT}/Tests/flow/input-record.json")
file(STRINGS "${TEMP}/run.swinputs" checks REGEX "^[0-9]+ check ")
list(LENGTH checks count)
if(count LESS 4)
    message(FATAL_ERROR "a 20 s recording has ${count} checksums, expected at least 4")
endif()
message(STATUS "recorded: ${count} checksums")

run(replay 0 --user-dir "${TEMP}/replay" --replay-inputs "${TEMP}/run.swinputs")
if(NOT output MATCHES "inputs replayed: [0-9]+ frames, ${count} checksums agreed")
    message(FATAL_ERROR "the replay didn't agree at every checkpoint:\n${output}")
endif()
message(STATUS "replayed: ${count} checksums agreed")

# The third checksum changed: the replay stops at its tick.
list(GET checks 2 third)
string(REGEX MATCH "^[0-9]+" tick "${third}")
file(READ "${TEMP}/run.swinputs" text)
string(REPLACE "${third}" "${tick} check 0000000000000000000000000000000000000000000000000000000000000000" text "${text}")
file(WRITE "${TEMP}/changed.swinputs" "${text}")
run(changed 1 --user-dir "${TEMP}/changed" --replay-inputs "${TEMP}/changed.swinputs")
if(NOT output MATCHES "the world differs at tick ${tick}")
    message(FATAL_ERROR "a changed checksum wasn't reported at tick ${tick}:\n${output}")
endif()
message(STATUS "a changed checksum stops the replay at tick ${tick}")
