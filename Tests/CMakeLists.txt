# Every test here needs a TIMEOUT and a label (checked at the end of this folder).
cmake_language(DEFER CALL shockwave_check_tests)
add_executable(ecs_test EcsTest.cpp)
target_link_libraries(ecs_test PRIVATE Shockwave::Physics)
shockwave_warnings(ecs_test)
add_test(NAME ecs COMMAND ecs_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(ecs PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(prefab_test PrefabTest.cpp)
target_link_libraries(prefab_test PRIVATE Shockwave::Engine)
shockwave_warnings(prefab_test)
add_test(NAME prefab COMMAND prefab_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(prefab PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(ui_theme_test UiThemeTest.cpp)
target_link_libraries(ui_theme_test PRIVATE Shockwave::UI)
add_test(NAME ui_theme COMMAND ui_theme_test ${CMAKE_SOURCE_DIR}
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(ui_theme PROPERTIES TIMEOUT 60 LABELS unit)

# Packaging: settings files, and a whole package made and run through the CLI.
# Tests labelled gpu need a Vulkan driver; `ctest -LE gpu` runs the rest.
add_executable(package_test PackageTest.cpp)
target_link_libraries(package_test PRIVATE Shockwave::Packaging)
shockwave_warnings(package_test)
add_test(NAME package COMMAND package_test)
set_tests_properties(package PROPERTIES TIMEOUT 60 LABELS unit)
if(SHOCKWAVE_MODULAR AND NOT WIN32 AND TARGET game_sample)
    add_test(NAME package_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/PackageCLI
        -DLIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/PackageCheck.cmake)
    set_tests_properties(package_cli PROPERTIES TIMEOUT 120 LABELS gpu)
    # Per-user folders for an installed game (S01, docs/UserPaths.md); no GPU needed.
    add_test(NAME user_paths_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/UserPathsCLI
        -P ${CMAKE_CURRENT_SOURCE_DIR}/UserPathsCheck.cmake)
    set_tests_properties(user_paths_cli PROPERTIES TIMEOUT 180 LABELS integration)
endif()
# The graphics overhaul packaged (G13/A10): baked, captured, packaged, then the packaged game
# must render every graphics feature exactly as the project does.
if(SHOCKWAVE_MODULAR AND NOT WIN32 AND TARGET game_sample)
    add_test(NAME graphics_package_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsPackage
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsPackageCheck.cmake)
    set_tests_properties(graphics_package_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
endif()

# The release contract (S00, docs/Release.md): Config/Release.swrelease and its gates.
add_executable(release_test ReleaseTest.cpp)
target_link_libraries(release_test PRIVATE Shockwave::Projects)
shockwave_warnings(release_test)
add_test(NAME release COMMAND release_test)
set_tests_properties(release PROPERTIES TIMEOUT 60 LABELS unit)

# The graphics release tier (S10, docs/ReleaseTier.md): the .swtier format, its checks
# against the presets, the release gate, and every preset drawing at native resolution.
add_executable(release_tier_test ReleaseTierTest.cpp)
target_link_libraries(release_tier_test PRIVATE Shockwave::Projects Shockwave::Engine)
shockwave_warnings(release_tier_test)
add_test(NAME release_tier COMMAND release_tier_test)
set_tests_properties(release_tier PROPERTIES TIMEOUT 60 LABELS unit)

# Performance budgets, records and the gate (S10, docs/Performance.md): percentiles,
# contract version 2, .swperf records and which of them count.
add_executable(performance_test PerformanceTest.cpp)
target_link_libraries(performance_test PRIVATE Shockwave::Projects Shockwave::Engine)
shockwave_warnings(performance_test)
add_test(NAME performance COMMAND performance_test)
# Install records and platform gates (S13, docs/Release.md#platforms).
add_executable(install_record_test InstallRecordTest.cpp)
target_link_libraries(install_record_test PRIVATE Shockwave::Projects Shockwave::Packaging)
shockwave_warnings(install_record_test)
add_test(NAME install_records COMMAND install_record_test)
set_tests_properties(install_records PROPERTIES TIMEOUT 60 LABELS unit)
# Release rehearsals and their gate (S15, docs/ReleaseRehearsal.md).
add_executable(rehearsal_test RehearsalTest.cpp)
target_link_libraries(rehearsal_test PRIVATE Shockwave::Projects)
shockwave_warnings(rehearsal_test)
add_test(NAME release_rehearsal COMMAND rehearsal_test)
set_tests_properties(release_rehearsal PROPERTIES TIMEOUT 60 LABELS unit)
set_tests_properties(performance PROPERTIES TIMEOUT 60 LABELS unit)
# The graphics release tier from the command line (S10 part 2, Tests/ReleaseTierCheck.cmake):
# --release-tier, --check --release and --graphics-preset fallback on a copy of Reactor Run.
if(TARGET game_shippingdemo)
    add_test(NAME release_tier_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/ReleaseTier
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ReleaseTierCheck.cmake)
    set_tests_properties(release_tier_cli PROPERTIES TIMEOUT 300 LABELS integration)
endif()
# Input replays, the developer tool (docs/InputReplays.md, Tests/InputReplayCheck.cmake):
# record a scripted 20 s run of Reactor Run's first room, replay it, checksums agree.
if(TARGET game_shippingdemo)
    add_test(NAME input_replay COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/InputReplay
        -P ${CMAKE_CURRENT_SOURCE_DIR}/InputReplayCheck.cmake)
    set_tests_properties(input_replay PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 300 LABELS integration)
endif()
# Terrain in a real game (W1a, Tests/TerrainFlowCheck.cmake): Reactor Run's training level
# with a terrain added, through --check, its dependencies and the game's whole-run flow.
if(TARGET game_shippingdemo)
    add_test(NAME terrain_flow COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DGAME=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTERRAIN=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics/Content/terrain
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/TerrainFlow
        -P ${CMAKE_CURRENT_SOURCE_DIR}/TerrainFlowCheck.cmake)
    set_tests_properties(terrain_flow PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS integration)
endif()
# Foliage in a real game (W2a, Tests/FoliageCheck.cmake): the meadow in Reactor Run's
# training level through --check and its dependencies, and --check catching broken foliage.
if(TARGET game_shippingdemo)
    add_test(NAME foliage_check COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DGAME=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/FoliageCheck
        -P ${CMAKE_CURRENT_SOURCE_DIR}/FoliageCheck.cmake)
    set_tests_properties(foliage_check PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 300 LABELS integration)
endif()
# player --perf-run on Reactor Run (two laps of the tour, null renderer) and the gate
# reading its records (Tests/PerformanceCheck.cmake). It proves the accounting, never the
# speed: CI machines aren't release hardware.
if(TARGET game_shippingdemo)
    add_test(NAME performance_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/Performance
        -P ${CMAKE_CURRENT_SOURCE_DIR}/PerformanceCheck.cmake)
    set_tests_properties(performance_cli PROPERTIES TIMEOUT 300 LABELS integration)
endif()

# Per-user folders (S01, docs/UserPaths.md): where installed games write.
add_executable(user_paths_test UserPathsTest.cpp)
target_link_libraries(user_paths_test PRIVATE Shockwave::Platform)
shockwave_warnings(user_paths_test)
add_test(NAME user_paths COMMAND user_paths_test)
set_tests_properties(user_paths PROPERTIES TIMEOUT 60 LABELS unit)

# The level catalog (S02, docs/Levels.md): Config/Levels.swlevels and links between levels.
add_executable(level_catalog_test LevelCatalogTest.cpp)
target_link_libraries(level_catalog_test PRIVATE Shockwave::Projects)
shockwave_warnings(level_catalog_test)
add_test(NAME level_catalog COMMAND level_catalog_test)
set_tests_properties(level_catalog PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(project_test ProjectTest.cpp)
target_link_libraries(project_test PRIVATE Shockwave::GameFramework)
add_test(NAME project COMMAND project_test ${CMAKE_SOURCE_DIR}/Templates/Blank
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(project PROPERTIES TIMEOUT 60 LABELS unit)
add_test(NAME project_create_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/ProjectCreateCLI
    -P ${CMAKE_CURRENT_SOURCE_DIR}/ProjectCreateCheck.cmake)
set_tests_properties(project_create_cli PROPERTIES TIMEOUT 120 LABELS integration)

add_executable(save_game_test SaveGameTest.cpp)
target_link_libraries(save_game_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(save_game_test)
add_test(NAME save_games COMMAND save_game_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(save_games PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 60 LABELS unit)
# Level lifetime (S03): LevelHost travel, counted lifecycles, failures, stale requests and
# refs, redirect cycles and editor-style Play cycles, without a window.
add_executable(level_lifetime_test LevelLifetimeTest.cpp)
target_link_libraries(level_lifetime_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(level_lifetime_test)
add_test(NAME level_lifetime COMMAND level_lifetime_test)
set_tests_properties(level_lifetime PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)
# Campaign saves (S06): travel with saves, migrations, durable writes, checkpoints and
# completions, destroyed entities that stay gone. Without a window.
add_executable(save_campaign_test SaveCampaignTest.cpp)
target_link_libraries(save_campaign_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(save_campaign_test)
foreach(part travel migration durability checkpoints destroyed)
    add_test(NAME save_${part} COMMAND save_campaign_test ${part})
    set_tests_properties(save_${part} PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)
endforeach()

# Level travel (S05): tickets, phases, cancel and failures (level_travel); game.flow() and
# the Level.* circuit nodes (game_flow). Without a window.
add_executable(level_travel_test LevelTravelTest.cpp)
target_link_libraries(level_travel_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(level_travel_test)
add_test(NAME level_travel COMMAND level_travel_test)
set_tests_properties(level_travel PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)
add_executable(game_flow_test GameFlowTest.cpp)
target_link_libraries(game_flow_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(game_flow_test)
add_test(NAME game_flow COMMAND game_flow_test)
set_tests_properties(game_flow PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)

# Player preferences and localization (S08, docs/Preferences.md, docs/Localization.md): the
# .swprefs format, layers and origins, apply and save kept apart, the display keep-or-revert
# (and after a crash), text catalogs, the fallback chain, placeholders and check().
add_executable(preferences_test PreferencesTest.cpp)
target_link_libraries(preferences_test PRIVATE Shockwave::Engine)
shockwave_warnings(preferences_test)
add_test(NAME player_preferences COMMAND preferences_test)
set_tests_properties(player_preferences PROPERTIES TIMEOUT 60 LABELS unit)
add_test(NAME preferences_schema COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DSCHEMA=${CMAKE_SOURCE_DIR}/docs/PreferencesSchema.md
    -P ${CMAKE_CURRENT_SOURCE_DIR}/PreferencesSchemaCheck.cmake)
set_tests_properties(preferences_schema PROPERTIES TIMEOUT 60 LABELS unit)
# Cooking (S09, docs/Cooking.md): two cooks, and one from another folder with spaces and
# non-ASCII letters, write the same manifest; a shared dependency's change, missing,
# excluded and code-loaded files, damage after the cook, an edited manifest, an absolute
# path and the wrong target (Tests/CookCheck.cmake).
if(TARGET game_shippingdemo)
foreach(part reproducibility dependencies)
    add_test(NAME cook_${part} COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/Cook-${part}
        -DPART=${part}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/CookCheck.cmake)
    set_tests_properties(cook_${part} PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 240 LABELS integration)
endforeach()
endif()
# Release packages (S09 part 2, docs/Cooking.md#release-packages): only the cook ships, from
# a clean copy in a folder with spaces and non-ASCII letters; moved and read-only it plays
# A -> B -> save -> resume; missing code says so; a failed cook keeps the last good package.
# Packaging needs a modular build off Windows, like package_cli.
if(SHOCKWAVE_MODULAR AND NOT WIN32 AND TARGET game_shippingdemo)
    add_test(NAME package_release COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/PackageRelease
        -DLIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/PackageReleaseCheck.cmake)
    set_tests_properties(package_release PROPERTIES TIMEOUT 300 LABELS integration)
endif()
# An installed package played the hard way (S13, docs/Release.md#platforms): read-only at an
# awkward path, a clean environment, save then continue, an update from an older version and
# back, a reinstall, and the record it keeps. Also on Windows (one program, no archive), as
# CI evidence that the Windows package installs and plays on the null renderer.
if(TARGET game_shippingdemo AND (SHOCKWAVE_MODULAR OR WIN32))
    add_test(NAME installed_game_flow COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/InstalledGame
        -DLIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/InstalledGameCheck.cmake)
    set_tests_properties(installed_game_flow PROPERTIES TIMEOUT 300 LABELS "integration;installed")
endif()
# The installed-game acceptance sequence's machine-run steps (S16, docs/Acceptance.md):
# 100 menu-A-B-menu round trips that must plateau, and injected failures that must recover.
if(TARGET game_shippingdemo)
    foreach(part round_trips failures)
        add_test(NAME acceptance_${part} COMMAND ${CMAKE_COMMAND}
            -DPLAYER=$<TARGET_FILE:player>
            -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
            -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/Acceptance-${part}
            -DPART=${part}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/AcceptanceCheck.cmake)
        set_tests_properties(acceptance_${part} PROPERTIES TIMEOUT 300 LABELS integration)
    endforeach()
endif()
# The error catalog (S16, docs/ErrorCatalog.md): every code in section 24 of the plan maps to
# an engine code and a required test this build defines.
if(TARGET game_shippingdemo AND TARGET game_sample)
    add_test(NAME error_catalog COMMAND ${CMAKE_COMMAND}
        -DSOURCE=${CMAKE_SOURCE_DIR}
        -DCTEST=${CMAKE_CTEST_COMMAND}
        -DBUILD=${CMAKE_BINARY_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ErrorCatalogCheck.cmake)
    set_tests_properties(error_catalog PROPERTIES TIMEOUT 60 LABELS unit)
endif()
# The player's command line as recorded (E2, Tests/PlayerCliCheck.cmake): every flag's
# missing and wrong values, the modes that conflict and a run of each tool that needs no
# GPU give the exit code and messages in Tests/fixtures/cli/expected. Linux only: the
# recordings hold Linux paths and renderer plugin names.
if(UNIX AND NOT APPLE AND TARGET game_shippingdemo AND TARGET game_sample AND TARGET game_arena)
    add_test(NAME player_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DSOURCE=${CMAKE_SOURCE_DIR}
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/PlayerCli
        -P ${CMAKE_CURRENT_SOURCE_DIR}/PlayerCliCheck.cmake)
    set_tests_properties(player_cli PROPERTIES TIMEOUT 600 LABELS integration)
endif()
# player --check names catalog text no font can draw (Reactor Run with a Japanese catalog).
if(TARGET game_shippingdemo)
add_test(NAME localization_glyphs COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/LocalizationGlyphs
    -P ${CMAKE_CURRENT_SOURCE_DIR}/LocalizationGlyphsCheck.cmake)
set_tests_properties(localization_glyphs PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)
endif()

# Asset dependencies and residency (S04, docs/AssetResidency.md): the graph's providers,
# problems, cycles and hashes over a project made on disk; leases, budgets and level travel
# holding them, without a window.
add_executable(asset_dependencies_test AssetDependenciesTest.cpp)
target_link_libraries(asset_dependencies_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(asset_dependencies_test)
add_test(NAME asset_dependencies COMMAND asset_dependencies_test)
set_tests_properties(asset_dependencies PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(asset_residency_test AssetResidencyTest.cpp)
target_link_libraries(asset_residency_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(asset_residency_test)
add_test(NAME asset_residency COMMAND asset_residency_test)
set_tests_properties(asset_residency PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)
# Loading on demand (S04 part 2): a real AssetFolder on the null renderer's fake GPU, then Vulkan (gpu).
add_executable(asset_streaming_test AssetStreamingTest.cpp)
target_link_libraries(asset_streaming_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(asset_streaming_test)
shockwave_link_plugins(asset_streaming_test)
add_test(NAME asset_streaming COMMAND asset_streaming_test null)
set_tests_properties(asset_streaming PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 120 LABELS unit)
add_test(NAME asset_streaming_vulkan COMMAND asset_streaming_test vulkan)
set_tests_properties(asset_streaming_vulkan PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 120 LABELS gpu)

# Off really means off (S10): each optional effect turned on and off again mid-run gives back
# its pass and its GPU memory.
add_executable(effects_off_test EffectsOffTest.cpp)
target_link_libraries(effects_off_test PRIVATE Shockwave::Engine)
shockwave_warnings(effects_off_test)
shockwave_link_plugins(effects_off_test)
add_test(NAME effects_off_vulkan COMMAND effects_off_test vulkan)
set_tests_properties(effects_off_vulkan PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 180 LABELS gpu)

# Circuits (visual scripting): format, compiler checks and circuits running without a window.
add_executable(circuit_test CircuitTest.cpp)
target_link_libraries(circuit_test PRIVATE Shockwave::Circuits)
shockwave_warnings(circuit_test)
add_test(NAME circuits COMMAND circuit_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(circuits PROPERTIES TIMEOUT 120 LABELS unit)
# The gameplay systems' nodes (animation, damage, surfaces, AI, effects, replays), each run by a
# circuit in a Play session.
add_executable(circuit_gameplay_test CircuitGameplayTest.cpp)
target_link_libraries(circuit_gameplay_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(circuit_gameplay_test)
add_test(NAME circuit_gameplay COMMAND circuit_gameplay_test ${CMAKE_SOURCE_DIR}
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(circuit_gameplay PROPERTIES TIMEOUT 120 LABELS integration)

add_executable(model_test ModelTest.cpp)
target_link_libraries(model_test PRIVATE Shockwave::Engine)
add_test(NAME model_import COMMAND model_test ${CMAKE_SOURCE_DIR}
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(model_import PROPERTIES TIMEOUT 120 LABELS unit)

# F1b: the Autodesk FBX SDK against Assimp on the test FBX files. Only in a build with the
# SDK (-DSHOCKWAVE_FBXSDK=ON), so never in CI: a manual gate recorded in the pull request.
if(SHOCKWAVE_FBXSDK)
    add_executable(fbx_sdk_import_test FbxSdkImportTest.cpp)
    target_link_libraries(fbx_sdk_import_test PRIVATE Shockwave::Assets)
    shockwave_warnings(fbx_sdk_import_test)
    add_test(NAME fbx_sdk_import COMMAND fbx_sdk_import_test ${CMAKE_SOURCE_DIR})
    set_tests_properties(fbx_sdk_import PROPERTIES TIMEOUT 120 LABELS unit)
endif()

# Explicitly invoked only: needs a real Vulkan GPU/display.
add_executable(model_gpu_smoke ModelGpuSmoke.cpp)
target_link_libraries(model_gpu_smoke PRIVATE Shockwave::Engine)

add_executable(physics_test PhysicsTest.cpp)
target_link_libraries(physics_test PRIVATE Shockwave::GameFramework)
add_test(NAME physics COMMAND physics_test ${CMAKE_SOURCE_DIR}
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(physics PROPERTIES TIMEOUT 60 LABELS unit)
add_executable(cosmetic_physics_test CosmeticPhysicsTest.cpp)
target_link_libraries(cosmetic_physics_test PRIVATE Shockwave::Physics)
shockwave_warnings(cosmetic_physics_test)
add_test(NAME cosmetic_physics COMMAND cosmetic_physics_test)
set_tests_properties(cosmetic_physics PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(ragdoll_test RagdollTest.cpp)
target_link_libraries(ragdoll_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(ragdoll_test)
add_test(NAME ragdoll COMMAND ragdoll_test)
set_tests_properties(ragdoll PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(input_test InputTest.cpp)
target_link_libraries(input_test PRIVATE Shockwave::Input)
shockwave_warnings(input_test)
add_test(NAME input COMMAND input_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(input PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy" LABELS unit TIMEOUT 60)

add_executable(audio_test AudioTest.cpp)
target_link_libraries(audio_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(audio_test)
add_test(NAME audio COMMAND audio_test ${CMAKE_SOURCE_DIR})
set_tests_properties(audio PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 30 LABELS unit)
# Spatial audio twice: with Steam Audio (when this build ships libphonon) and with the
# library hidden, which must fall back to simple panning.
add_executable(spatial_audio_test SpatialAudioTest.cpp)
target_link_libraries(spatial_audio_test PRIVATE Shockwave::Audio)
shockwave_warnings(spatial_audio_test)
if(SHOCKWAVE_STEAM_AUDIO AND steamaudio_library AND EXISTS ${steamaudio_library})
    add_test(NAME spatial_audio COMMAND spatial_audio_test steam)
    set_tests_properties(spatial_audio PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 60 LABELS unit)
endif()
add_test(NAME spatial_audio_fallback COMMAND spatial_audio_test simple)
set_tests_properties(spatial_audio_fallback PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;SHOCKWAVE_PHONON=none" TIMEOUT 60 LABELS unit)
find_program(SHOCKWAVE_XVFB_RUN xvfb-run)
# Each test that starts Xvfb looks for a free display from its own number (-a -n): two
# xvfb-run -a started at once can take the same display, and one's exit then closes the
# other's (seen in parallel CI runs as audio_cli_check exiting 5). -noreset: when its last
# client leaves, Xvfb otherwise restarts and signals xvfb-run (SIGUSR1) a second time. If that
# lands in xvfb-run's clean-up, its shell takes the clean-up for failed and exits 5.
if(SHOCKWAVE_XVFB_RUN AND TARGET game_sample)
    add_test(NAME audio_cli_check COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/AudioCLI
        -DXVFB=${SHOCKWAVE_XVFB_RUN}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/AudioCheck.cmake)
    set_tests_properties(audio_cli_check PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 60 LABELS integration)
    add_test(NAME save_games_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
        -DXVFB=${SHOCKWAVE_XVFB_RUN}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/SaveGameCheck.cmake)
    set_tests_properties(save_games_cli PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS integration)
endif()

add_executable(render_graph_test RenderGraphTest.cpp)
target_link_libraries(render_graph_test PRIVATE Shockwave::RHI)
shockwave_warnings(render_graph_test)
add_test(NAME render_graph COMMAND render_graph_test)
set_tests_properties(render_graph PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(gpu_selection_test GpuSelectionTest.cpp)
target_link_libraries(gpu_selection_test PRIVATE Shockwave::Renderer)
shockwave_warnings(gpu_selection_test)
add_test(NAME gpu_selection COMMAND gpu_selection_test)
set_tests_properties(gpu_selection PROPERTIES TIMEOUT 60 LABELS unit)

add_executable(frame_pacing_test FramePacingTest.cpp)
target_link_libraries(frame_pacing_test PRIVATE Shockwave::Projects)
shockwave_warnings(frame_pacing_test)
add_test(NAME frame_pacing COMMAND frame_pacing_test ${CMAKE_SOURCE_DIR}
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
# It measures real sleeps, which shared macOS CI machines stretch by several milliseconds;
# CI runs tests labelled timing there without failing the build. It runs alone everywhere:
# busy tests beside it delay its sleeps.
set_tests_properties(frame_pacing PROPERTIES LABELS timing TIMEOUT 120 RUN_SERIAL TRUE)

# Mesh optimisation and texture compression without a GPU (docs/Optimisation.md).
add_executable(optimisation_test OptimisationTest.cpp)
target_link_libraries(optimisation_test PRIVATE Shockwave::Assets Shockwave::Projects)
shockwave_warnings(optimisation_test)
add_test(NAME optimisation COMMAND optimisation_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(optimisation PROPERTIES TIMEOUT 120 LABELS unit)

# Plugins: renderer swapping and game code hot reload (modular builds only, where they
# are libraries).
if(SHOCKWAVE_MODULAR)
    foreach(version 1 2)
        add_library(reload_module_v${version} MODULE fixtures/HotReload/ReloadModule.cpp
                    ${PROJECT_SOURCE_DIR}/Source/Runtime/GameFramework/Entry/GameModuleEntry.cpp)
        target_link_libraries(reload_module_v${version} PRIVATE Shockwave::GameFramework)
        target_compile_definitions(reload_module_v${version} PRIVATE RELOAD_VERSION=${version})
        set_target_properties(reload_module_v${version} PROPERTIES PREFIX "" DEBUG_POSTFIX ""
                              LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(reload_module_v${version} PRIVATE -fno-gnu-unique)
        endif()
    endforeach()
    add_executable(hot_reload_test HotReloadTest.cpp)
    target_link_libraries(hot_reload_test PRIVATE Shockwave::GameFramework)
    shockwave_warnings(hot_reload_test)
    add_test(NAME hot_reload COMMAND hot_reload_test $<TARGET_FILE:reload_module_v1> $<TARGET_FILE:reload_module_v2>)
    set_tests_properties(hot_reload PROPERTIES TIMEOUT 120 LABELS integration)

    add_executable(renderer_swap_test RendererSwapTest.cpp)
    target_link_libraries(renderer_swap_test PRIVATE Shockwave::Engine)
    shockwave_warnings(renderer_swap_test)
    shockwave_link_plugins(renderer_swap_test)
    add_test(NAME renderer_swap COMMAND renderer_swap_test)
    set_tests_properties(renderer_swap PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                         TIMEOUT 60 LABELS gpu)
endif()

# Game UI (RmlUi, FreeType, HarfBuzz) without a GPU: layout, shaping, data binding,
# problems, hot reload and events.
add_executable(game_ui_test GameUITest.cpp)
target_link_libraries(game_ui_test PRIVATE Shockwave::GameUI)
shockwave_warnings(game_ui_test)
add_test(NAME game_ui COMMAND game_ui_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(game_ui PROPERTIES TIMEOUT 120 LABELS unit)

# Navigation (Recast & Detour) without a GPU: baking, paths, rebakes, files and agents.
add_executable(navigation_test NavigationTest.cpp)
target_link_libraries(navigation_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(navigation_test)
add_test(NAME navigation COMMAND navigation_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(navigation PROPERTIES TIMEOUT 60 LABELS unit)
# AI perception and memory without a GPU (AI1, docs/AI.md): sight, walls, hearing, the ray
# budget, determinism and the off switch.
add_executable(ai_perception_test AIPerceptionTest.cpp)
target_link_libraries(ai_perception_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(ai_perception_test)
add_test(NAME ai_perception COMMAND ai_perception_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(ai_perception PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(ai_behavior_test AIBehaviorTest.cpp)
target_link_libraries(ai_behavior_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(ai_behavior_test)
add_test(NAME ai_behavior COMMAND ai_behavior_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(ai_behavior PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(ai_tactics_test AITacticsTest.cpp)
target_link_libraries(ai_tactics_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(ai_tactics_test)
add_test(NAME ai_tactics COMMAND ai_tactics_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(ai_tactics PROPERTIES TIMEOUT 120 LABELS unit)
# Procedural graphs without a GPU (PG1, docs/Procedural.md): compiler, random numbers, every
# node, and bakes that are the same every time; then the same from the command line.
add_executable(pcg_test PcgTest.cpp)
target_link_libraries(pcg_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(pcg_test)
add_test(NAME pcg COMMAND pcg_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(pcg PROPERTIES TIMEOUT 60 LABELS unit)
# The Procedural graphs window's editing and preview rules (PG2), without the window.
add_executable(pcg_edit_test PcgEditTest.cpp ${CMAKE_SOURCE_DIR}/Source/Editor/Editor/Private/PcgEdit.cpp)
target_include_directories(pcg_edit_test PRIVATE ${CMAKE_SOURCE_DIR}/Source/Editor/Editor/Private)
target_link_libraries(pcg_edit_test PRIVATE Shockwave::Procedural)
shockwave_warnings(pcg_edit_test)
add_test(NAME pcg_edit COMMAND pcg_edit_test ${CMAKE_SOURCE_DIR}/Games/Sample/Content)
set_tests_properties(pcg_edit PROPERTIES TIMEOUT 60 LABELS unit)
# The starter graphs (PG6): each compiles, and fills a flat scene within two seconds.
add_executable(pcg_library_test PcgLibraryTest.cpp)
target_link_libraries(pcg_library_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(pcg_library_test)
add_test(NAME pcg_library COMMAND pcg_library_test ${CMAKE_SOURCE_DIR}/Templates/Procedural)
set_tests_properties(pcg_library PROPERTIES TIMEOUT 120 LABELS unit)
add_test(NAME pcg_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample
    -DDOCS=${CMAKE_SOURCE_DIR}/docs
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/PcgCli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/PcgCheck.cmake)
set_tests_properties(pcg_cli PROPERTIES TIMEOUT 300 LABELS integration)
# On terrain (PG4): levelling a road, trees and grass beside it, and the grass's own file.
add_test(NAME pcg_terrain_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures
    -DTREE=${CMAKE_SOURCE_DIR}/Templates/Procedural/Procedural/Library/Placeholders/Tree.swprefab
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/PcgTerrain
    -P ${CMAKE_CURRENT_SOURCE_DIR}/PcgTerrainCheck.cmake)
set_tests_properties(pcg_terrain_cli PROPERTIES TIMEOUT 120 LABELS integration)
add_executable(destructibles_test DestructiblesTest.cpp)
target_link_libraries(destructibles_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(destructibles_test)
add_test(NAME destructibles COMMAND destructibles_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(destructibles PROPERTIES TIMEOUT 120 LABELS integration)

# DS3's fracture tool: convex cells, byte-identical output, refusals, the .glb loads back.
add_executable(fracture_test FractureTest.cpp)
target_link_libraries(fracture_test PRIVATE Shockwave::Assets)
shockwave_warnings(fracture_test)
add_test(NAME fracture COMMAND fracture_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(fracture PROPERTIES TIMEOUT 60 LABELS unit)

# TW5: the editor's FileWatch (header-only, no ImGui), which notices outside changes.
add_executable(file_watch_test FileWatchTest.cpp)
target_include_directories(file_watch_test PRIVATE ${CMAKE_SOURCE_DIR}/Source/Editor/Editor/Private)
target_link_libraries(file_watch_test PRIVATE Shockwave::Network)
shockwave_warnings(file_watch_test)
add_test(NAME file_watch COMMAND file_watch_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(file_watch PROPERTIES TIMEOUT 60 LABELS unit)
# TW4: the editor's git status and Git LFS lock marks, from fixed text and a real repository.
add_executable(source_control_test SourceControlTest.cpp
    ${CMAKE_SOURCE_DIR}/Source/Editor/Editor/Private/SourceControl.cpp)
target_include_directories(source_control_test PRIVATE ${CMAKE_SOURCE_DIR}/Source/Editor/Editor/Private)
target_link_libraries(source_control_test PRIVATE Shockwave::Core)
shockwave_warnings(source_control_test)
add_test(NAME source_control COMMAND source_control_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(source_control PROPERTIES TIMEOUT 120 LABELS unit)
# TW6: the shared texture cache on a real AssetFolder (null renderer): one entry for identical
# files, a warm shared cache compresses nothing, damaged entries rebuilt, unreachable skipped.
add_executable(shared_cache_test SharedCacheTest.cpp)
target_link_libraries(shared_cache_test PRIVATE Shockwave::Engine)
shockwave_warnings(shared_cache_test)
shockwave_link_plugins(shared_cache_test)
add_test(NAME shared_texture_cache COMMAND shared_cache_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(shared_texture_cache PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 180 LABELS unit)

# TW3: player --move-asset on a copy of Sample: dry run, forced failure, a texture and a
# folder moved with every reference fixed, refusals.
add_test(NAME asset_move_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/AssetMove
    -P ${CMAKE_CURRENT_SOURCE_DIR}/AssetMoveCheck.cmake)
set_tests_properties(asset_move_cli PROPERTIES TIMEOUT 300 LABELS integration)

# TW4: every game's text files with "\r\n" line endings pass --check, and a scene written
# from them uses "\n".
set(line_ending_games Sample)
if(TARGET game_shippingdemo)
    list(APPEND line_ending_games ShippingDemo)
endif()
if(TARGET game_arena)
    list(APPEND line_ending_games Arena)
endif()
string(REPLACE ";" "," line_ending_games_arg "${line_ending_games}")
add_test(NAME line_endings COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DSOURCE=${CMAKE_SOURCE_DIR}
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/LineEndings
    "-DGAMES=${line_ending_games_arg}"
    -P ${CMAKE_CURRENT_SOURCE_DIR}/LineEndingsCheck.cmake)
set_tests_properties(line_endings PROPERTIES TIMEOUT 600 LABELS integration)
# TW1: player --merge-scene (both sides add, move, edit fields; conflicts keep ours and are
# listed), --diff-scene, and --check on duplicate identities.
add_test(NAME scene_merge_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/merge
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/SceneMerge
    -P ${CMAKE_CURRENT_SOURCE_DIR}/SceneMergeCheck.cmake)
set_tests_properties(scene_merge_cli PROPERTIES TIMEOUT 300 LABELS integration)
# TW2: a layered scene in a copy of Sample: --check, the cook and a link by name across layers.
add_test(NAME scene_layers_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/SceneLayers
    -P ${CMAKE_CURRENT_SOURCE_DIR}/SceneLayersCheck.cmake)
set_tests_properties(scene_layers_cli PROPERTIES TIMEOUT 300 LABELS integration)
# TW7: player --doctor reports a Git LFS pointer and unset scene drivers, and passes a clean project.
add_test(NAME doctor_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/merge
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/Doctor
    -P ${CMAKE_CURRENT_SOURCE_DIR}/DoctorCheck.cmake)
set_tests_properties(doctor_cli PROPERTIES TIMEOUT 120 LABELS integration)
add_executable(surfaces_test SurfacesTest.cpp)
target_link_libraries(surfaces_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(surfaces_test)
add_test(NAME surfaces COMMAND surfaces_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(surfaces PROPERTIES TIMEOUT 120 LABELS unit)
# Effect bundles (PT4): the .swfx parser, flashes, sound choice, the effect_lights budget,
# saves without flashes, surface rows' bundles, hot reload.
add_executable(effect_bundle_test EffectBundleTest.cpp)
target_link_libraries(effect_bundle_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(effect_bundle_test)
add_test(NAME effect_bundles COMMAND effect_bundle_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(effect_bundles PROPERTIES TIMEOUT 120 LABELS unit)
# The shooter effect library (PT5): Templates/Effects' bundles read cleanly and each effect
# keeps to its budget and stated length, with no NaN vertices.
add_executable(effect_library_test EffectLibraryTest.cpp)
target_link_libraries(effect_library_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(effect_library_test)
add_test(NAME effect_library COMMAND effect_library_test ${CMAKE_SOURCE_DIR} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(effect_library PROPERTIES TIMEOUT 180 LABELS unit)
add_executable(ai_combat_test AICombatTest.cpp)
target_link_libraries(ai_combat_test PRIVATE Shockwave::AI)
shockwave_warnings(ai_combat_test)
add_test(NAME ai_combat COMMAND ai_combat_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(ai_combat PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(effects_test EffectsTest.cpp)
target_link_libraries(effects_test PRIVATE Shockwave::Effects)
shockwave_warnings(effects_test)
add_test(NAME effects COMMAND effects_test ${CMAKE_SOURCE_DIR} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(effects PROPERTIES TIMEOUT 120 LABELS unit)
# Skeletal animation (ozz-animation) without a GPU: import, play, loop, cross-fade,
# joints and the Animator checks, on the sample's Fox.
add_executable(animation_test AnimationTest.cpp)
target_link_libraries(animation_test PRIVATE Shockwave::Animation)
shockwave_warnings(animation_test)
add_test(NAME animation COMMAND animation_test ${CMAKE_SOURCE_DIR})
set_tests_properties(animation PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(animation_graph_test AnimationGraphTest.cpp)
target_link_libraries(animation_graph_test PRIVATE Shockwave::Animation)
shockwave_warnings(animation_graph_test)
add_test(NAME animation_graph COMMAND animation_graph_test ${CMAKE_SOURCE_DIR})
set_tests_properties(animation_graph PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(animation_ik_test AnimationIKTest.cpp)
target_link_libraries(animation_ik_test PRIVATE Shockwave::Animation)
shockwave_warnings(animation_ik_test)
add_test(NAME animation_ik COMMAND animation_ik_test)
set_tests_properties(animation_ik PROPERTIES TIMEOUT 60 LABELS unit)
add_executable(animation_stairs_test AnimationStairsTest.cpp)
target_link_libraries(animation_stairs_test PRIVATE Shockwave::Physics Shockwave::Animation)
shockwave_warnings(animation_stairs_test)
add_test(NAME animation_stairs COMMAND animation_stairs_test ${CMAKE_SOURCE_DIR})
set_tests_properties(animation_stairs PROPERTIES TIMEOUT 120 LABELS unit)
add_executable(sequence_test SequenceTest.cpp)
target_link_libraries(sequence_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(sequence_test)
add_test(NAME sequence COMMAND sequence_test)
set_tests_properties(sequence PROPERTIES TIMEOUT 120 LABELS unit)

if(TARGET game_sample)
add_test(NAME circuits_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
    -DNODES=${CMAKE_SOURCE_DIR}/docs/CircuitNodes.md
    -P ${CMAKE_CURRENT_SOURCE_DIR}/CircuitCheck.cmake)
set_tests_properties(circuits_cli PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 60
                     LABELS gpu)
endif()

add_executable(graphics_test GraphicsTest.cpp)
target_link_libraries(graphics_test PRIVATE Shockwave::Engine)
shockwave_warnings(graphics_test)
shockwave_link_plugins(graphics_test)
add_test(NAME graphics COMMAND graphics_test)
set_tests_properties(graphics PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 30 LABELS unit)
# Texture quality and material samplers (A01, G02): headless, then on Vulkan (gpu).
add_executable(texture_quality_test TextureQualityTest.cpp)
target_link_libraries(texture_quality_test PRIVATE Shockwave::Engine)
shockwave_warnings(texture_quality_test)
shockwave_link_plugins(texture_quality_test)
add_test(NAME texture_quality COMMAND texture_quality_test null)
set_tests_properties(texture_quality PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 30 LABELS unit)
add_test(NAME texture_quality_vulkan COMMAND texture_quality_test vulkan)
set_tests_properties(texture_quality_vulkan PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 60 LABELS gpu)
# Texture streaming by distance: the arithmetic, then levels dropped and brought back
# while frames run.
add_executable(texture_streaming_test TextureStreamingTest.cpp)
target_link_libraries(texture_streaming_test PRIVATE Shockwave::Engine)
shockwave_warnings(texture_streaming_test)
shockwave_link_plugins(texture_streaming_test)
add_test(NAME texture_streaming COMMAND texture_streaming_test null)
set_tests_properties(texture_streaming PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 30 LABELS unit)
add_test(NAME texture_streaming_vulkan COMMAND texture_streaming_test vulkan)
set_tests_properties(texture_streaming_vulkan PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 60 LABELS gpu)
# The screen-space coordinate contract (G03): screen UV, reconstruction from depth, and
# octahedral normals.
add_executable(screen_space_test ScreenSpaceTest.cpp)
target_link_libraries(screen_space_test PRIVATE Shockwave::Engine)
shockwave_warnings(screen_space_test)
add_test(NAME screen_space COMMAND screen_space_test)
set_tests_properties(screen_space PROPERTIES TIMEOUT 60 LABELS unit)
# Baked lighting (G05, G06): the files, binding identities, the CPU baker and probe
# sampling. No GPU: these run anywhere.
add_executable(lighting_format_test LightingFormatTest.cpp)
target_link_libraries(lighting_format_test PRIVATE Shockwave::Assets)
shockwave_warnings(lighting_format_test)
add_test(NAME lighting_format COMMAND lighting_format_test)
set_tests_properties(lighting_format PROPERTIES TIMEOUT 60 LABELS unit)
add_executable(lighting_identity_test LightingIdentityTest.cpp)
target_link_libraries(lighting_identity_test PRIVATE Shockwave::Engine)
shockwave_warnings(lighting_identity_test)
add_test(NAME lighting_identity COMMAND lighting_identity_test)
set_tests_properties(lighting_identity PROPERTIES TIMEOUT 60 LABELS unit)
add_executable(lighting_bake_test LightingBakeTest.cpp)
target_link_libraries(lighting_bake_test PRIVATE Shockwave::Lighting)
shockwave_warnings(lighting_bake_test)
add_test(NAME lighting_bake COMMAND lighting_bake_test)
set_tests_properties(lighting_bake PROPERTIES TIMEOUT 300 LABELS unit)
add_executable(diffuse_probe_test DiffuseProbeTest.cpp)
target_link_libraries(diffuse_probe_test PRIVATE Shockwave::Assets)
shockwave_warnings(diffuse_probe_test)
add_test(NAME diffuse_probes COMMAND diffuse_probe_test)
set_tests_properties(diffuse_probes PROPERTIES TIMEOUT 120 LABELS unit)
# Reflection probes (G07): cube faces, box projection, selection, blending, the cube file,
# capture resampling, the prefilter and the manifest. No GPU.
add_executable(reflection_probe_test ReflectionProbeTest.cpp)
target_link_libraries(reflection_probe_test PRIVATE Shockwave::Assets)
shockwave_warnings(reflection_probe_test)
add_test(NAME reflection_probes COMMAND reflection_probe_test)
set_tests_properties(reflection_probes PROPERTIES TIMEOUT 120 LABELS unit)
# Decals (G08, A03): box projection, fades, composition, budget pruning, the component,
# impact marks and their lifetimes, and the decals_quality setting. No GPU.
add_executable(decal_test DecalTest.cpp)
target_link_libraries(decal_test PRIVATE Shockwave::Engine)
shockwave_warnings(decal_test)
add_test(NAME decals COMMAND decal_test)
set_tests_properties(decals PROPERTIES TIMEOUT 60 LABELS unit)
# Motion vectors and TAA (G09, G10): jitter, reprojection, history resets and the resolve's
# maths. No GPU.
add_executable(temporal_test TemporalTest.cpp)
target_link_libraries(temporal_test PRIVATE Shockwave::Engine)
shockwave_warnings(temporal_test)
add_test(NAME temporal COMMAND temporal_test)
set_tests_properties(temporal PROPERTIES TIMEOUT 60 LABELS unit)
# Clustered lighting (G11): the grid and its budget, depth slices, cluster boxes against
# jittered pixels, the light sphere test and the light_culling setting. No GPU.
add_executable(cluster_test ClusterTest.cpp)
target_link_libraries(cluster_test PRIVATE Shockwave::Engine)
shockwave_warnings(cluster_test)
add_test(NAME clusters COMMAND cluster_test)
set_tests_properties(clusters PROPERTIES TIMEOUT 60 LABELS unit)
# Particles (A04): the soft particle fade and the particle settings.
add_executable(particle_test ParticleTest.cpp)
target_link_libraries(particle_test PRIVATE Shockwave::Engine)
shockwave_warnings(particle_test)
add_test(NAME particles COMMAND particle_test)
set_tests_properties(particles PROPERTIES TIMEOUT 60 LABELS unit)
# Colour, exposure and fog (A05, A06): white balance, LUTs, metering, adaptation, the fog
# closed forms, phase and composition, froxel grids.
add_executable(postprocess_test PostProcessTest.cpp)
target_link_libraries(postprocess_test PRIVATE Shockwave::Engine)
shockwave_warnings(postprocess_test)
add_test(NAME postprocess COMMAND postprocess_test)
set_tests_properties(postprocess PROPERTIES TIMEOUT 60 LABELS unit)
# Character and specialized shading (A07-A09): clearcoat energy, Snell and Fresnel,
# absorption, anisotropic GGX, the skin kernel.
add_executable(shading_test ShadingTest.cpp)
target_link_libraries(shading_test PRIVATE Shockwave::Engine)
shockwave_warnings(shading_test)
add_test(NAME shading COMMAND shading_test)
set_tests_properties(shading PROPERTIES TIMEOUT 60 LABELS unit)
# Occlusion culling (G12): the hierarchical depth, projected bounds, conservative tests.
add_executable(culling_test CullingTest.cpp)
target_link_libraries(culling_test PRIVATE Shockwave::Engine)
shockwave_warnings(culling_test)
add_test(NAME culling COMMAND culling_test)
set_tests_properties(culling PROPERTIES TIMEOUT 60 LABELS unit)
# Screen effects (V1-V4): contact shadows, reflections, motion blur and depth of field maths.
add_executable(screen_effects_test ScreenEffectsTest.cpp)
target_link_libraries(screen_effects_test PRIVATE Shockwave::Engine)
shockwave_warnings(screen_effects_test)
foreach(effect contact_shadows screen_reflections motion_blur depth_of_field)
    add_test(NAME ${effect} COMMAND screen_effects_test ${effect})
    set_tests_properties(${effect} PROPERTIES TIMEOUT 60 LABELS unit)
endforeach()
# Terrain (W1a): the .swterrain format, heights, chunks, brushes, undo and importing.
add_executable(terrain_test TerrainTest.cpp)
target_link_libraries(terrain_test PRIVATE Shockwave::Engine)
shockwave_warnings(terrain_test)
add_test(NAME terrain COMMAND terrain_test)
set_tests_properties(terrain PROPERTIES TIMEOUT 60 LABELS unit)

# Foliage (W2a): the .swfoliage format, instances, cells, density and fade.
add_executable(foliage_test FoliageTest.cpp)
target_link_libraries(foliage_test PRIVATE Shockwave::Engine)
shockwave_warnings(foliage_test)
add_test(NAME foliage COMMAND foliage_test)
set_tests_properties(foliage PROPERTIES TIMEOUT 60 LABELS unit)
# Material assets (A02): parser, inheritance, shading math, coverage mipmaps, scene
# fields, and hot reload on the null renderer.
add_executable(material_test MaterialTest.cpp)
target_link_libraries(material_test PRIVATE Shockwave::Engine)
shockwave_warnings(material_test)
shockwave_link_plugins(material_test)
add_test(NAME materials COMMAND material_test)
set_tests_properties(materials PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 30 LABELS unit)
# Material graphs (W4): the .swmatgraph format, its checks and GLSL, .swmaterial's graph
# records, and an AssetFolder compiling and loading one on the null renderer.
add_executable(material_graph_test MaterialGraphTest.cpp)
target_link_libraries(material_graph_test PRIVATE Shockwave::Engine)
shockwave_warnings(material_graph_test)
shockwave_link_plugins(material_graph_test)
add_test(NAME material_graph COMMAND material_graph_test)
set_tests_properties(material_graph PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS unit)
if(TARGET game_arena)
    add_test(NAME graphics_cli COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Arena/Arena.swproject
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsCLI
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsCheck.cmake)
    set_tests_properties(graphics_cli PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 60 LABELS integration)
endif()

# The renderer's fixture project (Tests/fixtures/graphics, docs/GraphicsVerification.md):
# every scene must pass --check without a GPU, and render (gpu) deterministically.
if(TARGET game_sample)
    add_test(NAME graphics_fixtures COMMAND player --project ${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics/Graphics.swproject
        --check)
    set_tests_properties(graphics_fixtures PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                         TIMEOUT 120 LABELS integration)
    add_test(NAME graphics_materials_info COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/MaterialInfo
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MaterialInfoCheck.cmake)
    set_tests_properties(graphics_materials_info PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 120 LABELS integration)
    # The fixture checks, split by section (T1b): every scene, the report, FXAA and off paths;
    # material bindings and quality; prepass and ambient occlusion; baking and reflection
    # probes (one copy of the fixture); decals. Shared helpers: GraphicsHelpers.cmake.
    add_test(NAME graphics_fixtures_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsFixtures
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsFixturesCheck.cmake)
    # Every fixture scene: about 860 s alone on llvmpipe with the screen-effects scenes.
    set_tests_properties(graphics_fixtures_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 3000 LABELS gpu)
    add_test(NAME graphics_materials_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsMaterials
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsMaterialsCheck.cmake)
    set_tests_properties(graphics_materials_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    add_test(NAME graphics_occlusion_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsOcclusion
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsOcclusionCheck.cmake)
    set_tests_properties(graphics_occlusion_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    add_test(NAME graphics_bake_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsBake
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsBakeCheck.cmake)
    set_tests_properties(graphics_bake_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    add_test(NAME graphics_decals_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsDecals
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsDecalsCheck.cmake)
    set_tests_properties(graphics_decals_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 300 LABELS gpu)
    add_test(NAME graphics_streaming_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsStreaming
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsStreamingCheck.cmake)
    set_tests_properties(graphics_streaming_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 300 LABELS gpu)
    # --render-sequence (CN3, Tests/SequenceRenderCheck.cmake): two renders give the same
    # frames, and the frame after a camera cut is the new camera's clean view.
    add_test(NAME sequence_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Tests/fixtures/sequence
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/SequenceRender
        -P ${CMAKE_CURRENT_SOURCE_DIR}/SequenceRenderCheck.cmake)
    set_tests_properties(sequence_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    # player --view ai (AI6, Tests/AIViewCheck.cmake): the AI debug view draws, and the
    # same each run.
    add_test(NAME ai_view_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DPROJECT=${CMAKE_SOURCE_DIR}/Tests/fixtures/ai
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/AIViewRender
        -P ${CMAKE_CURRENT_SOURCE_DIR}/AIViewCheck.cmake)
    set_tests_properties(ai_view_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    # Pipeline warm-up and the fallback tier's pictures (S10 part 2).
    set(release_tier_demo "")
    if(TARGET game_shippingdemo)
        set(release_tier_demo -DDEMO=${CMAKE_SOURCE_DIR}/Games/ShippingDemo)
    endif()
    add_test(NAME graphics_release_tier_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsReleaseTier ${release_tier_demo}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsReleaseTierCheck.cmake)
    set_tests_properties(graphics_release_tier_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    # Motion vectors and TAA (G09, G10) on the fixtures: the debug views' values, TAA against
    # a supersampled image, determinism, and nothing temporal when it's off.
    add_test(NAME graphics_temporal_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsTemporal
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsTemporalCheck.cmake)
    set_tests_properties(graphics_temporal_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 420 LABELS gpu)
    # Screen effects (V1-V4): contact shadows, screen-space reflections, motion blur and depth
    # of field change only what they should, off is the old picture, runs repeat, and the report.
    add_test(NAME graphics_screen_effects_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsScreenEffects
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsScreenEffectsCheck.cmake)
    set_tests_properties(graphics_screen_effects_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 1200 LABELS gpu)
    # Terrain (W1a): deterministic, no cracks between chunks at different detail, the report.
    add_test(NAME graphics_terrain_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsTerrain
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsTerrainCheck.cmake)
    set_tests_properties(graphics_terrain_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 420 LABELS gpu)
    # A procedural wood on terrain (PG4): two bakes draw alike, with nothing on the road.
    add_test(NAME graphics_pcg_terrain_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures
        -DTREE=${CMAKE_SOURCE_DIR}/Templates/Procedural/Procedural/Library/Placeholders/Tree.swprefab
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsPcgTerrain
        -DMODE=render
        -P ${CMAKE_CURRENT_SOURCE_DIR}/PcgTerrainCheck.cmake)
    set_tests_properties(graphics_pcg_terrain_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 420 LABELS gpu)
    # Foliage (W2a): 20,000 instances in under 200 calls, density 0 as no foliage, fixed-step
    # runs alike, still under TAA without wind; and a timing run of its CPU submission.
    add_test(NAME graphics_foliage_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsFoliage
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsFoliageCheck.cmake)
    set_tests_properties(graphics_foliage_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    add_test(NAME graphics_foliage_timing COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsFoliageTiming
        -DMODE=timing
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsFoliageCheck.cmake)
    set_tests_properties(graphics_foliage_timing PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 300 LABELS "gpu;timing" RUN_SERIAL TRUE)
    # Clustered lighting (G11): the same pixels as brute force (overflow, TAA, glass, past
    # cluster_far), the report on and off, auto by light count, and the cluster view.
    add_test(NAME graphics_clusters_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsClusters
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsClustersCheck.cmake)
    set_tests_properties(graphics_clusters_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 900 LABELS gpu)
    # Particles (A04): soft particles in every blend mode, distortion that leaves the
    # foreground alone, scene-lit smoke, PT1-PT7, and each setting off costing nothing.
    add_test(NAME graphics_particles_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsParticles
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsParticlesCheck.cmake)
    # About 40 renders on CI's software driver: 270-340 s before GPU sprites and half-resolution
    # smoke (PT7) added their on/off pairs and the 16v16 stress scene twice.
    set_tests_properties(graphics_particles_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 2400 LABELS gpu)
    # Colour grading, exposure and fog (A05, A06): each setting off matches the scene without
    # its volume exactly and costs nothing; fog thickens with distance and glows round lamps;
    # grading warms; auto exposure evens out a dark and a bright room.
    add_test(NAME graphics_postprocess_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsPostProcess
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsPostProcessCheck.cmake)
    set_tests_properties(graphics_postprocess_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 900 LABELS gpu)
    # Modern look (M1-M6): probe GI lights a closed room's ceiling, the physical sky at noon
    # and sunset, contact-hardening sun shadows; each setting off matching its fallback.
    add_test(NAME graphics_modern_look_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsModernLook
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsModernLookCheck.cmake)
    set_tests_properties(graphics_modern_look_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 1500 LABELS gpu)
    # Character and specialized shading (A07-A09): clearcoat, glass, skin and hair cards, each
    # setting off matching its fallback exactly and costing nothing.
    add_test(NAME graphics_shading_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsShading
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsShadingCheck.cmake)
    set_tests_properties(graphics_shading_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 1200 LABELS gpu)
    # Material graphs (W4): a forwarding graph matches its standard material, off is exactly
    # the plain material, a glowing graph and its param, the report's counts.
    add_test(NAME graphics_material_graph_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsMaterialGraph
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsMaterialGraphCheck.cmake)
    set_tests_properties(graphics_material_graph_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 600 LABELS gpu)
    # Batching, occlusion culling and indirect drawing (G12): the same pictures with each on
    # and off, and the report's counts.
    add_test(NAME graphics_drawing_render COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsDrawing
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsDrawingCheck.cmake)
    set_tests_properties(graphics_drawing_render PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 1200 LABELS gpu)
    # And that it's faster where it should be: 200 point lights, scene pass GPU time.
    add_test(NAME graphics_clusters_timing COMMAND ${CMAKE_COMMAND}
        -DPLAYER=$<TARGET_FILE:player>
        -DFIXTURE=${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics
        -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/GraphicsClustersTiming
        -DTIMING=ON
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GraphicsClustersCheck.cmake)
    set_tests_properties(graphics_clusters_timing PROPERTIES
                         ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy" TIMEOUT 300
                         LABELS "gpu;timing" RUN_SERIAL TRUE)
    # The same report without a GPU: the null renderer says what it can't do, and why.
    # It plays a few frames, so like the other headless play tests it needs Xvfb.
    find_program(SHOCKWAVE_XVFB_RUN xvfb-run)
    if(SHOCKWAVE_XVFB_RUN)
        add_test(NAME graphics_report_null COMMAND ${SHOCKWAVE_XVFB_RUN} -a -n 130 -s -noreset $<TARGET_FILE:player>
            --project ${CMAKE_SOURCE_DIR}/Tests/fixtures/graphics/Graphics.swproject --no-user-graphics --renderer null
            --graphics-report)
        set_tests_properties(graphics_report_null PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
                             TIMEOUT 120 PASS_REGULAR_EXPRESSION "renderer: null.*settings \\(requested -> effective\\)" LABELS integration)
    endif()
endif()

# Networking (Network module): the wire format and its reference doc, the loopback
# transport with fault injection, and packet captures. No Steam, sockets or display.
add_executable(network_wire_test NetworkWireTest.cpp)
target_link_libraries(network_wire_test PRIVATE Shockwave::Network)
shockwave_warnings(network_wire_test)
add_test(NAME network_wire COMMAND network_wire_test ${CMAKE_SOURCE_DIR}/docs/NetworkProtocol.md)
set_tests_properties(network_wire PROPERTIES TIMEOUT 120 LABELS unit)

add_executable(network_transport_test NetworkTransportTest.cpp)
target_link_libraries(network_transport_test PRIVATE Shockwave::Network)
shockwave_warnings(network_transport_test)
add_test(NAME network_transport COMMAND network_transport_test)
set_tests_properties(network_transport PROPERTIES TIMEOUT 120 LABELS unit)

add_executable(network_capture_test NetworkCaptureTest.cpp)
target_link_libraries(network_capture_test PRIVATE Shockwave::Network)
shockwave_warnings(network_capture_test)
add_test(NAME network_capture COMMAND network_capture_test)
set_tests_properties(network_capture PROPERTIES TIMEOUT 60 LABELS unit)

# Batch 2: network settings, manifest, digests, the replication registry and its codec.
add_executable(network_settings_test NetworkSettingsTest.cpp)
target_link_libraries(network_settings_test PRIVATE Shockwave::Multiplayer)
shockwave_warnings(network_settings_test)
add_test(NAME network_settings COMMAND network_settings_test)
set_tests_properties(network_settings PROPERTIES TIMEOUT 60 LABELS unit)

# Session integration: real PlaySessions going online over the loopback hub.
add_executable(network_session_test NetworkSessionTest.cpp)
target_link_libraries(network_session_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(network_session_test)
add_test(NAME network_session COMMAND network_session_test)
set_tests_properties(network_session PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;SDL_VIDEO_DRIVER=dummy" TIMEOUT 300 LABELS integration)

# Map rotation (shipping plan S11): controlled session restart with lobby continuity.
add_executable(network_map_rotation_test NetworkMapRotationTest.cpp)
target_link_libraries(network_map_rotation_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(network_map_rotation_test)
add_test(NAME network_map_rotation COMMAND network_map_rotation_test)
set_tests_properties(network_map_rotation PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;SDL_VIDEO_DRIVER=dummy" TIMEOUT 300 LABELS integration)

# Replication without prediction: baselines, keys, spawns, snapshots, budgets, bad data.
add_executable(network_replication_test NetworkReplicationTest.cpp)
target_link_libraries(network_replication_test PRIVATE Shockwave::Multiplayer)
shockwave_warnings(network_replication_test)
add_test(NAME network_replication COMMAND network_replication_test)
set_tests_properties(network_replication PROPERTIES TIMEOUT 300 LABELS unit)

# Match recording (RP1, docs/Replays.md): the .swreplay writer and reader, and a loopback
# host's recording.
add_executable(replay_file_test ReplayFileTest.cpp)
target_link_libraries(replay_file_test PRIVATE Shockwave::Multiplayer)
shockwave_warnings(replay_file_test)
add_test(NAME replay_file COMMAND replay_file_test)
set_tests_properties(replay_file PROPERTIES TIMEOUT 120 LABELS unit)

# Replay playback (RP2): the Replay role against a recorded loopback match.
add_executable(replay_playback_test ReplayPlaybackTest.cpp)
target_link_libraries(replay_playback_test PRIVATE Shockwave::Multiplayer)
shockwave_warnings(replay_playback_test)
add_test(NAME replay_playback COMMAND replay_playback_test)
set_tests_properties(replay_playback PROPERTIES TIMEOUT 120 LABELS unit)

# Kill cam (RP3, docs/Replays.md#kill-cam): the in-memory ring and its playback.
add_executable(kill_cam_test KillCamTest.cpp)
target_link_libraries(kill_cam_test PRIVATE Shockwave::Multiplayer)
shockwave_warnings(kill_cam_test)
add_test(NAME kill_cam COMMAND kill_cam_test)
set_tests_properties(kill_cam PROPERTIES TIMEOUT 120 LABELS unit)

# Prediction and presentation: Physics' network API, the input sampler, the prediction
# net-test on every fault preset.
add_executable(network_prediction_test NetworkPredictionTest.cpp)
target_link_libraries(network_prediction_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(network_prediction_test)
add_test(NAME network_prediction COMMAND network_prediction_test)
set_tests_properties(network_prediction PROPERTIES TIMEOUT 300 LABELS unit)

# Batch 8: lag-compensated shots, game events, presentation dedup and network circuits.
add_executable(network_combat_test NetworkCombatTest.cpp)
target_link_libraries(network_combat_test PRIVATE Shockwave::GameFramework)
shockwave_warnings(network_combat_test)
add_test(NAME network_combat COMMAND network_combat_test)
set_tests_properties(network_combat PROPERTIES TIMEOUT 300 LABELS unit)

# Delta snapshots, interpolation, rewind history.
add_executable(test_snapshot_delta SnapshotDeltaTest.cpp)
target_link_libraries(test_snapshot_delta PRIVATE Shockwave::Multiplayer)
shockwave_warnings(test_snapshot_delta)
add_test(NAME test_snapshot_delta COMMAND test_snapshot_delta)
set_tests_properties(test_snapshot_delta PROPERTIES TIMEOUT 120 LABELS unit)

# Diagnostics (S12, docs/Diagnostics.md): the log ring, context, redaction, log files, the
# session marker and symbolization; then real crashes in a child program.
add_executable(diagnostics_test DiagnosticsTest.cpp)
target_link_libraries(diagnostics_test PRIVATE Shockwave::Core)
shockwave_warnings(diagnostics_test)
add_test(NAME diagnostics COMMAND diagnostics_test)
set_tests_properties(diagnostics PROPERTIES TIMEOUT 60 LABELS unit)
if(UNIX)
    # The only program that crashes on request; it's never packaged.
    add_executable(crash_program CrashProgram.cpp)
    target_link_libraries(crash_program PRIVATE Shockwave::Core)
    shockwave_warnings(crash_program)
    if(TARGET game_sample)
        add_test(NAME diagnostics_cli COMMAND ${CMAKE_COMMAND}
            -DPLAYER=$<TARGET_FILE:player>
            -DCRASH=$<TARGET_FILE:crash_program>
            -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
            -DARENA=${CMAKE_SOURCE_DIR}/Games/Arena/Arena.swproject
            -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/DiagnosticsCLI
            -P ${CMAKE_CURRENT_SOURCE_DIR}/DiagnosticsCheck.cmake)
        set_tests_properties(diagnostics_cli PROPERTIES TIMEOUT 180 LABELS integration
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER}")
    endif()
endif()

# Child processes without a shell (Core/Process.h): hostile-looking arguments, the
# environment, folders, timeouts and cancels that end a whole process tree.
add_executable(process_child ProcessChild.cpp)
shockwave_warnings(process_child)
add_executable(process_test ProcessTest.cpp)
target_link_libraries(process_test PRIVATE Shockwave::Core)
shockwave_warnings(process_test)
add_test(NAME process COMMAND process_test $<TARGET_FILE:process_child> ${CMAKE_CURRENT_BINARY_DIR}/ProcessTest)
set_tests_properties(process PROPERTIES TIMEOUT 120 LABELS unit)

add_executable(test_rewind_buffer RewindBufferTest.cpp)
target_link_libraries(test_rewind_buffer PRIVATE Shockwave::Multiplayer)
shockwave_warnings(test_rewind_buffer)
add_test(NAME test_rewind_buffer COMMAND test_rewind_buffer)
set_tests_properties(test_rewind_buffer PROPERTIES TIMEOUT 120 LABELS unit)

add_executable(test_replication_allocations ReplicationAllocationTest.cpp)
target_link_libraries(test_replication_allocations PRIVATE Shockwave::Multiplayer)
shockwave_warnings(test_replication_allocations)
add_test(NAME test_replication_allocations COMMAND test_replication_allocations)
set_tests_properties(test_replication_allocations PROPERTIES TIMEOUT 120 LABELS unit)

# Batch 3: Steam services and the Steam Datagram Relay transport, against MockSteamApi, so
# they run without the Steamworks SDK, a Steam client or an AppID.
add_executable(test_steam_services SteamServicesTest.cpp)
target_link_libraries(test_steam_services PRIVATE Shockwave::SteamServices)
shockwave_warnings(test_steam_services)
if(SHOCKWAVE_STEAMWORKS)
    target_compile_definitions(test_steam_services PRIVATE SHOCKWAVE_TEST_STEAM_SDK=1)
endif()
add_test(NAME test_steam_services COMMAND test_steam_services)
set_tests_properties(test_steam_services PROPERTIES TIMEOUT 60 LABELS online_mock)

# Batch 9: hosting, finding, joining, inviting and leaving (OnlineMatch) over the Steam
# mock with real sessions, and a packet capture of one.
add_executable(online_match_test OnlineMatchTest.cpp)
target_link_libraries(online_match_test PRIVATE Shockwave::Multiplayer Shockwave::SteamServices)
shockwave_warnings(online_match_test)
add_test(NAME online_match COMMAND online_match_test)
set_tests_properties(online_match PROPERTIES TIMEOUT 120 LABELS online_mock)

add_executable(test_sdr_transport_mock SdrTransportMockTest.cpp)
target_link_libraries(test_sdr_transport_mock PRIVATE Shockwave::SteamServices)
shockwave_warnings(test_sdr_transport_mock)
add_test(NAME test_sdr_transport_mock COMMAND test_sdr_transport_mock)
set_tests_properties(test_sdr_transport_mock PROPERTIES TIMEOUT 120 LABELS online_mock)

# The real Steam, by hand (-DSHOCKWAVE_STEAM_TESTS=ON with the SDK): Steam running and
# signed in, a project whose Config/Network.swnetwork has the test AppID, and its
# steam_appid.txt in the working folder. Signs in, waits for relay access, shuts down.
if(SHOCKWAVE_STEAM_TESTS)
    set(SHOCKWAVE_STEAM_TEST_PROJECT "" CACHE FILEPATH "The .swproject steam_status signs in for")
    if(NOT SHOCKWAVE_STEAM_TEST_PROJECT)
        message(FATAL_ERROR "SHOCKWAVE_STEAM_TESTS needs SHOCKWAVE_STEAM_TEST_PROJECT=<file.swproject>")
    endif()
    add_test(NAME steam_status COMMAND player --project ${SHOCKWAVE_STEAM_TEST_PROJECT} --steam-status)
    set_tests_properties(steam_status PROPERTIES TIMEOUT 60)
endif()
# The level catalog (S02): --check, --levels, --level and --level-schema on a copy of
# Tests/fixtures/levels, made wrong one way at a time (Tests/LevelCheck.cmake).
if(TARGET game_sample)
add_test(NAME level_check_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/levels
    -DSAMPLE=${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
    -DSCHEMA=${CMAKE_SOURCE_DIR}/docs/LevelSchema.md
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/LevelCLI
    -P ${CMAKE_CURRENT_SOURCE_DIR}/LevelCheck.cmake)
set_tests_properties(level_check_cli PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 120 LABELS integration)
endif()
# --flow-test (S05, Tests/FlowCheck.cmake): the menu -> A -> B -> restart -> menu milestone
# through the application shell's buttons, its failures and refusals, headless.
if(TARGET game_sample)
add_test(NAME game_flow_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/levels
    -DSCENARIOS=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flow
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/FlowCLI
    -P ${CMAKE_CURRENT_SOURCE_DIR}/FlowCheck.cmake)
set_tests_properties(game_flow_cli PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS integration)
# The milestone again on the GPU: the shell's screens drawn over each level.
add_test(NAME game_flow_vulkan COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/levels
    -DSCENARIOS=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flow
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/FlowVulkan
    -DRENDERER=vulkan
    -P ${CMAKE_CURRENT_SOURCE_DIR}/FlowCheck.cmake)
set_tests_properties(game_flow_vulkan PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# The Sample's sequence (CN1, docs/Sequences.md): the fox reaches the door, the sequence
# fires door_open and finished, and the door's circuit hears both.
if(TARGET game_sample)
add_test(NAME sample_sequence_flow COMMAND $<TARGET_FILE:player>
    --project ${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
    --scene ${CMAKE_SOURCE_DIR}/Games/Sample/Scenes/sequence.swscene --renderer null
    --flow-test ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flow/sample-sequence.json)
set_tests_properties(sample_sequence_flow PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 120 LABELS integration)
# CN3: while it plays gameplay input waits (Space doesn't pulse); holding Space skips it to
# its end (every event fired), then input works again.
add_test(NAME sample_sequence_skip_flow COMMAND $<TARGET_FILE:player>
    --project ${CMAKE_SOURCE_DIR}/Games/Sample/Sample.swproject
    --scene ${CMAKE_SOURCE_DIR}/Games/Sample/Scenes/sequence.swscene --renderer null
    --flow-test ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flow/sample-sequence-skip.json)
set_tests_properties(sample_sequence_skip_flow PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 120 LABELS integration)
endif()
# Sequences on the command line (CN3, Tests/SequenceCliCheck.cmake): --sequences and --check
# on good, broken and unbound sequences, and --render-sequence's usage errors.
if(TARGET game_sample)
add_test(NAME sequence_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sequence
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/SequenceCLI
    -P ${CMAKE_CURRENT_SOURCE_DIR}/SequenceCliCheck.cmake)
set_tests_properties(sequence_cli PROPERTIES TIMEOUT 120 LABELS integration)
endif()
# Recovering from failures (S12, Tests/RecoveryCheck.cmake): a lost GPU device (injected),
# the recovery page after it and after a crash, safe graphics and the last save.
if(TARGET game_sample)
set(recovery_crash "")
if(TARGET crash_program)
    set(recovery_crash "-DCRASH=$<TARGET_FILE:crash_program>")
endif()
add_test(NAME failure_recovery COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    ${recovery_crash}
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/levels
    -DSCENARIOS=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flow
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/RecoveryCLI
    -P ${CMAKE_CURRENT_SOURCE_DIR}/RecoveryCheck.cmake)
set_tests_properties(failure_recovery PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS integration)
endif()
# Asset dependencies and residency on the command line (S04, Tests/AssetDependencyCheck.cmake):
# --asset-dependencies, --check's dependency problems, --load-report and budgets.
if(TARGET game_sample)
add_test(NAME asset_dependencies_cli COMMAND ${CMAKE_COMMAND}
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/levels
    -DTEXTURE=${CMAKE_SOURCE_DIR}/Games/Sample/Content/textures/bricks.png
    -DMODELS=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/models
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/AssetDependencyCLI
    -P ${CMAKE_CURRENT_SOURCE_DIR}/AssetDependencyCheck.cmake)
set_tests_properties(asset_dependencies_cli PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 180 LABELS integration)
endif()
# Editor Play on runtime levels (S03): 100 Play/travel/Stop cycles keep the authored scene,
# undo, selection and camera (Tests/LevelCyclesCheck.cmake). Draws its interface: gpu.
if(TARGET game_sample AND TARGET editor)
add_test(NAME level_lifetime_editor COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/levels
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/LevelCycles
    -P ${CMAKE_CURRENT_SOURCE_DIR}/LevelCyclesCheck.cmake)
set_tests_properties(level_lifetime_editor PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# Foliage painting in the editor (W2b, Tests/FoliagePaintCheck.cmake): one stroke, undo,
# redo, erase and save through the Foliage window's code. Draws its interface: gpu.
if(TARGET editor)
add_test(NAME foliage_paint_editor COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/graphics
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/FoliagePaint
    -P ${CMAKE_CURRENT_SOURCE_DIR}/FoliagePaintCheck.cmake)
set_tests_properties(foliage_paint_editor PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# The Material graph window (W4b, Tests/MaterialGraphEditorCheck.cmake): add a node, compile
# in the background, a broken node's problem on it, undo and save. Draws its interface: gpu.
if(TARGET editor)
add_test(NAME material_graph_editor COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/graphics
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/MaterialGraphEditor
    -P ${CMAKE_CURRENT_SOURCE_DIR}/MaterialGraphEditorCheck.cmake)
set_tests_properties(material_graph_editor PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# The Procedural graphs window (PG2, Tests/PcgEditorCheck.cmake): preview, look at nodes,
# change, undo, save and generate on the Sample's rocks. Draws its interface: gpu.
if(TARGET game_sample AND TARGET editor)
add_test(NAME pcg_editor COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DPLAYER=$<TARGET_FILE:player>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/Sample
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/PcgEditor
    -P ${CMAKE_CURRENT_SOURCE_DIR}/PcgEditorCheck.cmake)
set_tests_properties(pcg_editor PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# The Sequencer panel (CN4, Tests/SequencerEditorCheck.cmake): scrub, bind, track, keys, an
# event, undo, redo, preview restored, save. Draws its interface: gpu.
if(TARGET editor)
add_test(NAME sequencer_editor COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DPLAYER=$<TARGET_FILE:player>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sequence
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/SequencerEditor
    -P ${CMAKE_CURRENT_SOURCE_DIR}/SequencerEditorCheck.cmake)
set_tests_properties(sequencer_editor PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# TW5: the editor reloads a scene changed on disk and never saves over one blindly. Draws
# its interface: gpu.
if(TARGET editor)
add_test(NAME editor_outside_change COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sequence
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/OutsideChange
    -P ${CMAKE_CURRENT_SOURCE_DIR}/OutsideChangeCheck.cmake)
set_tests_properties(editor_outside_change PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
# TW4: the editor's git marks, outside and inside a repository.
add_test(NAME editor_source_control COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sequence
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/SourceControlEditor
    -P ${CMAKE_CURRENT_SOURCE_DIR}/SourceControlEditorCheck.cmake)
set_tests_properties(editor_source_control PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
# The editor's Player Settings previews (S08): the game's text in French at 1.5x, from the
# command line, and nothing written into the project. Draws its interface: gpu.
if(TARGET game_shippingdemo AND TARGET editor)
add_test(NAME editor_player_settings COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/EditorPlayerSettings
    -P ${CMAKE_CURRENT_SOURCE_DIR}/EditorPlayerSettingsCheck.cmake)
set_tests_properties(editor_player_settings PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
# Build > Package game with Release ticked (S09 part 2): the window's own release package.
if(SHOCKWAVE_MODULAR AND NOT WIN32)
add_test(NAME editor_package_release COMMAND ${CMAKE_COMMAND}
    -DEDITOR=$<TARGET_FILE:editor>
    -DPROJECT=${CMAKE_SOURCE_DIR}/Games/ShippingDemo
    -DTEMP=${CMAKE_CURRENT_BINARY_DIR}/EditorPackageRelease
    -P ${CMAKE_CURRENT_SOURCE_DIR}/EditorPackageReleaseCheck.cmake)
set_tests_properties(editor_package_release PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=${SHOCKWAVE_TEST_VIDEO_DRIVER};SDL_AUDIO_DRIVER=dummy"
                     TIMEOUT 300 LABELS gpu)
endif()
endif()

# Undo memory on a 10,000-entity scene (E1): a measurement run by hand, not a ctest.
add_executable(undo_memory UndoMemory.cpp)
target_link_libraries(undo_memory PRIVATE Shockwave::Engine)
shockwave_warnings(undo_memory)
