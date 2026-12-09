# Build configurations.
#
#   Debug         - no optimisation, full debug info, asserts, editor, dev tooling.
#   Development   - optimised with debug info, asserts (CONJURE_VERIFY + CONJURE_ASSERT), editor,
#                   profiling. The day-to-day configuration for engine and game developers.
#   Distribution  - fully optimised, no asserts, no editor, no dev tooling. What ships to players.
#
# This file is included before project() so the configuration list is in place when the
# compiler flags are initialised.
#
# The editor is never part of a Distribution build (docs/design/04_editor.md 8). A multi-config generator
# builds every configuration from one set of targets, so such a tree offers Distribution only when
# CONJURE_BUILD_EDITOR is OFF; the default (editor on) gives Debug and Development, and the single-config
# *-dist presets remain the way to build what ships. CONJURE_BUILD_EDITOR is read from the cache here because
# the option() itself is declared after project(); an entry that is not in the cache yet means the default ON.

get_property(CONJURE_IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if(CONJURE_IS_MULTI_CONFIG)
    if(DEFINED CONJURE_BUILD_EDITOR AND NOT CONJURE_BUILD_EDITOR)
        set(CMAKE_CONFIGURATION_TYPES "Debug;Development;Distribution" CACHE STRING "" FORCE)
    else()
        set(CMAKE_CONFIGURATION_TYPES "Debug;Development" CACHE STRING "" FORCE)
    endif()
else()
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE "Development" CACHE STRING "Build type" FORCE)
    endif()
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug;Development;Distribution")
endif()

# MSVC debug information (CMP0141, NEW under cmake_minimum_required 3.28): /Zi no longer sits in the
# CMAKE_<LANG>_FLAGS_<CONFIG> defaults but comes from this variable, whose built-in default names only Debug and
# RelWithDebInfo, and Development derives its flags from RelWithDebInfo's (conjure_derive_config_flags), so both
# configurations are named here. Distribution produces no PDB. Set before project(), the value initialises
# MSVC_DEBUG_INFORMATION_FORMAT on every target, fetched ones included; a value given on the command line wins.
if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,Development>:ProgramDatabase>")
endif()

