# The standalone player: runs a project's scenes with its game module, and the
# command-line tools (--check, --schema, --screenshot) used by people, CI and AI agents.
file(GLOB_RECURSE sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Private/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/Private/*.h)
add_executable(player ${sources})
target_include_directories(player PRIVATE Private)
target_link_libraries(player PRIVATE Shockwave::GameFramework)
target_compile_definitions(player PRIVATE SHOCKWAVE_GAME_PROJECT="${SHOCKWAVE_GAME_PROJECT}")
# The engine folder and game list, for --doctor: one generated file, so a changed list
# rebuilds only it.
set(SHOCKWAVE_BUILD_SOURCE "${CMAKE_SOURCE_DIR}")
set(SHOCKWAVE_BUILD_GAMES "${shockwave_games}")
configure_file(${CMAKE_SOURCE_DIR}/cmake/PlayerBuildInfo.cpp.in ${CMAKE_CURRENT_BINARY_DIR}/PlayerBuildInfo.cpp @ONLY)
target_sources(player PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/PlayerBuildInfo.cpp)
shockwave_link_plugins(player)
shockwave_warnings(player)
shockwave_utf8_program(player)
target_link_libraries(player PRIVATE Shockwave::Packaging Shockwave::SteamServices Shockwave::Lighting)
