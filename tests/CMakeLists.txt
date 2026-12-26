# Unit, integration and benchmark tests. Every engine module has a matching directory here, and a listed
# directory without its CMakeLists.txt stops the configure; a directory builds its tests only when its module
# target exists (the directory's own CMakeLists.txt checks that), so disabling a subsystem also disables its
# tests. The root enters this directory for CONJURE_BUILD_TESTS or CONJURE_BUILD_BENCHMARKS: the support library
# serves both, the test modules, the style, documentation and tool entries and the build entries need the first,
# the benchmarks the second. third_party/ holds the configure probes of the third-party pins and cmake/ those of the
# root CMakeLists.txt (no engine module).

add_subdirectory(support)

if(CONJURE_BUILD_BENCHMARKS)
    set(benchmarksList "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/CMakeLists.txt")
    if(NOT EXISTS "${benchmarksList}")
        message(FATAL_ERROR "tests: CONJURE_BUILD_BENCHMARKS is ON but ${benchmarksList} does not exist")
    endif()
    add_subdirectory(benchmarks)
endif()

if(NOT CONJURE_BUILD_TESTS)
    return()
endif()

set(CONJURE_TEST_MODULES
    core
    ecs
    platform
    rhi
    assets
    text
    ui
    audio
    modules
    scene
    renderer
    physics
    scripting
    engine
    bindings
    editor
    runtime
)

foreach(module IN LISTS CONJURE_TEST_MODULES)
    set(testDir "${CMAKE_CURRENT_SOURCE_DIR}/${module}")
    if(NOT EXISTS "${testDir}/CMakeLists.txt")
        message(FATAL_ERROR
            "tests: CONJURE_TEST_MODULES lists '${module}' but ${testDir}/CMakeLists.txt does not exist")
    endif()
    add_subdirectory("${testDir}")
endforeach()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/integration/CMakeLists.txt")
    message(FATAL_ERROR "tests: ${CMAKE_CURRENT_SOURCE_DIR}/integration/CMakeLists.txt does not exist")
endif()
add_subdirectory(integration)

# The golden-image tests (label golden, 08_testing.md 6.2): conjure_golden_tests is built either way where the
# renderer is, and registers its cases only with CONJURE_TEST_GOLDEN_IMAGES (tests/golden/CMakeLists.txt).
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/golden/CMakeLists.txt")
    message(FATAL_ERROR "tests: ${CMAKE_CURRENT_SOURCE_DIR}/golden/CMakeLists.txt does not exist")
endif()
add_subdirectory(golden)

# The downloaded-asset tests (label downloaded, 08_testing.md 6.1, D12) after integration: they read the fixture
# plugin directory tests/integration places in the cache.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/downloaded/CMakeLists.txt")
    message(FATAL_ERROR "tests: ${CMAKE_CURRENT_SOURCE_DIR}/downloaded/CMakeLists.txt does not exist")
endif()
add_subdirectory(downloaded)

# The configure probes of the third-party pins (third_party/jxl_checks.cmake, jxl.cmake): no compiler, no download.
add_subdirectory(third_party)

# The configure probes of the engine's own root CMakeLists.txt (cmake/renderer_off_configure.cmake, code sweep F038):
# nested configures that never download, but need the compilers' environment at test time.
add_subdirectory(cmake)