# Sets <outVariable> to the problems of the cached C and C++ flags of a compiler with the MSVC front end (cl, and
# clang-cl) for <configurations>, one list entry per language and configuration, or to an empty list. A
# configuration compiles with CMAKE_<LANG>_FLAGS followed by CMAKE_<LANG>_FLAGS_<CONFIG>; Development and Distribution
# read the RelWithDebInfo and Release flags while theirs are empty, as conjure_derive_config_flags() derives them. A
# configuration with no flags at all is a problem, since CMake's MSVC defaults never leave both empty (Debug is
# '/DWIN32 /D_WINDOWS /EHsc /Ob0 /Od /RTC1' for C++), and so is an optimising configuration without /O1, /O2 or /Ox,
# whoever wrote its flags: Development is where the benchmarks are enforced. Flags chosen on purpose that keep an /O
# switch pass. Other front ends (GCC, Clang, AppleClang) are not checked; their CMAKE_<LANG>_FLAGS is empty by default.
function(conjure_msvc_flag_problems outVariable configurations)
    set(problems "")
    foreach(lang IN ITEMS C CXX)
        if(NOT CMAKE_${lang}_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            continue()
        endif()
        foreach(configuration IN LISTS configurations)
            string(TOUPPER "${configuration}" configurationUpper)
            set(configurationFlags "${CMAKE_${lang}_FLAGS_${configurationUpper}}")
            if(configurationFlags STREQUAL "" AND configurationUpper STREQUAL "DEVELOPMENT")
                set(configurationFlags "${CMAKE_${lang}_FLAGS_RELWITHDEBINFO}")
            elseif(configurationFlags STREQUAL "" AND configurationUpper STREQUAL "DISTRIBUTION")
                set(configurationFlags "${CMAKE_${lang}_FLAGS_RELEASE}")
            endif()
            string(STRIP "${CMAKE_${lang}_FLAGS} ${configurationFlags}" flags)
            if(flags STREQUAL "")
                list(APPEND problems "${lang} ${configuration}: no flags at all")
            elseif(configurationUpper MATCHES "^(DEVELOPMENT|DISTRIBUTION|RELEASE|RELWITHDEBINFO|MINSIZEREL)$"
                AND NOT flags MATCHES "(^|[ \t])[-/]O[12x]")
                list(APPEND problems "${lang} ${configuration}: '${flags}' has no /O1, /O2 or /Ox")
            endif()
        endforeach()
    endforeach()
    set(${outVariable} "${problems}" PARENT_SCOPE)
endfunction()

# Sets <outVariable> to the command, run from the repository root, that gives the tree in CMAKE_BINARY_DIR a fresh
# cache through tools/build.py. --fresh forgets every -D option given before, so the command passes the tree's
# CONJURE_* cache entries again (any type but INTERNAL and STATIC, so a -D given without a type counts), quoted when
# a value holds a space, a tab or a semicolon. The preset follows CMakePresets.json: windows-vs for a Visual Studio
# <generator>, otherwise windows-msvc-asan when CONJURE_ENABLE_ASAN is set and the windows-msvc-* preset of
# <buildType> (Debug when it is neither Development nor Distribution, as in a Ninja Multi-Config tree). When
# <generator> is not the one that preset names, -G "<generator>" follows --fresh, so the tree keeps its generator.
function(conjure_msvc_repair_command outVariable generator buildType)
    if(generator MATCHES "^Visual Studio")
        set(preset "windows-vs")
        set(presetGenerator "Visual Studio 18 2026")
    else()
        set(presetGenerator "Ninja")
        if(CONJURE_ENABLE_ASAN)
            set(preset "windows-msvc-asan")
        elseif(buildType STREQUAL "Development")
            set(preset "windows-msvc-dev")
        elseif(buildType STREQUAL "Distribution")
            set(preset "windows-msvc-dist")
        else()
            set(preset "windows-msvc-debug")
        endif()
    endif()
    set(options "")
    if(NOT generator STREQUAL presetGenerator)
        string(APPEND options " -G \"${generator}\"")
    endif()
    get_property(cacheEntries DIRECTORY PROPERTY CACHE_VARIABLES)
    foreach(entry IN LISTS cacheEntries)
        get_property(entryType CACHE "${entry}" PROPERTY TYPE)
        if(NOT entry MATCHES "^CONJURE_" OR entryType STREQUAL "INTERNAL" OR entryType STREQUAL "STATIC")
            continue()
        endif()
        set(option "-D${entry}=$CACHE{${entry}}")
        if(option MATCHES "[ \t;]")
            set(option "\"${option}\"")
        endif()
        string(APPEND options " ${option}")
    endforeach()
    string(CONCAT command "python tools/build.py --preset ${preset} --build-dir \"${CMAKE_BINARY_DIR}\" "
        "--configure-only -- --fresh${options}")
    set(${outVariable} "${command}" PARENT_SCOPE)
endfunction()

# Derive the custom configurations from the standard ones once the compiler is known.
# CMAKE_<LANG>_FLAGS_<CONFIG> are initialised by project(), so the root CMakeLists.txt
# calls conjure_derive_config_flags() immediately after project().
function(conjure_derive_config_flags)
    # A Ninja tree configured from a shell without the MSVC environment (cmake --preset or cmake -S . -B <tree>
    # instead of tools/build.py, which imports vcvars64.bat) fails to find cl, but that first configure has already
    # cached empty CMAKE_<LANG>_FLAGS and CMAKE_<LANG>_FLAGS_<CONFIG> (and empty linker flags). A later configure with
    # the environment identifies MSVC yet never re-initialises a cached value, so Development would derive its flags
    # from the empty RelWithDebInfo ones and build at /Od, and Debug would lose /RTC1 and the linker's /debug. The
    # check runs before anything is derived, so such a tree is refused instead of building wrong, and the message
    # gives the repair: only a fresh cache brings CMake's defaults back (conjure_msvc_repair_command). The linker
    # flags are poisoned by the same failed configure, so the compiler-flag check stands in for them.
    get_property(isMultiConfig GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(isMultiConfig)
        set(configurations "${CMAKE_CONFIGURATION_TYPES}")
    else()
        set(configurations "${CMAKE_BUILD_TYPE}")
    endif()
    conjure_msvc_flag_problems(flagProblems "${configurations}")
    if(flagProblems)
        conjure_msvc_repair_command(repairCommand "${CMAKE_GENERATOR}" "${CMAKE_BUILD_TYPE}")
        list(JOIN flagProblems "\n  " flagProblemLines)
        message(FATAL_ERROR
            "The compiler flags cached in ${CMAKE_BINARY_DIR} are not CMake's MSVC defaults:\n"
            "  ${flagProblemLines}\n"
            "This tree was most likely configured first from a shell without the MSVC environment (cmake --preset "
            "or cmake -S <source> -B <tree> instead of tools/build.py): that configure could not find cl and cached "
            "empty compiler and linker flags, which CMake never initialises again, so Development would build at /Od "
            "and Debug without /RTC1. If you set these flags yourself, keep every configuration's flags non-empty "
            "and give every optimising configuration an /O1, /O2 or /Ox switch. Otherwise repair the tree from the "
            "repository root with a fresh cache; --fresh forgets every -D option, so the command passes this tree's "
            "CONJURE_* options again (add any other -D option it was configured with, and use its own preset if it "
            "came from another one):\n"
            "  ${repairCommand}\n"
            "Configure Windows trees only through tools/build.py, which imports the MSVC environment itself."
        )
    endif()

    foreach(lang IN ITEMS C CXX)
        if(NOT CMAKE_${lang}_FLAGS_DEVELOPMENT)
            set(CMAKE_${lang}_FLAGS_DEVELOPMENT "${CMAKE_${lang}_FLAGS_RELWITHDEBINFO}"
                CACHE STRING "Flags used by the ${lang} compiler during Development builds." FORCE)
        endif()
        if(NOT CMAKE_${lang}_FLAGS_DISTRIBUTION)
            set(CMAKE_${lang}_FLAGS_DISTRIBUTION "${CMAKE_${lang}_FLAGS_RELEASE}"
                CACHE STRING "Flags used by the ${lang} compiler during Distribution builds." FORCE)
        endif()
    endforeach()

    # Development does not link incrementally: MSVC's RelWithDebInfo flags carry /INCREMENTAL, whose function
    # padding and jump thunks skew the benchmarks enforced in Development (tests/benchmarks/README.md). The rewrite
    # also runs on a value already in the cache, so a tree configured before it loses /INCREMENTAL as well. Debug
    # keeps incremental linking. Only MSVC-style linkers know the flag, so elsewhere the replacement finds nothing.
    foreach(kind IN ITEMS EXE SHARED MODULE STATIC)
        set(developmentLinkerFlags "${CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT}")
        if(NOT developmentLinkerFlags)
            set(developmentLinkerFlags "${CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO}")
        endif()
        string(REGEX REPLACE "(^| )/INCREMENTAL( |$)" "\\1/INCREMENTAL:NO\\2" developmentLinkerFlags
            "${developmentLinkerFlags}")
        set(CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT "${developmentLinkerFlags}"
            CACHE STRING "Flags used by the linker during Development builds." FORCE)
        if(NOT CMAKE_${kind}_LINKER_FLAGS_DISTRIBUTION)
            set(CMAKE_${kind}_LINKER_FLAGS_DISTRIBUTION "${CMAKE_${kind}_LINKER_FLAGS_RELEASE}"
                CACHE STRING "Flags used by the linker during Distribution builds." FORCE)
        endif()
    endforeach()

    # Imported targets that only know the standard configurations map onto ours.
    set(CMAKE_MAP_IMPORTED_CONFIG_DEVELOPMENT "RelWithDebInfo;Release;" CACHE STRING "" FORCE)
    set(CMAKE_MAP_IMPORTED_CONFIG_DISTRIBUTION "Release;RelWithDebInfo;" CACHE STRING "" FORCE)
endfunction()
