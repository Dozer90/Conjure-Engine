# Probe of cmake/ConjurePackagingChecks.cmake (ticket #101), run in script mode:
#
#   cmake -P cmake/ConjurePackagingChecksProbe.cmake
#
# It runs conjure_package_managed_check() over every case the function tells apart, with stand-in values, and compares
# the problem and the fatal flag with the ones expected. No project and no file system access are involved. It prints
# "packaging checks probe: passed" and exits 0, or names every case that failed and exits 1 (CTest
# build.package_managed_rule).

include("${CMAKE_CURRENT_LIST_DIR}/ConjurePackagingChecks.cmake")

set_property(GLOBAL PROPERTY PROBE_FAILURES "")

# Runs the check for <shipping>, <scripting>, <hasExportTarget> and <directory>, and compares the problem it gives
# with <problemStart> (how the problem must start; empty: no problem) and its fatal flag with <fatal>.
function(probe_case label shipping scripting hasExportTarget directory problemStart fatal)
    conjure_package_managed_check(problem isFatal "${shipping}" "${scripting}" "${hasExportTarget}" "${directory}")
    set(problemMatches OFF)
    if(problemStart STREQUAL "")
        if(problem STREQUAL "")
            set(problemMatches ON)
        endif()
    else()
        string(FIND "${problem}" "${problemStart}" index)
        if(index EQUAL 0)
            set(problemMatches ON)
        endif()
    endif()
    set(fatalMatches OFF)
    if((fatal AND isFatal) OR (NOT fatal AND NOT isFatal))
        set(fatalMatches ON)
    endif()
    if(NOT problemMatches OR NOT fatalMatches)
        set_property(GLOBAL APPEND PROPERTY PROBE_FAILURES
            "${label}: expected [${problemStart}] fatal ${fatal}, got [${problem}] fatal ${isFatal}")
    endif()
endfunction()

set(noTarget "the build target conjure_managed_sdk_export does not exist")
set(noOutput "the build target conjure_managed_sdk_export names no CONJURE_MANAGED_OUTPUT_DIR")

# A tree whose binaries ship (CONJURE_TRIM_BUILD_PATHS): an editor with scripting must carry managed/.
probe_case("a shipping tree with scripting and the SDK target installs it" ON ON ON "C:/b/bin/managed_export" "" OFF)
probe_case("a shipping tree with scripting and no SDK target stops its configure" ON ON OFF "" "${noTarget}" ON)
probe_case("a shipping tree whose SDK target names no output stops its configure" ON ON ON "" "${noOutput}" ON)
probe_case("a shipping tree whose SDK target's output property is unset stops its configure" ON ON ON
    "conjurePackageManagedDirectory-NOTFOUND" "${noOutput}" ON)
probe_case("a shipping tree without scripting needs no SDK" ON OFF OFF "" "" OFF)
probe_case("a shipping tree without scripting still refuses an SDK target without output" ON OFF ON "" "${noOutput}"
    ON)

# Any other single-config tree: the same problems, said and not fatal.
probe_case("a development tree with scripting and no SDK target only says so" OFF ON OFF "" "${noTarget}" OFF)
probe_case("a development tree whose SDK target names no output only says so" OFF ON ON "" "${noOutput}" OFF)
probe_case("a development tree with the SDK target installs it" OFF ON ON "/b/bin/managed_export" "" OFF)

get_property(failures GLOBAL PROPERTY PROBE_FAILURES)
if(failures)
    list(JOIN failures "\n  " failureText)
    message(FATAL_ERROR "packaging checks probe: failed:\n  ${failureText}")
endif()
message(STATUS "packaging checks probe: passed")