# Style check (docs/design/08_testing.md 7.3 style-and-headers job): tools/check_style.py over every
# C++ file of the repository plus the test-mirrors-header rule, registered as the CTest entry
# "style.check" with label "style", and the checker's own self-test as "style.check_tool". Skipped with a
# notice when no Python interpreter is available. Both are also part of the widget kit's conformance suite
# (label kit_conformance, 04b 3.16.10): the checker holds the editor's sources to the kit-only include rule.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME style.check
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/check_style.py" --tests-mirror-headers
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(style.check PROPERTIES LABELS "style;kit_conformance" TIMEOUT 120)
    add_test(NAME style.check_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_check_style.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(style.check_tool PROPERTIES LABELS "style;kit_conformance" TIMEOUT 120)

    # Documentation checks (docs/design/16_documentation.md D9): links and anchors, wiki boundaries, alert syntax,
    # include paths and coverage of the wiki and handbook, the self-tests of the documentation tools (standard
    # library only, so they run before the documentation toolchain is installed), and the generated pages.
    # docs.check and docs.generated_up_to_date read every page and public header (about 10 and 35 seconds on a
    # workstation), so they get room for a slow hosted runner that runs other suites beside them.
    add_test(NAME docs.check
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/check_docs.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.check PROPERTIES LABELS "docs" TIMEOUT 300)
    add_test(NAME docs.check_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_check_docs.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.check_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.driver_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.driver_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.regeneration_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_regenerate_docs.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.regeneration_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.publication_policy_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs_policy.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.publication_policy_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.declaration_inventory_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs_cpp.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.declaration_inventory_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.engineering_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs_engineering.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.engineering_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.redirects_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs_redirects.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.redirects_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.components_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs_components.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.components_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.csharp_reference_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_docs_csharp.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.csharp_reference_tool PROPERTIES LABELS "docs" TIMEOUT 120)
    add_test(NAME docs.generated_up_to_date
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/regenerate_docs.py" --check
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(docs.generated_up_to_date PROPERTIES LABELS "docs;generated" TIMEOUT 300)

    # Self-tests of the build driver's preset resolution, the build-tree pruner (a fake build/ folder), the editor
    # packager's helpers (fake packages, no build), the self-hosted runners' job-started hook (fake events), CI's
    # decision to leave the builds out (small git repositories, fake answers of GitHub), the test-asset downloader
    # (fake transfers, never the network) and the native API generator's table parser.
    add_test(NAME build.driver_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_build.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(build.driver_tool PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME build.prune_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_prune_builds.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(build.prune_tool PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME build.package_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_package_editor.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(build.package_tool PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME ci.runner_hook
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_runner_hooks.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(ci.runner_hook PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME ci.changes
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_ci_changes.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(ci.changes PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME ci.configure
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_ci_configure.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(ci.configure PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME tools.ctest_check_skips
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/ctest_check_skips.py" --self-test
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(tools.ctest_check_skips PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME test_assets.downloader_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_download_test_assets.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(test_assets.downloader_tool PROPERTIES LABELS "tools" TIMEOUT 120)
    add_test(NAME native_api.generator_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_generate_native_api.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(native_api.generator_tool PROPERTIES LABELS "tools" TIMEOUT 120)

    # Generated files held equal to their generators, each with the generator's own self-test. The editor's
    # application icon (docs/handbook/brand.md): the .ico and the embedded PNGs must match what
    # tools/generate_brand_icons.py renders from the logo drawings. The editor-ai-control agent skill
    # (04_editor.md D15): the generated regions of its SKILL.md and its commands.md must match what
    # tools/generate_agent_skills.py writes from docs/generated/editor_protocol.json (which editor.editor.schema
    # holds equal to the live schema) and the editor's HELP_TEXT; in the hand-written text, a backticked command name
    # of a known group must name a real command or event, every command flag must appear backticked, and the flag
    # rows of the start table must be exactly the editor's command-line flags.
    add_test(NAME brand.icons_up_to_date
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/generate_brand_icons.py" --check
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(brand.icons_up_to_date PROPERTIES LABELS "generated" TIMEOUT 120)
    add_test(NAME brand.icons_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_generate_brand_icons.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(brand.icons_tool PROPERTIES LABELS "generated" TIMEOUT 120)
    add_test(NAME agents.skills_up_to_date
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/generate_agent_skills.py" --check
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(agents.skills_up_to_date PROPERTIES LABELS "generated" TIMEOUT 120)
    add_test(NAME agents.skills_tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_generate_agent_skills.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(agents.skills_tool PROPERTIES LABELS "tools" TIMEOUT 120)
else()
    message(STATUS "tests: Python 3 not found, the style, docs and tool self-test entries are not registered")
endif()

# The licence notices export step 5 ships (06_engine_loop.md D15): the notices.* entries probe what a configure
# writes and refuses and how the file is placed next to an executable, notices.up_to_date holds the tracked
# THIRD_PARTY_NOTICES.md to the licence files this tree fetched, and notices.tool is the self-test of the tool that
# writes it (cmake/ConjureNotices.cmake). They belong to every tree with tests, whichever modules it builds; the
# two Python entries are left out without an interpreter.
conjure_add_third_party_notices_tests()

# The ABI identity script (cmake/ConjureSharedLibrary.cmake, script mode) over a header list naming a path with a
# non-ASCII character, as a checkout under a user directory with an accented name produces: the entry fails when
# the list is read back truncated at that character. The probe directory is "Jos" followed by U+00E9, spelled as
# its UTF-8 bytes 0xC3 0xA9 so this file stays ASCII.
set(abiProbeRoot "${CMAKE_CURRENT_BINARY_DIR}/abi_identity_probe")
string(ASCII 195 169 abiProbeAccent)
set(abiProbeHeader "${abiProbeRoot}/include/Jos${abiProbeAccent}/probe.h")
file(WRITE "${abiProbeHeader}" "#pragma once\n")
file(WRITE "${abiProbeRoot}/headers.txt" "${abiProbeHeader}\n")
add_test(NAME build.abi_identity_non_ascii_path
    COMMAND "${CMAKE_COMMAND}"
        "-DCONJURE_ABI_IDENTITY_OUTPUT=${abiProbeRoot}/abi_identity.h"
        "-DCONJURE_ABI_IDENTITY_HEADER_LIST=${abiProbeRoot}/headers.txt"
        "-DCONJURE_ABI_IDENTITY_INCLUDE_ROOT=${abiProbeRoot}/include"
        -DCONJURE_ABI_IDENTITY_COMPILER_MAJOR=0
        -DCONJURE_ABI_IDENTITY_DYNAMIC_CRT=1
        -DCONJURE_ABI_IDENTITY_ASAN=0
        -DCONJURE_ABI_IDENTITY_UBSAN=0
        -DCONJURE_ABI_IDENTITY_TSAN=0
        -P "${PROJECT_SOURCE_DIR}/cmake/ConjureSharedLibrary.cmake"
)
set_tests_properties(build.abi_identity_non_ascii_path PROPERTIES LABELS "build" TIMEOUT 60)

# The <ProjectReference> parser of cmake/ConjureManaged.cmake (conjure_managed_project_references), which feeds the
# managed stamp dependencies and the source-tree check, through that check in script mode: App.csproj references
# ..\Lib\Lib.csproj (relative, with backslashes) and Lib/ holds an obj/, so the check must name Lib/obj. The entry
# fails when the parser returns the reference unresolved or resolves it against anything but the project's directory,
# and, where a backslash is not a path separator (Linux, macOS), when it loses the backslash conversion. CMake wraps
# the error text at spaces (a build tree under "Git Repos" splits the path), so the pattern lets the path start on a
# later line.
set(managedProbeRoot "${CMAKE_CURRENT_BINARY_DIR}/managed_reference_probe")
file(WRITE "${managedProbeRoot}/App/App.csproj"
    "<Project><ItemGroup><ProjectReference Include=\"..\\Lib\\Lib.csproj\" /></ItemGroup></Project>\n"
)
file(WRITE "${managedProbeRoot}/Lib/Lib.csproj" "")
file(MAKE_DIRECTORY "${managedProbeRoot}/Lib/obj")
add_test(NAME build.managed_project_references
    COMMAND "${CMAKE_COMMAND}"
        "-DCONJURE_MANAGED_CHECK_PROJECT=${managedProbeRoot}/App/App.csproj"
        -DCONJURE_MANAGED_CHECK_CLEAN=ON
        -P "${PROJECT_SOURCE_DIR}/cmake/ConjureManaged.cmake"
)
set_tests_properties(build.managed_project_references PROPERTIES
    LABELS "build"
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "managed build outputs in the source tree:.*/managed_reference_probe/Lib/obj"
)

# Mirror Conjure.Bootstrap -> Conjure.Managed -> Conjure.Ui with stray outputs only at the second hop.
# Start a level deeper so the second reference must be resolved relative to App.
file(WRITE "${managedProbeRoot}/Sdk/Bootstrap/Bootstrap.csproj"
    "<Project><ItemGroup><ProjectReference Include=\"../../App/App.csproj\" /></ItemGroup></Project>\n"
)
add_test(NAME build.managed_transitive_project_references
    COMMAND "${CMAKE_COMMAND}"
        "-DCONJURE_MANAGED_CHECK_PROJECT=${managedProbeRoot}/Sdk/Bootstrap/Bootstrap.csproj"
        -DCONJURE_MANAGED_CHECK_CLEAN=ON
        -P "${PROJECT_SOURCE_DIR}/cmake/ConjureManaged.cmake"
)
set_tests_properties(build.managed_transitive_project_references PROPERTIES
    LABELS "build"
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "managed build outputs in the source tree:.*/managed_reference_probe/Lib/obj"
)

# The managed/ rule of the editor package (cmake/ConjurePackagingChecks.cmake, ticket #101): a tree whose binaries ship
# stops its configure when the package would have no managed SDK, any other tree only says so. The rule is string
# handling, so its probe runs in script mode on every platform.
add_test(NAME build.package_managed_rule
    COMMAND "${CMAKE_COMMAND}" -P "${PROJECT_SOURCE_DIR}/cmake/ConjurePackagingChecksProbe.cmake"
)
set_tests_properties(build.package_managed_rule PROPERTIES
    LABELS "build" TIMEOUT 60 PASS_REGULAR_EXPRESSION "packaging checks probe: passed"
)

# Configure probes: a throwaway project (LANGUAGES NONE, so no compiler is involved), configured afresh on every run,
# that includes one list file of the build with a probe directory as its source directory. The missing-directory
# entries pass only when the configure stops with the FATAL_ERROR naming the list or option and the missing path: the
# "missing" probe has no module, area, test or benchmarks list file, only the support/ that tests/CMakeLists.txt adds
# first and the foundation/build_info.h.in that engine/src/core/CMakeLists.txt configures before its loop (without
# them those two list files stop earlier on an unrelated error); the "complete" probe has every test module but no
# integration/. Their patterns span lines and avoid spaces because CMake wraps the error text at spaces. The
# link-flags entry includes cmake/ConjureConfigs.cmake and passes only when conjure_derive_config_flags() leaves
# /INCREMENTAL:NO in the Development linker flags whether it derives them (EXE), finds the old /INCREMENTAL in the
# cache (SHARED) or finds them right already (MODULE). The two MSVC-flag entries include it as well: the rules entry
# hands conjure_msvc_flag_problems() the flags of CMake's MSVC defaults, of flags chosen on purpose and of a tree
# whose first configure ran without the MSVC environment, for cl, clang-cl and the GNU front end, and hands
# conjure_msvc_repair_command() every generator and build type the preset choice tells apart, and passes only when
# every problem list and repair command is the one expected; the refusal entry configures with the cache such a tree
# has (a C++ compiler with the MSVC front end and empty flags) and passes only when conjure_derive_config_flags()
# stops with the problem and a repair command that re-passes the CONJURE_* option given. Its pattern leaves the
# preset open, since the probe runs with this tree's generator (windows-vs under Visual Studio), and may hold spaces:
# CMake does not wrap the indented lines of a message. No compiler is involved: the front end is a variable the
# probes set. The four forbid_dependency entries include cmake/ConjureDependencyRules.cmake
# (docs/design/19_ui_system.md 3.1): a library forbidden a second one that it reaches only through a third, by an
# ALIAS defined after the rule, stops the configure with the path whether the link is $<LINK_ONLY:...>, a
# $<BUILD_INTERFACE:...> inside conjure_shared's $<LINK_LIBRARY:WHOLE_ARCHIVE,...> or a configuration condition; the
# same graph with a harmless WHOLE_ARCHIVE link and a never-true $<0:...> link instead, and a forbidden name that is no
# target, configures. The three dependency_rule entries hold conjure_require_dependency_rule to its job: a library with
# no rule, or with a misspelt name in it, stops the configure; one whose two calls together forbid the names, in
# another order, configures.
set(configureProbeRoot "${CMAKE_CURRENT_BINARY_DIR}/configure_probe")
set(configureProbeIncluder [=[
cmake_minimum_required(VERSION 3.28)
project(conjure_configure_probe NONE)
include("${CONJURE_PROBE_LIST}")
]=])
file(WRITE "${configureProbeRoot}/missing/CMakeLists.txt" "${configureProbeIncluder}")
file(WRITE "${configureProbeRoot}/missing/foundation/build_info.h.in" "")
file(WRITE "${configureProbeRoot}/missing/support/CMakeLists.txt" "")
file(WRITE "${configureProbeRoot}/complete/CMakeLists.txt" "${configureProbeIncluder}")
foreach(stubDirectory IN LISTS CONJURE_TEST_MODULES ITEMS support)
    file(WRITE "${configureProbeRoot}/complete/${stubDirectory}/CMakeLists.txt" "")
endforeach()
file(WRITE "${configureProbeRoot}/link_flags/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
include("${CONJURE_PROBE_LIST}")
project(conjure_configure_probe NONE)
conjure_derive_config_flags()
foreach(kind IN ITEMS EXE SHARED MODULE)
    if(NOT CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT STREQUAL "/debug /INCREMENTAL:NO")
        message(FATAL_ERROR "${kind} Development linker flags: '${CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT}'")
    endif()
endforeach()
message(STATUS "probe: Development links with /INCREMENTAL:NO")
]=])
file(WRITE "${configureProbeRoot}/msvc_flag_rules/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
include("${CONJURE_PROBE_LIST}")
project(conjure_configure_probe NONE)
set(healthyCxx "CMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc" "CMAKE_CXX_FLAGS_DEBUG=/Ob0 /Od /RTC1"
    "CMAKE_CXX_FLAGS_RELWITHDEBINFO=/O2 /Ob1 /DNDEBUG" "CMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG")
set(healthyC "CMAKE_C_FLAGS=/DWIN32 /D_WINDOWS" "CMAKE_C_FLAGS_DEBUG=/Ob0 /Od /RTC1"
    "CMAKE_C_FLAGS_RELWITHDEBINFO=/O2 /Ob1 /DNDEBUG" "CMAKE_C_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG")
set_property(GLOBAL PROPERTY PROBE_FAILURES "")
# Sets the C++ front end to <cxxFrontend> and the C one to <cFrontend> (empty: C is not enabled), then every
# NAME=VALUE in ARGN, and compares the problems for <configurations>, joined with '|', with <expected>.
function(probe_case label cxxFrontend cFrontend configurations expected)
    set(CMAKE_CXX_COMPILER_FRONTEND_VARIANT "${cxxFrontend}")
    set(CMAKE_C_COMPILER_FRONTEND_VARIANT "${cFrontend}")
    foreach(assignment IN LISTS ARGN)
        string(REGEX MATCH "^([^=]+)=(.*)$" unused "${assignment}")
        set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    endforeach()
    conjure_msvc_flag_problems(problems "${configurations}")
    list(JOIN problems "|" actual)
    if(NOT actual STREQUAL expected)
        set_property(GLOBAL APPEND PROPERTY PROBE_FAILURES "${label}: '${actual}', expected '${expected}'")
    endif()
endfunction()
probe_case("cl defaults, Debug" MSVC MSVC "Debug" "" ${healthyCxx} ${healthyC})
probe_case("cl defaults, Development" MSVC MSVC "Development" "" ${healthyCxx} ${healthyC})
probe_case("cl defaults, Distribution" MSVC MSVC "Distribution" "" ${healthyCxx} ${healthyC})
probe_case("cl defaults, multi-config" MSVC MSVC "Debug;Development;Distribution" "" ${healthyCxx} ${healthyC})
probe_case("Development flags already derived" MSVC "" "Development" "" ${healthyCxx}
    "CMAKE_CXX_FLAGS_RELWITHDEBINFO=" "CMAKE_CXX_FLAGS_DEVELOPMENT=/O2 /Ob1 /DNDEBUG")
probe_case("own flags keeping /O2" MSVC "" "Debug;Development" "" ${healthyCxx}
    "CMAKE_CXX_FLAGS=/W4 /EHsc" "CMAKE_CXX_FLAGS_DEVELOPMENT=/O2 /Zi")
probe_case("own flags spelt -Ox" MSVC "" "Distribution" "" ${healthyCxx} "CMAKE_CXX_FLAGS_DISTRIBUTION=-Ox")
probe_case("own empty CMAKE_CXX_FLAGS, Debug" MSVC "" "Debug" "" ${healthyCxx} "CMAKE_CXX_FLAGS=")
probe_case("own Development flags without /O" MSVC "" "Development"
    "CXX Development: '/DWIN32 /D_WINDOWS /EHsc /Od /Ob1 /Zi' has no /O1, /O2 or /Ox" ${healthyCxx}
    "CMAKE_CXX_FLAGS_DEVELOPMENT=/Od /Ob1 /Zi")
probe_case("poisoned cl, Debug" MSVC MSVC "Debug" "C Debug: no flags at all|CXX Debug: no flags at all")
probe_case("poisoned cl, Development" MSVC MSVC "Development"
    "C Development: no flags at all|CXX Development: no flags at all"
    "CMAKE_CXX_FLAGS_DEVELOPMENT=" "CMAKE_C_FLAGS_DEVELOPMENT=")
probe_case("poisoned MSVC front end (clang-cl alike), multi-config" MSVC "" "Debug;Development"
    "CXX Debug: no flags at all|CXX Development: no flags at all")
probe_case("poisoned C beside healthy C++" MSVC MSVC "Development" "C Development: no flags at all" ${healthyCxx})
probe_case("GNU front end with empty flags" GNU GNU "Debug;Development;Distribution" "")
set(CONJURE_PROBE_SPACED "a b" CACHE STRING "")
set(CONJURE_PROBE_PLAIN OFF CACHE BOOL "")
set(CONJURE_PROBE_HIDDEN "x" CACHE INTERNAL "")
# Checks that the repair command for <generator>, <buildType> and CONJURE_ENABLE_ASAN=<asan> names <preset>, carries
# <generatorOption> right after --fresh and then the first -D option (quoted when its value holds a space, as the
# probe's own CONJURE_PROBE_LIST may), re-passes the CONJURE_* cache entries and leaves the INTERNAL one out.
function(probe_repair label generator buildType asan preset generatorOption)
    set(CONJURE_ENABLE_ASAN "${asan}")
    conjure_msvc_repair_command(command "${generator}" "${buildType}")
    string(CONCAT expectedStart "python tools/build.py --preset ${preset} --build-dir \"${CMAKE_BINARY_DIR}\" "
        "--configure-only -- --fresh${generatorOption} ")
    string(FIND "${command}" "${expectedStart}" startAt)
    string(LENGTH "${expectedStart}" startLength)
    string(SUBSTRING "${command}" ${startLength} 3 firstOption)
    if(NOT firstOption MATCHES "^\"?-D")
        set(startAt -1)
    endif()
    string(FIND "${command}" " \"-DCONJURE_PROBE_SPACED=a b\"" spacedAt)
    string(FIND "${command}" " -DCONJURE_PROBE_PLAIN=OFF" plainAt)
    string(FIND "${command}" "CONJURE_PROBE_HIDDEN" hiddenAt)
    if(NOT startAt EQUAL 0 OR spacedAt EQUAL -1 OR plainAt EQUAL -1 OR NOT hiddenAt EQUAL -1)
        set_property(GLOBAL APPEND PROPERTY PROBE_FAILURES "${label}: '${command}', expected '${expectedStart}...'")
    endif()
endfunction()
probe_repair("Ninja Debug" "Ninja" "Debug" "" windows-msvc-debug "")
probe_repair("Ninja Development" "Ninja" "Development" "" windows-msvc-dev "")
probe_repair("Ninja Distribution" "Ninja" "Distribution" "" windows-msvc-dist "")
probe_repair("Ninja Debug with ASan" "Ninja" "Debug" ON windows-msvc-asan "")
probe_repair("Ninja Multi-Config" "Ninja Multi-Config" "" "" windows-msvc-debug " -G \"Ninja Multi-Config\"")
probe_repair("NMake Distribution" "NMake Makefiles" "Distribution" "" windows-msvc-dist " -G \"NMake Makefiles\"")
probe_repair("Visual Studio of the preset" "Visual Studio 18 2026" "" "" windows-vs "")
probe_repair("older Visual Studio" "Visual Studio 17 2022" "Debug" "" windows-vs " -G \"Visual Studio 17 2022\"")
get_property(failures GLOBAL PROPERTY PROBE_FAILURES)
if(failures)
    list(JOIN failures "\n" failureLines)
    message(FATAL_ERROR "MSVC flag rules:\n${failureLines}")
endif()
message(STATUS "probe: the MSVC flag rules hold")
]=])
file(WRITE "${configureProbeRoot}/forbid_dependency/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(conjure_configure_probe NONE)
include("${CONJURE_PROBE_LIST}")
add_library(probe_ui INTERFACE)
add_library(probe_middle INTERFACE)
target_link_libraries(probe_ui INTERFACE probe_middle)
conjure_forbid_dependency(probe_ui probe_forbidden probe_not_a_target)
add_library(probe_forbidden INTERFACE)
add_library(probe::forbidden ALIAS probe_forbidden)
add_library(probe_other INTERFACE)
if(CONJURE_PROBE_LINK_FORBIDDEN STREQUAL "LINK_ONLY")
    target_link_libraries(probe_middle INTERFACE "$<LINK_ONLY:probe::forbidden>")
elseif(CONJURE_PROBE_LINK_FORBIDDEN STREQUAL "WHOLE_ARCHIVE")
    target_link_libraries(probe_middle INTERFACE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,probe_other,$<BUILD_INTERFACE:probe::forbidden>>")
elseif(CONJURE_PROBE_LINK_FORBIDDEN STREQUAL "CONDITION")
    target_link_libraries(probe_middle INTERFACE "$<$<CONFIG:Release>:probe::forbidden>")
else()
    target_link_libraries(probe_middle INTERFACE "$<LINK_LIBRARY:WHOLE_ARCHIVE,probe_other>" "$<0:probe::forbidden>")
endif()
message(STATUS "probe: the dependency rules were read")
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL message STATUS "probe: probe_ui keeps to its rules")
]=])
file(WRITE "${configureProbeRoot}/dependency_rule/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(conjure_configure_probe NONE)
include("${CONJURE_PROBE_LIST}")
add_library(probe_ui INTERFACE)
add_library(probe_forbidden INTERFACE)
add_library(probe_other INTERFACE)
if(CONJURE_PROBE_RULE STREQUAL "MISSPELT")
    conjure_forbid_dependency(probe_ui probe_forbiden probe_other)
elseif(CONJURE_PROBE_RULE STREQUAL "MATCHES")
    conjure_forbid_dependency(probe_ui probe_other)
    conjure_forbid_dependency(probe_ui probe_forbidden)
endif()
conjure_require_dependency_rule(probe_ui probe_forbidden probe_other)
message(STATUS "probe: probe_ui has the rule it must have")
]=])
file(WRITE "${configureProbeRoot}/msvc_flags_refused/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
include("${CONJURE_PROBE_LIST}")
project(conjure_configure_probe NONE)
conjure_derive_config_flags()
message(STATUS "probe: the tree was not refused")
]=])

function(conjure_add_configure_probe name probe listFile pattern)
    add_test(NAME build.${name}
        COMMAND "${CMAKE_COMMAND}" --fresh -S "${configureProbeRoot}/${probe}" -B "${configureProbeRoot}/build/${name}"
            -G "${CMAKE_GENERATOR}" "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCONJURE_PROBE_LIST=${listFile}" ${ARGN}
    )
    set_tests_properties(build.${name} PROPERTIES LABELS "build" TIMEOUT 60 PASS_REGULAR_EXPRESSION "${pattern}")
endfunction()

conjure_add_configure_probe(missing_engine_module_fails_configure missing
    "${PROJECT_SOURCE_DIR}/engine/CMakeLists.txt"
    "CONJURE_ENGINE_MODULES.*'core'.*/src/core/CMakeLists.txt"
)
conjure_add_configure_probe(missing_core_area_fails_configure missing
    "${PROJECT_SOURCE_DIR}/engine/src/core/CMakeLists.txt"
    "CONJURE_CORE_AREAS.*'foundation'.*/foundation/CMakeLists.txt"
)
conjure_add_configure_probe(missing_test_module_fails_configure missing
    "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    "CONJURE_TEST_MODULES.*'core'.*/core/CMakeLists.txt"
    -DCONJURE_BUILD_TESTS=ON
)
conjure_add_configure_probe(missing_benchmarks_fail_configure missing
    "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    "CONJURE_BUILD_BENCHMARKS.*/benchmarks/CMakeLists.txt"
    -DCONJURE_BUILD_BENCHMARKS=ON
)
conjure_add_configure_probe(missing_integration_fails_configure complete
    "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    "tests:.*/integration/CMakeLists.txt"
    -DCONJURE_BUILD_TESTS=ON
)
conjure_add_configure_probe(missing_core_test_area_fails_configure missing
    "${CMAKE_CURRENT_SOURCE_DIR}/core/CMakeLists.txt"
    "CONJURE_CORE_TEST_AREAS.*'foundation'.*/foundation/CMakeLists.txt"
)
conjure_add_configure_probe(development_links_without_incremental link_flags
    "${PROJECT_SOURCE_DIR}/cmake/ConjureConfigs.cmake"
    "probe: Development links with /INCREMENTAL:NO"
    "-DCMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO=/debug /INCREMENTAL"
    "-DCMAKE_SHARED_LINKER_FLAGS_DEVELOPMENT=/debug /INCREMENTAL"
    "-DCMAKE_MODULE_LINKER_FLAGS_DEVELOPMENT=/debug /INCREMENTAL:NO"
)
set(forbidDependencyPattern
    "probe_ui.*must.*not.*depend.*on.*probe_forbidden.*probe_ui.*->.*probe_middle.*->.*probe_forbidden")
conjure_add_configure_probe(forbid_dependency_fails_configure forbid_dependency
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "${forbidDependencyPattern}"
    -DCONJURE_PROBE_LINK_FORBIDDEN=LINK_ONLY
)
conjure_add_configure_probe(forbid_dependency_whole_archive_fails_configure forbid_dependency
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "${forbidDependencyPattern}"
    -DCONJURE_PROBE_LINK_FORBIDDEN=WHOLE_ARCHIVE
)
conjure_add_configure_probe(forbid_dependency_condition_fails_configure forbid_dependency
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "${forbidDependencyPattern}"
    -DCONJURE_PROBE_LINK_FORBIDDEN=CONDITION
)
conjure_add_configure_probe(forbid_dependency_passes forbid_dependency
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "probe: probe_ui keeps to its rules"
    -DCONJURE_PROBE_LINK_FORBIDDEN=OFF
)
conjure_add_configure_probe(dependency_rule_missing_fails_configure dependency_rule
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "probe_ui.*must.*forbid.*probe_forbidden,.*probe_other,.*but.*its.*rule.*forbids.*nothing"
    -DCONJURE_PROBE_RULE=NONE
)
conjure_add_configure_probe(dependency_rule_misspelt_fails_configure dependency_rule
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "probe_ui.*must.*forbid.*probe_forbidden,.*probe_other,.*but.*its.*rule.*forbids.*probe_forbiden,.*probe_other"
    -DCONJURE_PROBE_RULE=MISSPELT
)
conjure_add_configure_probe(dependency_rule_matches dependency_rule
    "${PROJECT_SOURCE_DIR}/cmake/ConjureDependencyRules.cmake"
    "probe: probe_ui has the rule it must have"
    -DCONJURE_PROBE_RULE=MATCHES
)
conjure_add_configure_probe(msvc_flag_rules msvc_flag_rules
    "${PROJECT_SOURCE_DIR}/cmake/ConjureConfigs.cmake"
    "probe: the MSVC flag rules hold"
)
string(CONCAT msvcRefusalPattern
    "CXX Development: no flags at all.*"
    "python tools/build.py --preset [a-z-]+ --build-dir .* --configure-only -- --fresh.* "
    "-DCONJURE_WITH_PHYSICS=OFF"
)
conjure_add_configure_probe(msvc_flags_without_environment_fail_configure msvc_flags_refused
    "${PROJECT_SOURCE_DIR}/cmake/ConjureConfigs.cmake"
    "${msvcRefusalPattern}"
    -DCMAKE_CXX_COMPILER_FRONTEND_VARIANT=MSVC
    -DCMAKE_BUILD_TYPE=Development
    "-DCMAKE_CXX_FLAGS="
    "-DCMAKE_CXX_FLAGS_RELWITHDEBINFO="
    -DCONJURE_WITH_PHYSICS=OFF
)
