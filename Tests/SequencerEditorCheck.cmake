# The editor's Sequencer panel (CN4, docs/Sequences.md#the-sequencer-panel): on a copy of the
# sequence fixtures, `editor --sequencer Sequences/spin.swsequence --sequencer-test` scrubs
# the sequence with the panel's own code, binds an entity, adds a track, keys, an event,
# undoes and redoes, ends the preview (the scene must be exactly as before) and saves. Then
# the saved file is checked here and by the player.
#   -DEDITOR=editor -DPLAYER=player -DFIXTURE=Tests/fixtures/sequence -DTEMP=dir
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
file(COPY "${FIXTURE}/" DESTINATION "${TEMP}/sequence")
set(project "${TEMP}/sequence")
set(file "${project}/Content/Sequences/spin.swsequence")
execute_process(COMMAND "${EDITOR}" "${project}/Sequence.swproject" --prefs "${TEMP}/prefs"
                        --sequencer Sequences/spin.swsequence --sequencer-test
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR NOT out MATCHES "sequencer: .*; ok")
    message(FATAL_ERROR "editor --sequencer-test: exit ${result}\n${out}\n${err}")
endif()
file(READ "${file}" text)
foreach(want "bind sun entity \"Sun\"" "track sun Transform.scale" "event 0.5 panel_event")
    string(FIND "${text}" "${want}" at)
    if(at LESS 0)
        message(FATAL_ERROR "the saved sequence lacks \"${want}\":\n${text}")
    endif()
endforeach()
execute_process(COMMAND "${PLAYER}" --project "${project}/Sequence.swproject" --renderer null
                        --sequences Sequences/spin.swsequence
                RESULT_VARIABLE result OUTPUT_VARIABLE info ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "player --sequences on the saved file: exit ${result}\n${info}\n${err}")
endif()
message(STATUS "sequencer: saved with the panel's binding, track and event\n${info}")
