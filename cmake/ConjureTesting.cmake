# Test infrastructure helpers (docs/design/08_testing.md 3.8, docs/design/10_core.md 3).
#
#   conjure_add_test_module(<module> SOURCES <files> [DEPS <targets>] [ENGINE] [LINK_ENGINE_SHARED]
#                           [LABELS <labels>] [TIMEOUT <seconds>])
#
#     Creates the executable conjure_<module>_tests from SOURCES plus the shared doctest main
#     (tests/support/src/test_main.cpp) and the global operator new/delete replacement
#     (tests/support/src/tracked_global_new.cpp), linking conjure::<module> when that target exists
#     (test groups without a library of their own, such as `support` or `integration`, list what they
#     need in DEPS), conjure::test_support, conjure::platform_defines, conjure::warnings and
#     conjure::sanitizers. Every TEST_CASE becomes one CTest entry named "<module>.<case>" through
#     doctest_discover_tests(), run with --conjure-isolated from ${PROJECT_BINARY_DIR}/bin, labelled
#     "unit;<module>;<labels>", with TIMEOUT (default 120 s) and SKIP_RETURN_CODE 77.
#
#     LINK_ENGINE_SHARED (07_modules.md D1 and 5, R17) links the umbrella shared library
#     conjure::shared instead of the static conjure::<module>, together with
#     conjure::test_support_shared (tests/support, the same support sources compiled against the
#     shared library), so the executable and the plugins it loads share one engine copy. Such an
#     executable keeps the C runtime's allocation functions: tracked_global_new.cpp releases through
#     tracked_free, which is only correct for memory that came from the executable's own operator
#     new, while objects allocated inside conjure_shared come from the C runtime's (the file documents
#     the core::memory hooks that would make it CRT-compatible). memory_guard and allocation_scope
#     therefore count nothing in a LINK_ENGINE_SHARED executable. The option requires
#     conjure_finalise_engine() to have run (the root CMakeLists.txt does that before tests/).
#
#     ENGINE (08_testing.md D2, 3.8) additionally links conjure::test_support_engine (tests/support/engine:
#     headless_engine, input_script, world_builder, protocol_client, golden_image), or
#     conjure::test_support_engine_shared together with LINK_ENGINE_SHARED. The library exists only when
#     conjure::engine does, so a test module that asks for ENGINE in a configuration without the engine
#     is a configuration error (the module's own CMakeLists.txt is expected to return early in that case).
#
#     Multi-config generators (the windows-vs preset): doctest 2.4.11's discovery writes one
#     configuration-independent <target>_tests-<hash>.cmake per target from a POST_BUILD step, and
#     the label side file below has the same shape, so the CTest entries always reflect the
#     configuration built last (building Development after Debug makes `ctest -C Debug` run the
#     Development binaries). Single-config presets are unaffected; CMakePresets.json says so on the
#     windows-vs test preset.
#
#   conjure_add_test_executable(<name> SOURCES <files> [DEPS <targets>] [FOLDER <folder>]
#                               [LINK_ENGINE_SHARED])
#
#     The executable half of conjure_add_test_module without CTest registration: a doctest program
#     built from SOURCES plus the shared main. Used for helper programs the test tree spawns (the
#     support library's precondition child) and by conjure_add_test_module itself.
#     LINK_ENGINE_SHARED has the meaning described above.
#
#   conjure_link_tracked_new(<target>)
#
#     Compiles the global operator new/delete replacement (tracked_global_new.cpp) into one program,
#     with the link option ThreadSanitizer needs beside it (below). conjure_add_test_executable calls
#     it for every program it builds without LINK_ENGINE_SHARED; tests/benchmarks for conjure_benchmarks.
#
#   conjure_header_check(<target> [INCLUDE_ROOT <dir>])
#
#     Compiles every header listed in the target's CONJURE_PUBLIC_HEADERS property (set by
#     conjure_add_module / conjure_add_core_area, or by hand for the test support libraries) in its
#     own translation unit with the target's usage requirements and the project warning set, proving
#     each public header stands alone. Headers are included by their path relative to INCLUDE_ROOT,
#     engine/include by default (the support libraries pass their own include/ directory). The object
#     library <target>_header_check hangs off the aggregate target conjure_header_check, which is part
#     of ALL, so a header that does not compile alone breaks the build.
#
# Options: CONJURE_TEST_GOLDEN_IMAGES (OFF) registers the golden-image tests (tests/golden, label golden) with CTest;
# conjure_golden_tests is built either way where the renderer is. The test executables see it as the compile definition
# CONJURE_TEST_GOLDEN_IMAGES=1.
#
# CONJURE_PRECOMPILED_HEADERS (OFF, root CMakeLists.txt) gives every test program built by conjure_add_test_executable a
# precompiled header (conjure_apply_test_precompiled_header below); the header checks never get one.
#
# Test programs additionally receive CONJURE_TEST_WARNING_OPTIONS (below): the one warning that the
# doctest macros themselves trip on Clang 21+ (-Wc2y-extensions for __COUNTER__). Engine targets never
# see it.

