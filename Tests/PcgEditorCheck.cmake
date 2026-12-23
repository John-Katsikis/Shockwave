# The Procedural graphs window (PG2, docs/Procedural.md#the-graph-window): on a copy of the
# Sample with its rocks as the startup scene, `editor --pcg-graph-test` drives the window's
# own code. It undoes what it changed before saving, so the graph's file must be as it was.
#   -DEDITOR=editor -DPLAYER=player -DPROJECT=Games/Sample -DTEMP=dir
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
file(COPY "${PROJECT}/" DESTINATION "${TEMP}/Sample" PATTERN "Saved" EXCLUDE)
set(project "${TEMP}/Sample")
file(READ "${project}/Sample.swproject" text)
string(REPLACE "Scenes/main.swscene" "Scenes/pcg.swscene" changed "${text}")
if(changed STREQUAL text)
    message(FATAL_ERROR "the Sample's startup scene has moved: fix this test")
endif()
file(WRITE "${project}/Sample.swproject" "${changed}")
set(graph "Content/Procedural/Rocks.swpcg")
execute_process(COMMAND "${EDITOR}" "${project}/Sample.swproject" --prefs "${TEMP}/prefs"
                        --pcg-graph Procedural/Rocks.swpcg --pcg-graph-test
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR NOT out MATCHES "procedural graph editor: previewed [0-9]+, .*; ok")
    message(FATAL_ERROR "editor --pcg-graph-test: exit ${result}\n${out}\n${err}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files --ignore-eol "${PROJECT}/${graph}" "${project}/${graph}"
                RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    file(READ "${project}/${graph}" text)
    message(FATAL_ERROR "saving a graph with every change undone changed it:\n${text}")
endif()
execute_process(COMMAND "${PLAYER}" --project "${project}/Sample.swproject" --pcg Procedural/Rocks.swpcg --dump
                RESULT_VARIABLE result OUTPUT_VARIABLE info ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "player --pcg on the saved graph: exit ${result}\n${info}\n${err}")
endif()
message(STATUS "procedural graph editor: previewed, inspected, undone, saved and generated")
