# package_content(<out> <package>): the folder of a package that holds Binaries/ and Game/.
# That's the package itself, or on macOS its <name>.app/Contents/Resources (docs/Packaging.md).
function(package_content out package)
    file(GLOB apps LIST_DIRECTORIES true "${package}/*.app")
    foreach(app ${apps})
        if(EXISTS "${app}/Contents/Resources/Binaries/shockwave-package.txt")
            set(${out} "${app}/Contents/Resources" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out} "${package}" PARENT_SCOPE)
endfunction()
