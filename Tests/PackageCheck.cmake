# Packages the sample through the real CLI and checks the result stands on its own:
# the files players need are there (textures compressed), developer files aren't, and
# the packaged player passes its own --check. No build (ctest runs inside the build) and no archive.
# The test's own SDL_VIDEO_DRIVER (SHOCKWAVE_TEST_VIDEO_DRIVER), offscreen by default.
include(${CMAKE_CURRENT_LIST_DIR}/PackageLayout.cmake)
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
set(package_output "${output}")
package_content(content "${package}")
foreach(file ShockwaveSample README.txt)
    if(NOT EXISTS "${package}/${file}")
        message(FATAL_ERROR "The package is missing ${file}")
    endif()
endforeach()
foreach(file Binaries/ShockwaveSample Binaries/shockwave-package.txt
        Binaries/modules/game_sample${LIBRARY_SUFFIX} Binaries/plugins/renderer_vulkan${LIBRARY_SUFFIX}
        Binaries/icon.png Game/Sample.swproject
        Game/Scenes/main.swscene Game/Config/Input.swinput Licenses/Shockwave-LICENSE.txt)
    if(NOT EXISTS "${content}/${file}")
        message(FATAL_ERROR "The package is missing ${file}")
    endif()
endforeach()
foreach(file Game/Source Game/Tools Game/Saved/SaveGames Game/CMakeLists.txt Game/.gitignore)
    if(EXISTS "${content}/${file}")
        message(FATAL_ERROR "The package shouldn't ship ${file}")
    endif()
endforeach()
# Textures ship compressed, so players' machines don't compress them; nothing else in
# Saved/ ships.
file(GLOB shipped_textures "${content}/Game/Saved/Cache/Textures/*.ktx2")
file(GLOB_RECURSE shipped_saved RELATIVE "${content}/Game/Saved" "${content}/Game/Saved/*")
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
    if(NOT kept OR EXISTS "${content}/Binaries/shockwave-symbols.txt" OR symbols MATCHES "^${package}/")
        message(FATAL_ERROR "The kept symbols should hold the program, outside the package: ${symbols}")
    endif()
endif()
# Started from elsewhere, the packaged player still finds its own project.
execute_process(COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEO_DRIVER=${video} SDL_AUDIO_DRIVER=dummy
        "${content}/Binaries/ShockwaveSample" --check --user-dir "${TEMP}/user"
    WORKING_DIRECTORY "${TEMP}" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT result EQUAL 0 OR NOT output MATCHES "0 problems")
    message(FATAL_ERROR "The packaged game's --check failed (${result}):\n${output}\n${errors}")
endif()
# Each desktop's own way in (docs/Packaging.md#platforms), with the Sample's icon.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    # A signed .app holding everything, which still runs when moved on its own.
    if(NOT package_output MATCHES "\napp ([^\n]+)")
        message(FATAL_ERROR "No .app in the output:\n${package_output}")
    endif()
    set(app "${CMAKE_MATCH_1}")
    file(READ "${app}/Contents/Info.plist" plist)
    foreach(expected "<string>dev.shockwave.sample</string>" "<string>ShockwaveSample.icns</string>"
            "<string>Shockwave Sample</string>" "<key>CFBundleExecutable</key>")
        if(NOT plist MATCHES "${expected}")
            message(FATAL_ERROR "Info.plist lacks ${expected}:\n${plist}")
        endif()
    endforeach()
    file(READ "${app}/Contents/Resources/ShockwaveSample.icns" icns LIMIT 4 HEX)
    if(NOT icns STREQUAL "69636e73")   # "icns"
        message(FATAL_ERROR "The .app has no .icns icon")
    endif()
    execute_process(COMMAND codesign --verify --strict "${app}" RESULT_VARIABLE signed ERROR_VARIABLE why)
    if(NOT signed EQUAL 0)
        message(FATAL_ERROR "The .app's signature doesn't verify: ${why}")
    endif()
    file(COPY "${app}" DESTINATION "${TEMP}/Applications")
    get_filename_component(app_name "${app}" NAME)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEO_DRIVER=${video} SDL_AUDIO_DRIVER=dummy
            "${TEMP}/Applications/${app_name}/Contents/MacOS/ShockwaveSample" --check --user-dir "${TEMP}/user"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0 OR NOT out MATCHES "0 problems")
        message(FATAL_ERROR "The .app moved on its own didn't run (${result}):\n${out}\n${err}")
    endif()
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    # The launcher adds and removes a menu entry in the user's own folders.
    set(data "${TEMP}/xdg data")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "XDG_DATA_HOME=${data}" "${package}/ShockwaveSample"
            --install-menu-entry RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(entry "${data}/applications/dev.shockwave.sample.desktop")
    if(NOT result EQUAL 0 OR NOT EXISTS "${entry}"
       OR NOT EXISTS "${data}/icons/hicolor/256x256/apps/dev.shockwave.sample.png")
        message(FATAL_ERROR "--install-menu-entry didn't add the entry and icon (${result}):\n${out}\n${err}")
    endif()
    file(READ "${entry}" desktop)
    foreach(expected "Name=Shockwave Sample" "Exec=\"${package}/ShockwaveSample\"" "Icon=dev.shockwave.sample"
            "Categories=Game;")
        string(FIND "${desktop}" "${expected}" at)
        if(at LESS 0)
            message(FATAL_ERROR "The menu entry lacks ${expected}:\n${desktop}")
        endif()
    endforeach()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "XDG_DATA_HOME=${data}" "${package}/ShockwaveSample"
            --remove-menu-entry RESULT_VARIABLE result)
    if(NOT result EQUAL 0 OR EXISTS "${entry}")
        message(FATAL_ERROR "--remove-menu-entry left ${entry}")
    endif()
endif()
# The archive players download: a .zip on Windows and macOS, a .tar.gz on Linux.
execute_process(COMMAND "${PLAYER}" --package --project "${PROJECT}" --no-build --output "${TEMP}/archived"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(archive_suffix "tar\\.gz")
else()
    set(archive_suffix "zip")
endif()
if(NOT result EQUAL 0 OR NOT output MATCHES "\narchive ([^\n]+\\.${archive_suffix})\n")
    message(FATAL_ERROR "No ${archive_suffix} archive (${result}):\n${output}\n${errors}")
endif()
if(NOT EXISTS "${CMAKE_MATCH_1}")
    message(FATAL_ERROR "The archive isn't where the output says: ${CMAKE_MATCH_1}")
endif()

# A broken settings file stops packaging with the file and line.
set(project_copy "${TEMP}/Project")
get_filename_component(project_dir "${PROJECT}" DIRECTORY)
file(COPY "${project_dir}/Sample.swproject" "${project_dir}/Scenes" DESTINATION "${project_copy}")
file(COPY "${project_dir}/Content/Circuits" DESTINATION "${project_copy}/Content")   # game_circuit must exist
file(WRITE "${project_copy}/Config/Package.swpackage" "shockwave_package 1\nicno \"x.png\"\n")
execute_process(COMMAND "${PLAYER}" --package --project "${project_copy}/Sample.swproject" --no-build
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(result EQUAL 0 OR NOT errors MATCHES "Package.swpackage:2: unknown key 'icno'")
    message(FATAL_ERROR "A broken settings file should fail (${result}):\n${output}\n${errors}")
endif()
file(REMOVE_RECURSE "${TEMP}")
