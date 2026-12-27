# Where a package keeps its parts (docs/Packaging.md): Binaries/ and Game/ on Windows and
# Linux, inside <game>.app on macOS. package_layout(<prefix> <package>) sets
#   <prefix>_BIN   the program, its libraries, plugins/ and modules/
#   <prefix>_DATA  what the program reads: shaders/, fonts/, the package marker, icons
#   <prefix>_GAME  the project
function(package_layout prefix package)
    file(GLOB apps LIST_DIRECTORIES true "${package}/*.app")
    if(apps)
        list(GET apps 0 app)
        set(${prefix}_BIN "${app}/Contents/MacOS" PARENT_SCOPE)
        set(${prefix}_DATA "${app}/Contents/Resources" PARENT_SCOPE)
        set(${prefix}_GAME "${app}/Contents/Resources/Game" PARENT_SCOPE)
    else()
        set(${prefix}_BIN "${package}/Binaries" PARENT_SCOPE)
        set(${prefix}_DATA "${package}/Binaries" PARENT_SCOPE)
        set(${prefix}_GAME "${package}/Game" PARENT_SCOPE)
    endif()
endfunction()
