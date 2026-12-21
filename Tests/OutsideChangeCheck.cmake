# The editor notices outside changes (TW5, docs/TeamWorkflow.md#outside-changes): on a copy of the
# sequence fixture, `editor <project> --outside-change-test` has another "program" rewrite the
# open scene at frame 30; the editor reloads it with the selection kept and says so, then a
# second outside change with an unsaved edit stops Save until Keep mine.
#   -DEDITOR=editor -DFIXTURE=Tests/fixtures/sequence -DTEMP=dir
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
file(COPY "${FIXTURE}/" DESTINATION "${TEMP}/project")
set(project "${TEMP}/project")
execute_process(COMMAND "${EDITOR}" "${project}/Sequence.swproject" --prefs "${TEMP}/prefs" --outside-change-test
                        --frames 120
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR NOT out MATCHES "outside change: .*; ok")
    message(FATAL_ERROR "editor --outside-change-test: exit ${result}\n${out}\n${err}")
endif()
if(NOT "${out}${err}" MATCHES "cut.swscene changed on disk and was reloaded")
    message(FATAL_ERROR "the editor's log lacks the reload line:\n${out}\n${err}")
endif()
message(STATUS "${out}")
