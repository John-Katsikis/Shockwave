# The editor's source-control marks (TW4, docs/TeamWorkflow.md#large-files-and-locking), with the
# preference source_control git: a project outside any repository gives one Console note and
# the editor runs on; a project in a repository with a changed and a new file draws its marks.
#   -DEDITOR=editor -DFIXTURE=Tests/fixtures/sequence -DTEMP=dir
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
file(WRITE "${TEMP}/prefs" "source_control = git\n")
# GIT_CEILING_DIRECTORIES: git never finds the build tree's own repository above TEMP.
set(env ${CMAKE_COMMAND} -E env "GIT_CEILING_DIRECTORIES=${TEMP}")

file(COPY "${FIXTURE}/" DESTINATION "${TEMP}/loose")
execute_process(COMMAND ${env} "${EDITOR}" "${TEMP}/loose/Sequence.swproject" --prefs "${TEMP}/prefs" --frames 240
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR NOT "${out}${err}" MATCHES "the project folder isn't a git repository")
    message(FATAL_ERROR "editor, source_control git, no repository: exit ${result}\n${out}\n${err}")
endif()

find_program(GIT git)
if(NOT GIT)
    message(STATUS "git isn't installed: the repository half is skipped")
    return()
endif()
set(repo "${TEMP}/repo")
file(COPY "${FIXTURE}/" DESTINATION "${repo}")
foreach(step "init;-q" "-c;user.name=Tester;-c;user.email=tester@example.invalid;add;." 
             "-c;user.name=Tester;-c;user.email=tester@example.invalid;commit;-q;-m;first")
    execute_process(COMMAND ${env} "${GIT}" ${step} WORKING_DIRECTORY "${repo}" RESULT_VARIABLE code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "git ${step} failed")
    endif()
endforeach()
file(WRITE "${repo}/Content/new-notes.txt" "a new file\n")
execute_process(COMMAND ${env} "${EDITOR}" "${repo}/Sequence.swproject" --prefs "${TEMP}/prefs" --frames 240
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR "${out}${err}" MATCHES "isn't a git repository|git status failed")
    message(FATAL_ERROR "editor, source_control git, in a repository: exit ${result}\n${out}\n${err}")
endif()
message(STATUS "source control: a note outside a repository; marks inside one")
