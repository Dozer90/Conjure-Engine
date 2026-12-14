# Checks of the editor package's install rules (cmake/ConjurePackaging.cmake, ticket #101) that are only string
# handling, kept apart so cmake/ConjurePackagingChecksProbe.cmake can run them in script mode on every platform.

include_guard(GLOBAL)

# Sets <outProblem> to why the editor package would have no managed/, the export-flavoured managed SDK an installed
# editor runs its scripts from and exports with (owner decision OWN-INSTALL), or to "" when it would have one or needs
# none; and <outFatal> to whether the configure must stop for it, which a tree whose binaries ship does (<shipping>:
# CONJURE_TRIM_BUILD_PATHS), so a renamed target or a lost managed output fails before any package exists. Other
# single-config trees include the packaging rules too, and a tree without a .NET SDK still configures.
# <scripting> is CONJURE_WITH_SCRIPTING, <hasExportTarget> whether the target conjure_managed_sdk_export exists, and
# <directory> its CONJURE_MANAGED_OUTPUT_DIR property (empty, or ending in -NOTFOUND, when it has none).
function(conjure_package_managed_check outProblem outFatal shipping scripting hasExportTarget directory)
    set(problem "")
    if(hasExportTarget)
        if(directory STREQUAL "" OR directory MATCHES "-NOTFOUND$")
            set(problem "the build target conjure_managed_sdk_export names no CONJURE_MANAGED_OUTPUT_DIR")
        endif()
    elseif(scripting)
        set(problem "the build target conjure_managed_sdk_export does not exist (managed/CMakeLists.txt defines \
it, and the root CMakeLists.txt enters managed/ only with CONJURE_BUILD_MANAGED on)")
    endif()
    set(fatal OFF)
    if(shipping AND NOT problem STREQUAL "")
        set(fatal ON)
    endif()
    set(${outProblem} "${problem}" PARENT_SCOPE)
    set(${outFatal} ${fatal} PARENT_SCOPE)
endfunction()
