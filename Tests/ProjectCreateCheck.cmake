if(EXISTS "${TEMP}")
    message(FATAL_ERROR "Test destination must not already exist: ${TEMP}")
endif()
execute_process(COMMAND "${PLAYER}" --new-project "${TEMP}" --name "CLI Starter" --module cli_starter
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Project creation failed: ${out}\n${err}")
endif()
file(READ "${TEMP}/CLIStarter.swproject" manifest)
file(READ "${TEMP}/Source/Game.cpp" source)
if(NOT manifest MATCHES "cli_starter" OR NOT source MATCHES "cli_starter" OR source MATCHES "@GAME_MODULE@")
    message(FATAL_ERROR "Starter has inconsistent module ownership")
endif()
# The effect library (PT5) comes with it, and its bundles check clean in the new project.
if(NOT EXISTS "${TEMP}/Content/Effects/Library/grenade.swfx" OR
   NOT EXISTS "${TEMP}/Content/Effects/Library/Texture/smoke_normal.png" OR
   NOT EXISTS "${TEMP}/Content/Audio/Library/explosion.wav" OR
   NOT EXISTS "${TEMP}/Content/Decals/Library/scorch.swmaterial")
    message(FATAL_ERROR "The new project has no effect library")
endif()
execute_process(COMMAND "${PLAYER}" --effect-info "${TEMP}/Content/Effects/Library/grenade.swfx"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The copied grenade bundle doesn't read: ${out}\n${err}")
endif()
execute_process(COMMAND "${PLAYER}" --new-project "${TEMP}-bare" --name Bare --no-effect-library
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR EXISTS "${TEMP}-bare/Content/Effects/Library")
    message(FATAL_ERROR "--no-effect-library didn't leave the library out: ${out}\n${err}")
endif()
if(NOT EXISTS "${TEMP}/Content/Procedural/Library/Forest.swpcg" OR
   NOT EXISTS "${TEMP}/Content/Procedural/Library/Placeholders/Tree.swprefab" OR
   NOT EXISTS "${TEMP}-bare/Content/Procedural/Library/Forest.swpcg")
    message(FATAL_ERROR "The new project has no procedural library (PG6)")
endif()
file(REMOVE_RECURSE "${TEMP}-bare")
execute_process(COMMAND "${PLAYER}" --new-project "${TEMP}-bare" --name Bare --no-procedural-library
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR EXISTS "${TEMP}-bare/Content/Procedural" OR
   NOT EXISTS "${TEMP}-bare/Content/Effects/Library")
    message(FATAL_ERROR "--no-procedural-library left out the wrong things: ${out}\n${err}")
endif()
file(REMOVE_RECURSE "${TEMP}-bare")
file(WRITE "${TEMP}/keep.txt" "user content")
execute_process(COMMAND "${PLAYER}" --new-project "${TEMP}" --name Replacement
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 1 OR NOT EXISTS "${TEMP}/keep.txt")
    message(FATAL_ERROR "Occupied destination was not safely rejected: ${out}\n${err}")
endif()
file(REMOVE_RECURSE "${TEMP}")
