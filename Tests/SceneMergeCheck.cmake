# Scene diff and merge (TW1, docs/TeamWorkflow.md#scene-diff-and-merge): each case writes
# "ours" and "theirs" as edits of Tests/fixtures/merge/Scenes/base.swscene, runs
# player --merge-scene and checks the result with --diff-scene; every merged scene must pass
# --check. Also: --diff-scene ignores block order, and --check reports a duplicated identity.
#   -DPLAYER=player -DFIXTURE=Tests/fixtures/merge -DTEMP=dir
foreach(var PLAYER FIXTURE TEMP)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "SceneMergeCheck.cmake needs -D${var}=...")
    endif()
endforeach()
file(REMOVE_RECURSE "${TEMP}")
file(COPY "${FIXTURE}/" DESTINATION "${TEMP}/project" PATTERN "Saved" EXCLUDE)
set(scenes "${TEMP}/project/Scenes")
set(work "${TEMP}/work")
file(MAKE_DIRECTORY "${work}")
file(READ "${FIXTURE}/Scenes/base.swscene" base)
set(headless SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy)

# edit(out text OLD NEW [OLD NEW]...): text with each OLD (which must be there) replaced.
function(edit out text)
    set(args ${ARGN})
    list(LENGTH args n)
    math(EXPR last "${n} - 1")
    foreach(i RANGE 0 ${last} 2)
        math(EXPR j "${i} + 1")
        list(GET args ${i} old)
        list(GET args ${j} new)
        string(FIND "${text}" "${old}" at)
        if(at LESS 0)
            message(FATAL_ERROR "edit: '${old}' isn't in the text")
        endif()
        string(REPLACE "${old}" "${new}" text "${text}")
    endforeach()
    set(${out} "${text}" PARENT_SCOPE)
endfunction()

# merge(case ours theirs expected): merges into the project's Scenes/<case>.swscene.
function(merge name ours theirs expected)
    file(WRITE "${work}/${name}.base.swscene" "${base}")
    file(WRITE "${work}/${name}.ours.swscene" "${ours}")
    file(WRITE "${work}/${name}.theirs.swscene" "${theirs}")
    execute_process(COMMAND "${PLAYER}" --merge-scene "${work}/${name}.base.swscene" "${work}/${name}.ours.swscene"
                            "${work}/${name}.theirs.swscene" --out "${scenes}/${name}.swscene"
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL ${expected})
        message(FATAL_ERROR "${name}: --merge-scene exit ${code}, expected ${expected}\n${out}\n${err}")
    endif()
    file(READ "${scenes}/${name}.swscene" merged)
    set(merged "${merged}" PARENT_SCOPE)
    set(mergeOut "${out}" PARENT_SCOPE)
endfunction()

function(expect name text what)
    string(FIND "${text}" "${what}" at)
    if(at LESS 0)
        message(FATAL_ERROR "${name}: expected '${what}' in:\n${text}")
    endif()
endfunction()

function(expect_not name text what)
    string(FIND "${text}" "${what}" at)
    if(NOT at LESS 0)
        message(FATAL_ERROR "${name}: didn't expect '${what}' in:\n${text}")
    endif()
endfunction()

set(guard "\nentity \"Guard\"\n  Transform\n    position 5 0 5\n  PersistentIdentity\n    id \"55555555-5555-4555-8555-555555555555\"\nend\n")
set(barrel "\nentity \"Barrel\"\n  Transform\n    position -5 0 5\n  PersistentIdentity\n    id \"66666666-6666-4666-8666-666666666666\"\nend\n")

# 1. Both sides add a different entity: both are there.
merge(both_add "${base}${guard}" "${base}${barrel}" 0)
# Ours' additions, then theirs', after the entity they followed.
expect(both_add "${merged}" "end\n\nentity \"Guard\"")
expect(both_add "${merged}" "end\n\nentity \"Barrel\"")
string(FIND "${merged}" "entity \"Guard\"" guardAt)
string(FIND "${merged}" "entity \"Barrel\"" barrelAt)
if(NOT guardAt LESS barrelAt)
    message(FATAL_ERROR "both_add: theirs' addition should follow ours':\n${merged}")
endif()

# 2. Both move a different entity: both moves are kept.
edit(ours "${base}" "position -2 0.5 0" "position -3 0.5 0")
edit(theirs "${base}" "position 2 0.5 0" "position 3 0.5 1")
merge(both_move "${ours}" "${theirs}" 0)
expect(both_move "${merged}" "position -3 0.5 0")
expect(both_move "${merged}" "position 3 0.5 1")

# 3. One side edits a field, the other deletes the entity: a conflict, ours kept.
string(FIND "${base}" "\nentity \"Crate B\"" from)
string(FIND "${base}" "\nentity \"Lamp\"" to)
math(EXPR length "${to} - ${from}")
string(SUBSTRING "${base}" ${from} ${length} crateB)
string(REPLACE "${crateB}" "" withoutCrateB "${base}")
edit(ours "${base}" "tint 0.2 0.5 0.8 1" "tint 1 0 0 1")
merge(edit_delete "${ours}" "${withoutCrateB}" 1)
expect(edit_delete "${merged}" "tint 1 0 0 1")
file(READ "${scenes}/edit_delete.swscene.conflicts.txt" conflicts)
expect(edit_delete "${conflicts}" "entity \"Crate B\"")
expect(edit_delete "${conflicts}" "(entity)")
file(REMOVE "${scenes}/edit_delete.swscene.conflicts.txt")

