# Line endings (TW4, docs/TeamWorkflow.md#line-endings): a Windows checkout can give every
# text file "\r\n". On a copy of each game with every Shockwave text format converted,
# player --check finds nothing new; and a scene written from such files has no "\r". Then a
# Git LFS pointer in place of a texture fails --check with a message naming it.
#   -DPLAYER=player -DSOURCE=repo -DTEMP=dir -DGAMES=Sample,ShippingDemo,Arena
foreach(var PLAYER SOURCE TEMP GAMES)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "LineEndingsCheck.cmake needs -D${var}=...")
    endif()
endforeach()
string(REPLACE "," ";" GAMES "${GAMES}")
file(REMOVE_RECURSE "${TEMP}")
set(headless SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy)
set(formats swscene swmaterial swprefab swcircuit swproject swpostprocess swbt swinput swsequence swmatgraph
    swgraphics swanim swterrain swsurfaces swstrings swlevels swfoliage swtier swpackage swnetwork swcook swai
    swrelease swlighting swreflection swprefs rml rcss)
foreach(game ${GAMES})
    set(G "${TEMP}/${game}")
    file(COPY "${SOURCE}/Games/${game}/" DESTINATION "${G}" PATTERN "Saved" EXCLUDE)
    set(count 0)
    foreach(ext ${formats})
        file(GLOB_RECURSE files "${G}/*.${ext}")
        foreach(f ${files})
            file(READ "${f}" text)
            string(REPLACE "\r\n" "\n" text "${text}")
            # file(WRITE) on Windows writes "\n" as "\r\n" itself; elsewhere it writes bytes.
            if(NOT CMAKE_HOST_WIN32)
                string(REPLACE "\n" "\r\n" text "${text}")
            endif()
            file(WRITE "${f}" "${text}")
            if(count EQUAL 0)   # the file really has "\r\n", once
                file(READ "${f}" hex HEX)
                if(NOT hex MATCHES "^(..)*0d0a" OR hex MATCHES "^(..)*0d0d")
                    message(FATAL_ERROR "converting ${f} to \\r\\n didn't give single \\r\\n line endings")
                endif()
            endif()
            math(EXPR count "${count} + 1")
        endforeach()
    endforeach()
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null --check
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "${game} with \\r\\n line endings: --check exit ${code}\n${out}\n${err}")
    endif()
    # A scene read from "\r\n" files and written again has plain "\n".
    file(GLOB scenes "${G}/Scenes/*.swscene")
    list(GET scenes 0 scene)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null
                            --assign-network-keys --scene "${scene}" --output "${TEMP}/${game}-written.swscene"
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "${game}: writing a scene failed: ${code}\n${out}\n${err}")
    endif()
    file(READ "${TEMP}/${game}-written.swscene" hex HEX)
    string(REGEX MATCH "^(..)*0d" cr "${hex}")
    if(cr)
        message(FATAL_ERROR "${game}: a written scene has \\r in it")
    endif()
    message(STATUS "${game}: ${count} text files with \\r\\n read cleanly; written scene uses \\n")
endforeach()

# Git LFS pointers (docs/TeamWorkflow.md#large-files-and-locking): a clone without Git LFS
# has small text files where the textures should be. --check names each one with what to do.
set(G "${TEMP}/lfs")
file(COPY "${SOURCE}/Games/Sample/" DESTINATION "${G}" PATTERN "Saved" EXCLUDE)
file(WRITE "${G}/Content/textures/grid.png"
    "version https://git-lfs.github.com/spec/v1\noid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\nsize 12345\n")
execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null --check
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
string(FIND "${out}" "AssetLfsPointer" at)
string(FIND "${out}" "textures/grid.png is a Git LFS pointer, not the real file. Install Git LFS and run git lfs pull." named)
if(NOT code EQUAL 1 OR at LESS 0 OR named LESS 0)
    message(FATAL_ERROR "an LFS pointer: --check exit ${code}, expected 1 naming the pointer\n${out}\n${err}")
endif()
message(STATUS "an LFS pointer texture: --check names it and exits 1")
