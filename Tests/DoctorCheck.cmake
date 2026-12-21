# player --doctor (TW7, docs/TeamWorkflow.md#doctor): a project with a Git LFS pointer in
# Content and scene drivers named in .gitattributes but not set up in git reports both and
# exits 1; the same project set up properly exits 0. Each project is its own git repository
# (GIT_CEILING_DIRECTORIES stops git finding the engine's) with no global or system git
# settings, so the machine's own configuration can't change the result.
#   -DPLAYER=player -DFIXTURE=Tests/fixtures/merge -DTEMP=dir
foreach(var PLAYER FIXTURE TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "DoctorCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
file(WRITE "${TEMP}/empty.gitconfig" "")
set(ENV{GIT_CEILING_DIRECTORIES} "${TEMP}")
set(ENV{GIT_CONFIG_GLOBAL} "${TEMP}/empty.gitconfig")
set(ENV{GIT_CONFIG_NOSYSTEM} "1")
find_program(GIT git)
set(attributes "*.swscene text eol=lf diff=swscene merge=swscene\n")

# project(name): a copy of the fixture, as a git repository when git is here.
function(project name)
    file(COPY "${FIXTURE}/" DESTINATION "${TEMP}/${name}")
    file(WRITE "${TEMP}/${name}/.gitattributes" "${attributes}")
    if(GIT)
        execute_process(COMMAND "${GIT}" init -q WORKING_DIRECTORY "${TEMP}/${name}" RESULT_VARIABLE result)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "git init failed in ${TEMP}/${name}")
        endif()
    endif()
endfunction()

function(doctor name expected out)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy
        "${PLAYER}" --doctor --project "${TEMP}/${name}" --renderer null
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT result EQUAL expected)
        message(FATAL_ERROR "--doctor on ${name}: exit ${result}, expected ${expected}\n${output}${errors}")
    endif()
    message(STATUS "${name}:\n${output}")
    set(${out} "${output}" PARENT_SCOPE)
endfunction()

# A clean project: no pointers; the drivers set up when git is here.
project(clean)
if(GIT)
    execute_process(COMMAND "${GIT}" config diff.swscene.command "player --diff-scene"
        WORKING_DIRECTORY "${TEMP}/clean")
    execute_process(COMMAND "${GIT}" config merge.swscene.driver "player --merge-scene %O %A %B --out %A"
        WORKING_DIRECTORY "${TEMP}/clean")
endif()
doctor(clean 0 output)
if(NOT output MATCHES "doctor: all good")
    message(FATAL_ERROR "the clean project doesn't say all good:\n${output}")
endif()

# A broken one: a pointer where a texture should be, and (with git) no drivers.
project(broken)
file(WRITE "${TEMP}/broken/Content/crate.png"
    "version https://git-lfs.github.com/spec/v1\noid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\nsize 12345\n")
doctor(broken 1 output)
if(NOT output MATCHES "FAIL  lfs pointers +1 Git LFS pointer file instead of the real ones: Content/crate.png")
    message(FATAL_ERROR "the pointer file isn't reported:\n${output}")
endif()
if(NOT output MATCHES "git lfs pull")
    message(FATAL_ERROR "the pointer failure has no fix:\n${output}")
endif()
if(GIT)
    if(NOT output MATCHES "FAIL  scene merge +[^\n]*diff.swscene.command, merge.swscene.driver")
        message(FATAL_ERROR "the missing scene drivers aren't reported:\n${output}")
    endif()
    if(NOT output MATCHES "git config merge.swscene.driver")
        message(FATAL_ERROR "the scene driver failure has no fix:\n${output}")
    endif()
else()
    message(STATUS "git isn't installed here: the scene driver half was skipped")
endif()
# --json says the same.
execute_process(COMMAND ${CMAKE_COMMAND} -E env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy
    "${PLAYER}" --doctor --project "${TEMP}/broken" --renderer null --json -
    RESULT_VARIABLE result OUTPUT_VARIABLE json)
if(NOT result EQUAL 1 OR NOT json MATCHES "\"ok\": false" OR NOT json MATCHES "\"name\": \"lfs pointers\", \"status\": \"FAIL\"")
    message(FATAL_ERROR "--doctor --json on the broken project:\n${json}")
endif()
