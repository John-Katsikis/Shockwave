# Packages the sample through the real CLI and checks the result stands on its own:
# the files players need are there (textures compressed), developer files aren't, and
# the packaged player passes its own --check. No build (ctest runs inside the build) and no archive.
# The test's own SDL_VIDEO_DRIVER (SHOCKWAVE_TEST_VIDEO_DRIVER), offscreen by default.
include("${CMAKE_CURRENT_LIST_DIR}/PackageLayout.cmake")
set(video "$ENV{SDL_VIDEO_DRIVER}")
if(NOT video)
    set(video offscreen)
endif()
file(REMOVE_RECURSE "${TEMP}")
execute_process(COMMAND "${PLAYER}" --package --project "${PROJECT}" --no-build --no-archive --output "${TEMP}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT result EQUAL 0 OR NOT output MATCHES "package ([^\n]+)")
    message(FATAL_ERROR "player --package failed (${result}):\n${output}\n${errors}")
endif()
set(package "${CMAKE_MATCH_1}")
package_layout(PACKAGE "${package}")
set(game "${PACKAGE_GAME}")
foreach(file "${package}/ShockwaveSample" "${package}/README.txt" "${PACKAGE_BIN}/ShockwaveSample"
        "${PACKAGE_DATA}/shockwave-package.txt" "${PACKAGE_BIN}/modules/game_sample${LIBRARY_SUFFIX}"
        "${PACKAGE_BIN}/plugins/renderer_vulkan${LIBRARY_SUFFIX}" "${PACKAGE_DATA}/shaders" "${PACKAGE_DATA}/fonts"
        "${game}/Sample.swproject" "${game}/Scenes/main.swscene" "${game}/Config/Input.swinput"
        "${package}/Licenses/Shockwave-LICENSE.txt")
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "The package is missing ${file}")
    endif()
endforeach()
# The Sample's icon (Package.swpackage), in this platform's forms.
if(APPLE)
    file(GLOB apps LIST_DIRECTORIES true "${package}/*.app")
    if(NOT apps OR NOT EXISTS "${PACKAGE_DATA}/ShockwaveSample.icns" OR NOT EXISTS "${PACKAGE_BIN}/../Info.plist")
        message(FATAL_ERROR "The Mac package should be an app with its Info.plist and icon: ${apps}")
    endif()
    file(READ "${PACKAGE_BIN}/../Info.plist" plist)
    if(NOT plist MATCHES "<key>CFBundleExecutable</key><string>ShockwaveSample</string>"
       OR NOT plist MATCHES "<key>CFBundleIconFile</key><string>ShockwaveSample.icns</string>")
        message(FATAL_ERROR "The app's Info.plist doesn't name its program and icon:\n${plist}")
    endif()
else()
    foreach(file icon.png icon.bmp)
        if(NOT EXISTS "${PACKAGE_DATA}/${file}")
            message(FATAL_ERROR "The package is missing the icon's ${file}")
        endif()
    endforeach()
endif()
foreach(file Source Tools Saved/SaveGames CMakeLists.txt .gitignore)
    if(EXISTS "${game}/${file}")
        message(FATAL_ERROR "The package shouldn't ship ${file}")
    endif()
endforeach()
# Textures ship compressed, so players' machines don't compress them; nothing else in
# Saved/ ships.
file(GLOB shipped_textures "${game}/Saved/Cache/Textures/*.ktx2")
file(GLOB_RECURSE shipped_saved RELATIVE "${game}/Saved" "${game}/Saved/*")
list(LENGTH shipped_textures texture_count)
list(FILTER shipped_saved EXCLUDE REGEX "^Cache/Textures/[^/]+\\.ktx2$")
if(texture_count EQUAL 0 OR shipped_saved)
    message(FATAL_ERROR "The package should ship compressed textures and nothing else from Saved: ${shipped_saved}")
endif()
# Linux strips symbols, keeping full copies by build ID beside the package (never in it).
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    if(NOT output MATCHES "\nsymbols ([^\n]+)")
        message(FATAL_ERROR "The package kept no symbols beside it:\n${output}")
    endif()
    set(symbols "${CMAKE_MATCH_1}")
    if(NOT EXISTS "${symbols}/shockwave-symbols.txt")
        message(FATAL_ERROR "The kept symbols have no marker: ${symbols}")
    endif()
    file(GLOB kept "${symbols}/*/ShockwaveSample")
    if(NOT kept OR EXISTS "${PACKAGE_BIN}/shockwave-symbols.txt" OR symbols MATCHES "^${package}/")
        message(FATAL_ERROR "The kept symbols should hold the program, outside the package: ${symbols}")
    endif()
endif()
# Started from elsewhere, the packaged player still finds its own project.
execute_process(COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEO_DRIVER=${video} SDL_AUDIO_DRIVER=dummy
        "${PACKAGE_BIN}/ShockwaveSample" --check --user-dir "${TEMP}/user"
    WORKING_DIRECTORY "${TEMP}" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT result EQUAL 0 OR NOT output MATCHES "0 problems")
    message(FATAL_ERROR "The packaged game's --check failed (${result}):\n${output}\n${errors}")
endif()
# Linux: the launcher puts the game in the desktop's app menu, with its icon, and takes it out.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(share "${TEMP}/share")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "XDG_DATA_HOME=${share}" "${package}/ShockwaveSample"
            --install-desktop-entry
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    set(entry "${share}/applications/shockwave.sample.desktop")
    if(NOT result EQUAL 0 OR NOT EXISTS "${entry}" OR NOT EXISTS "${share}/icons/hicolor/256x256/apps/shockwave.sample.png")
        message(FATAL_ERROR "--install-desktop-entry failed (${result}):\n${output}\n${errors}")
    endif()
    file(READ "${entry}" text)
    if(NOT text MATCHES "\nName=Shockwave Sample\n" OR NOT text MATCHES "\nExec=\"${package}/ShockwaveSample\"\n"
       OR NOT text MATCHES "\nIcon=shockwave.sample\n")
        message(FATAL_ERROR "The desktop entry is wrong:\n${text}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "XDG_DATA_HOME=${share}" "${package}/ShockwaveSample"
            --remove-desktop-entry RESULT_VARIABLE result OUTPUT_QUIET)
    if(NOT result EQUAL 0 OR EXISTS "${entry}")
        message(FATAL_ERROR "--remove-desktop-entry left ${entry}")
    endif()
endif()
# A broken settings file stops packaging with the file and line.
set(project_copy "${TEMP}/Project")
get_filename_component(project_dir "${PROJECT}" DIRECTORY)
file(COPY "${project_dir}/Sample.swproject" "${project_dir}/Scenes" DESTINATION "${project_copy}")
file(COPY "${project_dir}/Content/Circuits" DESTINATION "${project_copy}/Content")   # game_circuit must exist
file(WRITE "${project_copy}/Config/Package.swpackage" "shockwave_package 1\nicons \"x.png\"\n")
execute_process(COMMAND "${PLAYER}" --package --project "${project_copy}/Sample.swproject" --no-build
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(result EQUAL 0 OR NOT errors MATCHES "Package.swpackage:2: unknown key 'icons'")
    message(FATAL_ERROR "A broken settings file should fail (${result}):\n${output}\n${errors}")
endif()
file(REMOVE_RECURSE "${TEMP}")