# 4. Both edit a different field of one component: both kept.
edit(ours "${base}" "intensity 1\n    range 5" "intensity 4\n    range 5")
edit(theirs "${base}" "intensity 1\n    range 5" "intensity 1\n    range 9")
merge(two_fields "${ours}" "${theirs}" 0)
expect(two_fields "${merged}" "intensity 4\n    range 9")

# 5. Both edit one field differently: a conflict, ours kept.
edit(ours "${base}" "position -2 0.5 0" "position -3 0.5 0")
edit(theirs "${base}" "position -2 0.5 0" "position -4 0.5 0")
merge(same_field "${ours}" "${theirs}" 1)
expect(same_field "${merged}" "position -3 0.5 0")
expect(same_field "${mergeOut}" "Transform.position: base -2 0.5 0, ours -3 0.5 0, theirs -4 0.5 0")
file(READ "${scenes}/same_field.swscene.conflicts.txt" conflicts)
expect(same_field "${conflicts}" "entity \"Crate A\" (@33333333...) | Transform.position | -2 0.5 0 | -3 0.5 0 | -4 0.5 0")
file(REMOVE "${scenes}/same_field.swscene.conflicts.txt")

# 6. A file merged with itself over its base gives the same world, and so does base thrice.
merge(self "${base}${guard}" "${base}${guard}" 0)
file(WRITE "${work}/self.expected.swscene" "${base}${guard}")
execute_process(COMMAND "${PLAYER}" --diff-scene "${work}/self.expected.swscene" "${scenes}/self.swscene"
    RESULT_VARIABLE code OUTPUT_VARIABLE out)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "self: the merge differs from the file merged with itself:\n${out}")
endif()
merge(unchanged "${base}" "${base}" 0)
execute_process(COMMAND "${PLAYER}" --diff-scene "${FIXTURE}/Scenes/base.swscene" "${scenes}/unchanged.swscene"
    RESULT_VARIABLE code OUTPUT_VARIABLE out)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "unchanged: base merged with itself differs:\n${out}")
endif()

# 7. --diff-scene: blocks in another order aren't a difference; a change is, entity by entity.
string(REPLACE "${crateB}" "" reordered "${base}")
set(reordered "${reordered}${crateB}")
file(WRITE "${work}/reordered.swscene" "${reordered}")
execute_process(COMMAND "${PLAYER}" --diff-scene "${FIXTURE}/Scenes/base.swscene" "${work}/reordered.swscene"
    RESULT_VARIABLE code OUTPUT_VARIABLE out)
if(NOT code EQUAL 0 OR NOT out MATCHES "no differences")
    message(FATAL_ERROR "diff: reordered blocks reported as different (exit ${code}):\n${out}")
endif()
execute_process(COMMAND "${PLAYER}" --diff-scene "${FIXTURE}/Scenes/base.swscene" "${scenes}/both_move.swscene"
    RESULT_VARIABLE code OUTPUT_VARIABLE out)
if(NOT code EQUAL 1)
    message(FATAL_ERROR "diff: expected exit 1 for a changed scene, got ${code}\n${out}")
endif()
expect(diff "${out}" "both_move.swscene: 0 added, 0 removed, 2 changed")
expect(diff "${out}" "~ entity \"Crate A\" (@33333333...)\n  Transform.position -2 0.5 0 -> -3 0.5 0")
execute_process(COMMAND "${PLAYER}" --diff-scene "${FIXTURE}/Scenes/base.swscene" "${work}/missing.swscene"
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 2)
    message(FATAL_ERROR "diff: a missing file should exit 2, got ${code}")
endif()

# 8. Every merged scene passes --check.
execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${TEMP}/project" --renderer null
                        --check
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "the merged scenes don't pass --check (exit ${code}):\n${out}\n${err}")
endif()

# 9. Two entities with one identity (what a bad merge makes): --check says so.
edit(duplicate "${base}" "44444444-4444-4444-8444-444444444444" "33333333-3333-4333-8333-333333333333")
file(WRITE "${scenes}/duplicate.swscene" "${duplicate}")
execute_process(COMMAND ${CMAKE_COMMAND} -E env ${headless} "${PLAYER}" --project "${TEMP}/project" --renderer null
                        --check
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 1)
    message(FATAL_ERROR "a duplicated identity: --check exit ${code}, expected 1\n${out}\n${err}")
endif()
expect(duplicate "${out}" "entity 'Crate B': PersistentIdentity \"33333333-3333-4333-8333-333333333333\" is also on 'Crate A'")
message(STATUS "scene merge: 6 merges, diff, --check and duplicate identities as expected")