include_guard(GLOBAL)

include(CheckLinkerFlag)
include(CMakePushCheckState)

option(CONJURE_TEST_GOLDEN_IMAGES "Register the golden-image tests with CTest (software rasteriser)" OFF)

set(CONJURE_TEST_SUPPORT_DIR "${PROJECT_SOURCE_DIR}/tests/support")
set(CONJURE_TEST_MAIN_SOURCE "${CONJURE_TEST_SUPPORT_DIR}/src/test_main.cpp")
set(CONJURE_TRACKED_NEW_SOURCE "${CONJURE_TEST_SUPPORT_DIR}/src/tracked_global_new.cpp")
set(CONJURE_TEST_DEFAULT_TIMEOUT 120)

# doctest's TEST_CASE / TEST_SUITE / REGISTER_LISTENER macros expand __COUNTER__ inside every test
# translation unit, which Clang 21+ reports as a C2y extension under -Wpedantic; -Werror then fails
# the build. Declaring doctest SYSTEM does not help because the expansion happens in the test file,
# and doctest 2.4.11 offers no configuration that avoids __COUNTER__. Engine code never uses it, so
# the option is applied to test programs only. check_cxx_compiler_flag() rejects unknown options,
# which leaves older Clang (and GCC, which has no such diagnostic) alone.
set(CONJURE_TEST_WARNING_OPTIONS "")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-Wno-c2y-extensions CONJURE_CXX_HAS_WNO_C2Y_EXTENSIONS)
    if(CONJURE_CXX_HAS_WNO_C2Y_EXTENSIONS)
        list(APPEND CONJURE_TEST_WARNING_OPTIONS -Wno-c2y-extensions)
    endif()
endif()


# CONJURE_PRECOMPILED_HEADERS (root CMakeLists.txt, #221) for one test program: the engine's standard header list
# (CONJURE_PRECOMPILED_HEADER_LIST, cmake/ConjureModule.cmake) and conjure/testing/doctest.h, which every test source
# includes. PRIVATE, and one per program: the programs differ in their definitions (CONJURE_TEST_EXECUTABLE_NAME and
# the paths below), which a shared one (REUSE_FROM) would require to match. The shared main defines
# DOCTEST_CONFIG_IMPLEMENT before it includes doctest.h, and doctest.h, already included by the precompiled header,
# would then not be read again, so the main is compiled without it.
function(conjure_apply_test_precompiled_header target)
    conjure_standard_precompiled_headers(headers)
    target_precompile_headers(${target} PRIVATE
        ${headers}
        "$<$<COMPILE_LANGUAGE:CXX>:${CONJURE_TEST_SUPPORT_DIR}/include/conjure/testing/doctest.h>"
    )
    set_source_files_properties("${CONJURE_TEST_MAIN_SOURCE}" TARGET_DIRECTORY ${target}
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON
    )
endfunction()


# The global operator new/delete replacement (08_testing.md D3) for one program: memory_guard and allocation_scope
# count through it. Under ThreadSanitizer the Clang driver also links the TSan C++ runtime (libclang_rt.tsan_cxx),
# whose new/delete object defines the same twenty operators, and the link failed on a multiple definition of each
# (#293). -fno-sanitize-link-c++-runtime leaves that runtime out. TSan still sees every block the replacement hands
# out: on Linux, where linux-clang-tsan runs, it allocates with posix_memalign and releases with free(), and the main
# TSan runtime intercepts both. Were UBSan ever combined with TSan, the option would also leave out UBSan's C++
# runtime; the linux-clang-tsan preset has UBSan off. The replacement itself is never left out under TSan: the
# counting gates would then count nothing.
function(conjure_link_tracked_new target)
    target_sources(${target} PRIVATE "${CONJURE_TRACKED_NEW_SOURCE}")
    source_group("support" FILES "${CONJURE_TRACKED_NEW_SOURCE}")
    if(NOT CONJURE_ENABLE_TSAN OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        return()
    endif()
    # Checked with TSan on, as the programs link: without a sanitizer the driver reports the option unused.
    cmake_push_check_state(RESET)
    set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=thread)
    check_linker_flag(CXX -fno-sanitize-link-c++-runtime CONJURE_LINKER_HAS_NO_SANITIZE_LINK_CXX_RUNTIME)
    cmake_pop_check_state()
    if(NOT CONJURE_LINKER_HAS_NO_SANITIZE_LINK_CXX_RUNTIME)
        message(WARNING
            "conjure_link_tracked_new(${target}): the linker refuses -fno-sanitize-link-c++-runtime, so the TSan "
            "C++ runtime's operators new and delete will clash with tracked_global_new.cpp's at link time"
        )
        return()
    endif()
    target_link_options(${target} PRIVATE -fno-sanitize-link-c++-runtime)
