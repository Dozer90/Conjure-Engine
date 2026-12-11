# The Visual C++ runtime DLLs a set of binaries imports (ticket #218, code sweep F790, docs/design/06_engine_loop.md
# 3.6 step 5 and D14). A script, run with cmake -P:
#
#   cmake -DCONJURE_CRT_BINARIES=<file>*<file>...      the executables and libraries whose imports count
#         -DCONJURE_CRT_DESTINATION=<folder>           where the libraries belong (next to the binaries)
#         [-DCONJURE_CRT_SOURCE_DIRECTORY=<folder>]    COPY: the redistributable folder to copy them from
#         [-DCONJURE_CRT_MODE=COPY|CHECK]              default COPY
#         [-DCONJURE_CRT_DUMPBIN=<dumpbin.exe>]        the tool that reads the imports; default: found on PATH
#         -P ConjureMsvcRuntimeImports.cmake
#
# The binaries' imports are read recursively, so a runtime library that imports another one brings it along, and
# only the names vcruntime140*.dll and msvcp140*.dll count: the Universal CRT ships with Windows 10 and later.
#
# COPY places every imported library from the source folder into the destination and removes every other
# vcruntime140*.dll and msvcp140*.dll there, a copy an earlier build left included, so the destination holds
# exactly the imported set. A Distribution build runs it after linking conjure_runtime (runtime/CMakeLists.txt),
# which makes the bin folder an export copies from hold that set and nothing else; the editor's package runs it
# over the installed editor (cmake/ConjurePackaging.cmake). An imported library the source folder lacks, or one of
# the debug runtime (which must not be redistributed), fails the script.
#
# CHECK changes nothing: it fails unless the destination holds exactly the imported set, and prints
# "msvc runtime imports: passed" when it does (the CTest entry runtime.msvc_runtime_imports).

cmake_minimum_required(VERSION 3.28)
# Paths are matched as file(GET_RUNTIME_DEPENDENCIES) normalises them (CMake 4.3; older versions have no policy).
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()

if(NOT CONJURE_CRT_MODE)
    set(CONJURE_CRT_MODE "COPY")
endif()
if(NOT CONJURE_CRT_MODE MATCHES "^(COPY|CHECK)$")
    message(FATAL_ERROR "msvc runtime imports: CONJURE_CRT_MODE must be COPY or CHECK, not '${CONJURE_CRT_MODE}'")
endif()
foreach(required IN ITEMS CONJURE_CRT_BINARIES CONJURE_CRT_DESTINATION)
    if(NOT ${required})
        message(FATAL_ERROR "msvc runtime imports: ${required} is required")
    endif()
endforeach()
if(CONJURE_CRT_MODE STREQUAL "COPY" AND NOT IS_DIRECTORY "${CONJURE_CRT_SOURCE_DIRECTORY}")
    message(FATAL_ERROR "msvc runtime imports: COPY needs CONJURE_CRT_SOURCE_DIRECTORY, the redistributable folder "
                        "('${CONJURE_CRT_SOURCE_DIRECTORY}' is not one)")
endif()

# The binaries arrive separated by '*', which no Windows path holds: a ';' would split the -D argument of a custom
# command, and cmd.exe, which runs a POST_BUILD step under Ninja, would take a '|' for a pipe.
string(REPLACE "*" ";" binaries "${CONJURE_CRT_BINARIES}")
set(executables "")
set(libraries "")
foreach(binary IN LISTS binaries)
    if(NOT EXISTS "${binary}")
        message(FATAL_ERROR "msvc runtime imports: '${binary}' does not exist")
    endif()
    if(binary MATCHES "\\.[Ee][Xx][Ee]$")
        list(APPEND executables "${binary}")
    else()
        list(APPEND libraries "${binary}")
    endif()
endforeach()

set(CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM "windows+pe")
set(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL "dumpbin")
if(CONJURE_CRT_DUMPBIN)
    set(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND "${CONJURE_CRT_DUMPBIN}")
endif()
# Only the two runtime families are followed; Windows reports its own DLL names in lower case.
file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES ${executables}
    LIBRARIES ${libraries}
    RESOLVED_DEPENDENCIES_VAR resolved
    UNRESOLVED_DEPENDENCIES_VAR unresolved
    PRE_INCLUDE_REGEXES "^(vcruntime140|msvcp140)[^/\\\\]*\\.dll$"
    PRE_EXCLUDE_REGEXES ".*"
)

# The names alone matter: a resolved one names the copy installed on this machine, never the one that ships.
set(imported "")
foreach(dependency IN LISTS resolved unresolved)
    cmake_path(GET dependency FILENAME name)
    string(TOLOWER "${name}" name)
    list(APPEND imported "${name}")
endforeach()
list(REMOVE_DUPLICATES imported)
list(SORT imported)
if(NOT imported)
    message(FATAL_ERROR "msvc runtime imports: ${CONJURE_CRT_BINARIES} import no vcruntime140*.dll or msvcp140*.dll; "
                        "a build against the static runtime (/MT) ships none and needs no copy")
endif()
# The debug runtime carries a 'd' right after "140" (vcruntime140d.dll, msvcp140d_atomic_wait.dll) or at the end of
# the name (vcruntime140_1d.dll); Microsoft does not allow it to be redistributed.
foreach(name IN LISTS imported)
    if(name MATCHES "^(vcruntime140|msvcp140)(d.*|.*d)\\.dll$")
        message(FATAL_ERROR "msvc runtime imports: the binaries import the debug runtime ('${name}'), which must not "
                            "be redistributed: only a Development or Distribution build is shipped")
    endif()
endforeach()

# What lies in the destination now. The glob is no source list: it finds what earlier builds left there.
file(GLOB present LIST_DIRECTORIES false
    "${CONJURE_CRT_DESTINATION}/vcruntime140*.dll" "${CONJURE_CRT_DESTINATION}/msvcp140*.dll")
set(presentNames "")
foreach(file IN LISTS present)
    cmake_path(GET file FILENAME name)
    string(TOLOWER "${name}" name)
    list(APPEND presentNames "${name}")
endforeach()

if(CONJURE_CRT_MODE STREQUAL "CHECK")
    set(missing "${imported}")
    list(REMOVE_ITEM missing ${presentNames})
    set(extra "${presentNames}")
    list(REMOVE_ITEM extra ${imported})
    if(missing OR extra)
        message(FATAL_ERROR "msvc runtime imports: '${CONJURE_CRT_DESTINATION}' does not hold exactly what the "
                            "binaries import (${imported}); missing: '${missing}', not imported: '${extra}'")
    endif()
    message(STATUS "msvc runtime imports: passed (${imported})")
    return()
endif()

foreach(name IN LISTS imported)
    set(source "${CONJURE_CRT_SOURCE_DIRECTORY}/${name}")
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "msvc runtime imports: the binaries import '${name}', which the redistributable folder "
                            "'${CONJURE_CRT_SOURCE_DIRECTORY}' does not hold")
    endif()
    file(COPY_FILE "${source}" "${CONJURE_CRT_DESTINATION}/${name}" ONLY_IF_DIFFERENT)
endforeach()
foreach(file IN LISTS present)
    cmake_path(GET file FILENAME name)
    string(TOLOWER "${name}" name)
    if(NOT name IN_LIST imported)
        file(REMOVE "${file}")
    endif()
endforeach()
list(JOIN imported ", " importedText)
message(STATUS "msvc runtime imports: ${CONJURE_CRT_DESTINATION} holds ${importedText}")
