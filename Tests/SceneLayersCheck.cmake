# Scene layers (TW2, docs/TeamWorkflow.md#scene-layers) on a copy of Sample whose startup
# scene is split into three files: --check checks the layers with their scene (never as
# scenes of their own), the cook takes every file of the scene, and a link by name across
# layers fails --check.
#   -DPLAYER=player -DPROJECT=Games/Sample -DTEMP=dir
foreach(var PLAYER PROJECT TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "SceneLayersCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
file(COPY "${PROJECT}/" DESTINATION "${TEMP}/game" PATTERN "Saved" EXCLUDE)
set(G "${TEMP}/game")
set(headless SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy)
file(WRITE "${G}/Scenes/layered.swscene" "shockwave_scene 3
layer \"Lighting\" layered.lighting.swscene
layer \"Gameplay\" layered.gameplay.swscene

entity \"Camera\"
  Transform
    position 0 2 8
  Camera
    primary 1
end

entity \"Crate\"
  Transform
    position 0 0.5 0
  MeshRenderer
    mesh cube
  PersistentIdentity
    id \"33333333-3333-4333-8333-333333333333\"
end
")
file(WRITE "${G}/Scenes/layered.lighting.swscene" "shockwave_scene 3
layer_of layered.swscene

entity \"Sun\"
  Transform
    rotation -50 30 0
  Light
    type Directional
end

entity \"Crate lamp\"
  Transform
    position 0 1 0
  Parent
    entity @33333333-3333-4333-8333-333333333333
  Light
    type Point
end
")
file(WRITE "${G}/Scenes/layered.gameplay.swscene" "shockwave_scene 3
layer_of layered.swscene

entity \"Guard\"
  Transform
    position 3 0 0
  MeshRenderer
    mesh cube
end
")
file(READ "${G}/Sample.swproject" projectText)
string(REPLACE "Scenes/main.swscene" "Scenes/layered.swscene" projectText "${projectText}")
file(WRITE "${G}/Sample.swproject" "${projectText}")

execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null --check
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "a layered scene: --check exit ${code}\n${out}\n${err}")
endif()
if(NOT out MATCHES "ok Scenes/layered.swscene \\(5 entities\\)")
    message(FATAL_ERROR "--check should count the layers' entities with their scene:\n${out}")
endif()
if(out MATCHES "Scenes/layered.lighting.swscene")
    message(FATAL_ERROR "--check treated a layer as a scene of its own:\n${out}")
endif()

# The cook takes the scene's layer files along.
execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null --cook
                        --output "${TEMP}/Cook.swcook"
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "--cook with a layered startup scene: exit ${code}\n${out}\n${err}")
endif()
file(READ "${TEMP}/Cook.swcook" cook)
foreach(name layered.swscene layered.lighting.swscene layered.gameplay.swscene)
    string(FIND "${cook}" "Scenes/${name}" at)
    if(at LESS 0)
        message(FATAL_ERROR "the cook doesn't list Scenes/${name}:\n${cook}")
    endif()
endforeach()

# A link by name to an entity in another layer: --check fails and says why.
file(READ "${G}/Scenes/layered.lighting.swscene" lighting)
string(REPLACE "entity @33333333-3333-4333-8333-333333333333" "entity \"Crate\"" lighting "${lighting}")
file(WRITE "${G}/Scenes/layered.lighting.swscene" "${lighting}")
execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null --check
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 1 OR NOT out MATCHES "'Crate' is in another layer")
    message(FATAL_ERROR "a link by name across layers: --check exit ${code}, expected 1 naming it\n${out}\n${err}")
endif()
message(STATUS "scene layers: checked with their scene, cooked together, a link by name across layers fails")
