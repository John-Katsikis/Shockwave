# The Material window's preview sphere (the polish pass, docs/MaterialSchema.md#the-material-window):
# `editor --material ... --material-preview-test` opens stone-detail.swmaterial and checks the
# viewport draws more with the preview sphere on than off. Works on a copy of the fixtures.
#   -DEDITOR=editor -DFIXTURE=Tests/fixtures/graphics -DTEMP=dir
file(REMOVE_RECURSE "${TEMP}")
file(MAKE_DIRECTORY "${TEMP}")
file(COPY "${FIXTURE}/" DESTINATION "${TEMP}/graphics")
execute_process(COMMAND "${EDITOR}" "${TEMP}/graphics/Graphics.swproject" --prefs "${TEMP}/prefs"
                        --material materials/stone-detail.swmaterial --material-preview-test
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0 OR NOT out MATCHES "material preview: a sphere with materials/stone-detail.swmaterial in the viewport; ok")
    message(FATAL_ERROR "editor --material-preview-test: exit ${result}\n${out}\n${err}")
endif()
file(REMOVE_RECURSE "${TEMP}")
