# sequence_cli (CN3, docs/Sequences.md): player --sequences and --check on a good sequence,
# a broken one and one whose binding names nobody, and --render-sequence's usage errors.
#   cmake -DPLAYER=player -DPROJECT=Tests/fixtures/sequence -DTEMP=dir -P SequenceCliCheck.cmake
foreach(var PLAYER PROJECT TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "SequenceCliCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
set(G "${TEMP}/Sequence")
file(COPY "${PROJECT}/" DESTINATION "${G}" PATTERN "Saved" EXCLUDE)
set(headless SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy)

function(run expect)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${G}" --renderer null ${ARGN}
        WORKING_DIRECTORY "${TEMP}" RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL expect)
        string(REPLACE ";" " " shown "${ARGN}")
        message(FATAL_ERROR "${shown}: expected exit ${expect}, got ${code}:\n${out}\n${err}")
    endif()
    set(out_text "${out}${err}" PARENT_SCOPE)
endfunction()
function(expect_text pattern what)
    if(NOT out_text MATCHES "${pattern}")
        message(FATAL_ERROR "${what}: expected \"${pattern}\" in:\n${out_text}")
    endif()
endfunction()

# Good files.
run(0 --sequences)
expect_text("Content/Sequences/cut.swsequence: 1.000 s, 2 bindings \\(0 spawned\\), 0 tracks, 0 keys, 0 events, 2 camera lines" "cut listed")
expect_text("Content/Sequences/spin.swsequence: 2.500 s, 1 binding \\(0 spawned\\), 2 tracks, 4 keys, 1 event" "spin listed")
run(0 --sequences Sequences/spin.swsequence --json "${TEMP}/good.json")
file(READ "${TEMP}/good.json" json)
string(JSON ok GET "${json}" ok)
string(JSON keys GET "${json}" sequences 0 keys)
if(NOT ok OR NOT keys EQUAL 4)
    message(FATAL_ERROR "--sequences --json: ok ${ok}, keys ${keys}:\n${json}")
endif()
run(0 --check)
expect_text("ok Content/Sequences/cut.swsequence" "--check reads every sequence")

# A broken file: its line, exit 1 for --sequences and --check.
file(WRITE "${G}/Content/Sequences/broken.swsequence" "swsequence 1\nduration 2\nbind a entity \"Cam A\"\ntrack a Transform.position\n  key 3 0 0 0\n")
run(1 --sequences)
expect_text("error Content/Sequences/broken.swsequence:5: time 3 is past the duration, 2" "the broken line")
run(1 --check)
expect_text("broken.swsequence:5" "--check names the broken line")
file(REMOVE "${G}/Content/Sequences/broken.swsequence")

# A field that can't be keyed: --sequences finds it without a scene.
file(WRITE "${G}/Content/Sequences/unkeyable.swsequence" "swsequence 1\nduration 2\nbind a entity \"Cam A\"\ntrack a Parent.entity\n  key 0 \"Floor\"\n")
run(1 --sequences Sequences/unkeyable.swsequence)
expect_text("SequenceFieldNotKeyable|can't be keyed" "an unkeyable field")
file(REMOVE "${G}/Content/Sequences/unkeyable.swsequence")

# A binding that names nobody: fine alone, a problem in the scene that plays it.
file(WRITE "${G}/Content/Sequences/cut.swsequence" "swsequence 1\nduration 1\nbind a entity \"Cam C\"\ncamera 0 a\n")
run(0 --sequences Sequences/cut.swsequence)
run(1 --check)
expect_text("entity 'Cut': [^\n]*cut.swsequence:3: no entity in the scene is named \"Cam C\"" "the missing binding, from the scene")

# --render-sequence's usage errors.
run(2 --render-sequence Cut)
expect_text("--render-sequence needs --out" "--out is needed")
run(2 --out "${TEMP}/frames")
expect_text("--out goes with --render-sequence" "--out alone")
run(2 --render-draft)
expect_text("--render-draft goes with --render-sequence" "--render-draft alone")
run(2 --render-sequence Cut --out "${TEMP}/frames" --fps 25)
expect_text("tick rate \\(60\\) must be a whole multiple" "a frame rate the tick rate isn't a multiple of")
message(STATUS "sequence_cli: all passed")