endfunction()


function(conjure_add_test_executable name)
    set(options LINK_ENGINE_SHARED)
    set(oneValueArgs FOLDER)
    set(multiValueArgs SOURCES DEPS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "conjure_add_test_executable(${name}): unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "conjure_add_test_executable(${name}): SOURCES is required")
    endif()
    if(NOT ARG_FOLDER)
        set(ARG_FOLDER "Tests")
    endif()

    set(mainSources "${CONJURE_TEST_MAIN_SOURCE}")
    set(supportLibrary conjure::test_support)
    if(ARG_LINK_ENGINE_SHARED)
        if(NOT TARGET conjure::shared OR NOT TARGET conjure::test_support_shared)
            message(FATAL_ERROR
                "conjure_add_test_executable(${name}): LINK_ENGINE_SHARED needs conjure::shared and "
                "conjure::test_support_shared; call conjure_finalise_engine() before adding tests/"
            )
        endif()
        set(supportLibrary conjure::test_support_shared)
    endif()

    add_executable(${name} ${ARG_SOURCES} ${mainSources})
    if(NOT ARG_LINK_ENGINE_SHARED)
        conjure_link_tracked_new(${name})
    endif()
    if(CONJURE_PRECOMPILED_HEADERS)
        conjure_apply_test_precompiled_header(${name})
    endif()

    # Tests may reach private module headers ("core/jobs/thread_name.h") through engine/src.
    target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/engine/src")
    target_compile_options(${name} PRIVATE ${CONJURE_TEST_WARNING_OPTIONS})

    target_link_libraries(${name}
        PRIVATE
            ${supportLibrary}
            conjure::platform_defines
            conjure::warnings
            conjure::sanitizers
            ${ARG_DEPS}
    )

    # Paths the shared main hands to conjure::testing::environment(). The output and temporary
    # roots are per executable so parallel CTest processes never share a directory.
    target_compile_definitions(${name}
        PRIVATE
            CONJURE_TEST_EXECUTABLE_NAME="${name}"
            CONJURE_TEST_REPO_ASSET_ROOT="${PROJECT_SOURCE_DIR}/tests/assets"
            CONJURE_TEST_DOWNLOADED_ASSET_ROOT="${PROJECT_SOURCE_DIR}/tests/.downloaded"
            CONJURE_TEST_OUTPUT_ROOT="${PROJECT_BINARY_DIR}/test_output/${name}"
            CONJURE_TEST_TEMP_ROOT="${PROJECT_BINARY_DIR}/test_tmp/${name}"
            $<$<BOOL:${CONJURE_TEST_GOLDEN_IMAGES}>:CONJURE_TEST_GOLDEN_IMAGES=1>
    )

    set_target_properties(${name} PROPERTIES FOLDER "${ARG_FOLDER}")
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${ARG_SOURCES})
    source_group("support" FILES ${mainSources})
endfunction()


