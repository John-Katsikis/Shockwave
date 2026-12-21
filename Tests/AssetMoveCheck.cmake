# Rename and move assets (TW3, docs/TeamWorkflow.md#moving-assets), on a copy of Sample with
# a material added that uses the same texture as the scenes:
#   -DPLAYER=player -DPROJECT=Games/Sample -DTEMP=dir
# --dry-run changes no file; moving textures/wood.png updates the scenes, the prefab and the
# material and --check stays clean; a failure forced part-way puts every file back; moving a
# folder moves everything in it; a path in a comment is never touched.
foreach(var PLAYER PROJECT TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "AssetMoveCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
set(G "${TEMP}/Sample")
file(COPY "${PROJECT}/" DESTINATION "${G}" PATTERN "Saved" EXCLUDE)
file(MAKE_DIRECTORY "${G}/Content/materials")
file(WRITE "${G}/Content/materials/crate.swmaterial"
     "swmaterial 1\n# was textures/wood.png before the art pass\nbase_color 1 1 1 1\ntexture base_color \"textures/wood.png\"\n")
set(headless SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy)

function(run expect)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} ${RUN_ENV} "${PLAYER}" --project "${G}"
                            --renderer null ${ARGN}
        WORKING_DIRECTORY "${TEMP}" RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL expect)
        string(REPLACE ";" " " shown "${ARGN}")
        message(FATAL_ERROR "${shown}: expected exit ${expect}, got ${code}:\n${out}\n${err}")
    endif()
    set(out_text "${out}${err}" PARENT_SCOPE)
endfunction()
# A hash of every file of the project but Saved (which the player writes logs into).
function(tree_hash result)
    file(GLOB_RECURSE files RELATIVE "${G}" "${G}/*")
    list(SORT files)
    set(all "")
    foreach(f ${files})
        if(f MATCHES "^Saved/")
            continue()
        endif()
        file(SHA256 "${G}/${f}" h)
        string(APPEND all "${f} ${h}\n")
    endforeach()
    string(SHA256 digest "${all}")
    set(${result} "${digest}" PARENT_SCOPE)
endfunction()
function(expect_file file pattern what)
    file(READ "${G}/${file}" text)
    if(NOT text MATCHES "${pattern}")
        message(FATAL_ERROR "${what}: expected \"${pattern}\" in ${file}:\n${text}")
    endif()
endfunction()

run(0 --check)
tree_hash(start)
# A dry run plans and changes nothing.
run(0 --move-asset textures/wood.png textures/timber/wood.png --dry-run)
if(NOT out_text MATCHES "references in [0-9]+ files will be updated")
    message(FATAL_ERROR "the dry run printed no plan:\n${out_text}")
endif()
tree_hash(after_dry)
if(NOT start STREQUAL after_dry)
    message(FATAL_ERROR "--dry-run changed files")
endif()

# A failure forced after one file is written puts every file back.
set(RUN_ENV SHOCKWAVE_TEST_ASSET_MOVE_FAIL_AFTER=1)
run(1 --move-asset textures/wood.png textures/timber/wood.png)
set(RUN_ENV "")
tree_hash(after_fail)
if(NOT start STREQUAL after_fail)
    message(FATAL_ERROR "a failed move left files changed:\n${out_text}")
endif()

# The real move: two scenes, the prefab and the material follow; the comment doesn't.
run(0 --move-asset textures/wood.png textures/timber/wood.png --json -)
foreach(f "Scenes/main.swscene" "Scenes/shadows.swscene" "Content/Prefabs/Crate stack.swprefab")
    expect_file("${f}" "textures/timber/wood.png" "a scene or prefab using the texture")
endforeach()
expect_file("Content/materials/crate.swmaterial" "texture base_color \"textures/timber/wood.png\"" "the material")
expect_file("Content/materials/crate.swmaterial" "# was textures/wood.png before" "the comment, untouched")
if(EXISTS "${G}/Content/textures/wood.png" OR NOT EXISTS "${G}/Content/textures/timber/wood.png")
    message(FATAL_ERROR "the texture didn't move")
endif()
run(0 --check)

# A folder moves as a whole; a scene naming its files follows, and Input.swinput's comment
# naming Content/UI/menu.rml isn't a reference.
run(0 --move-asset UI screens/ui)
if(EXISTS "${G}/Content/UI" OR NOT EXISTS "${G}/Content/screens/ui/hud.rml" OR NOT EXISTS "${G}/Content/screens/ui/menu.rcss")
    message(FATAL_ERROR "the folder didn't move as a whole")
endif()
expect_file("Scenes/main.swscene" "document \"screens/ui/hud.rml\"" "the scene's UI document")
expect_file("Config/Input.swinput" "Content/UI/menu.rml" "a comment naming a path")
run(0 --check)

# Refusals: the target exists, the source is missing, a path leaves Content.
run(1 --move-asset textures/bricks.png textures/timber/wood.png)
run(1 --move-asset textures/nothing.png textures/b.png)
run(1 --move-asset textures/bricks.png ../bricks.png)
message(STATUS "asset move: dry run, forced failure, files and a folder moved, refusals")