function(conjure_add_test_module module)
    set(options ENGINE LINK_ENGINE_SHARED)
    set(oneValueArgs TIMEOUT)
    set(multiValueArgs SOURCES DEPS LABELS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "conjure_add_test_module(${module}): unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "conjure_add_test_module(${module}): SOURCES is required")
    endif()
    if(NOT ARG_TIMEOUT)
        set(ARG_TIMEOUT ${CONJURE_TEST_DEFAULT_TIMEOUT})
    endif()
    set(target "conjure_${module}_tests")
    set(moduleDeps "")
    set(linkOption "")
    if(ARG_LINK_ENGINE_SHARED)
        # The static conjure::<module> is inside conjure_shared; linking both would duplicate every
        # engine global (07_modules.md D1).
        set(moduleDeps conjure::shared)
        set(linkOption LINK_ENGINE_SHARED)
    elseif(TARGET conjure::${module})
        set(moduleDeps conjure::${module})
    endif()

    # ENGINE: the engine-level support library in the flavour that matches the engine linkage, so the
    # executable never holds two copies of the engine (one static, one inside conjure_shared).
    if(ARG_ENGINE)
        set(engineSupport conjure::test_support_engine)
        if(ARG_LINK_ENGINE_SHARED)
            set(engineSupport conjure::test_support_engine_shared)
        endif()
        if(NOT TARGET ${engineSupport})
            message(FATAL_ERROR
                "conjure_add_test_module(${module}): ENGINE needs ${engineSupport}, which exists only when "
                "conjure::engine is built and tests/support/engine was added before this test module"
            )
        endif()
        list(APPEND moduleDeps ${engineSupport})
    endif()

    conjure_add_test_executable(${target}
        SOURCES ${ARG_SOURCES}
        DEPS ${moduleDeps} ${ARG_DEPS}
        ${linkOption}
    )

    # One CTest entry per TEST_CASE (08_testing D1). TIMEOUT and SKIP_RETURN_CODE travel through
    # PROPERTIES; the label list cannot (doctestAddTests.cmake flattens nested lists), so it is
    # applied by a second TEST_INCLUDE_FILES script that runs after doctest's and uses the
    # <target>_TESTS variable doctest leaves behind.
    doctest_discover_tests(${target}
        TEST_PREFIX "${module}."
        EXTRA_ARGS --conjure-isolated
        WORKING_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
        PROPERTIES TIMEOUT ${ARG_TIMEOUT} SKIP_RETURN_CODE 77
    )

    set(labels "unit;${module}")
    if(ARG_LABELS)
        list(APPEND labels ${ARG_LABELS})
    endif()
    list(REMOVE_DUPLICATES labels)

    # Inside the generated script the quoted label list stays one argument, semicolons included.
    set(labelsFile "${CMAKE_CURRENT_BINARY_DIR}/${target}_labels.cmake")
    file(WRITE "${labelsFile}"
        "if(DEFINED ${target}_TESTS)\n"
        "    set_tests_properties(\${${target}_TESTS} PROPERTIES LABELS \"${labels}\")\n"
        "endif()\n"
    )
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${labelsFile}")
endfunction()


function(conjure_header_check target)
    set(options "")
    set(oneValueArgs INCLUDE_ROOT)
    set(multiValueArgs "")
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "conjure_header_check(${target}): unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT TARGET ${target})
        message(FATAL_ERROR "conjure_header_check(${target}): no such target")
    endif()

    get_target_property(headers ${target} CONJURE_PUBLIC_HEADERS)
    if(NOT headers)
        message(VERBOSE "conjure_header_check(${target}): no public headers registered")
        return()
    endif()

    set(includeRoot "${PROJECT_SOURCE_DIR}/engine/include")
    if(ARG_INCLUDE_ROOT)
        set(includeRoot "${ARG_INCLUDE_ROOT}")
    endif()
    set(checkDir "${CMAKE_CURRENT_BINARY_DIR}/header_check/${target}")
    set(sources "")
    set(index 0)
    foreach(header IN LISTS headers)
        file(RELATIVE_PATH relative "${includeRoot}" "${header}")
        if(relative MATCHES "^\\.\\.")
            message(FATAL_ERROR "conjure_header_check(${target}): ${header} is not under ${includeRoot}")
        endif()
        get_filename_component(stem "${header}" NAME_WE)
        set(source "${checkDir}/${index}_${stem}.cpp")
        # Written through a staging file: file(WRITE) always touches its output and would make
        # every header-check object recompile after each configure, while configure_file(COPYONLY)
        # only replaces the stub when its content changed.
        set(staged "${checkDir}/${index}_${stem}.cpp.in")
        file(WRITE "${staged}"
            "// Generated by conjure_header_check: the header must compile on its own.\n"
            "#include \"${relative}\"\n"
        )
        configure_file("${staged}" "${source}" COPYONLY)
        list(APPEND sources "${source}")
        math(EXPR index "${index} + 1")
    endforeach()

    set(checkTarget "${target}_header_check")
    add_library(${checkTarget} OBJECT ${sources})
    target_link_libraries(${checkTarget}
        PRIVATE
            ${target}
            conjure::platform_defines
            conjure::warnings
            conjure::sanitizers
    )
    set_target_properties(${checkTarget} PROPERTIES FOLDER "Tests/HeaderChecks")

    if(NOT TARGET conjure_header_check)
        add_custom_target(conjure_header_check ALL)
        set_target_properties(conjure_header_check PROPERTIES FOLDER "Tests/HeaderChecks")
    endif()
    add_dependencies(conjure_header_check ${checkTarget})
endfunction()
