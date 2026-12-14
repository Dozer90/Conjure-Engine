cmake_minimum_required(VERSION 3.28)

# Configuration types must be declared before project() so that the custom
# Development and Distribution configurations exist for every target,
# including fetched third-party ones.
include(cmake/ConjureConfigs.cmake)

project(Conjure
    VERSION 0.1.0
    DESCRIPTION "Conjure - a data-oriented 2D/3D game engine"
    LANGUAGES C CXX
)

conjure_derive_config_flags()

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not allowed. Use a build directory (see CMakePresets.json).")
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

#------------------------------------------------------------------------------
# Options
#------------------------------------------------------------------------------
option(CONJURE_WITH_RENDERER  "Build the renderer and RHI modules"            ON)
option(CONJURE_WITH_PHYSICS   "Build the physics module (Jolt)"               ON)
option(CONJURE_WITH_AUDIO     "Build the audio module (miniaudio)"            ON)
option(CONJURE_WITH_SCRIPTING "Build the C# scripting host (.NET)"            ON)
option(CONJURE_BUILD_EDITOR   "Build the editor executable"                   ON)
option(CONJURE_BUILD_RUNTIME  "Build the runtime executable"                  ON)
option(CONJURE_BUILD_TESTS    "Build unit and integration tests"              ON)
option(CONJURE_BUILD_BENCHMARKS "Build benchmark executables"                 ON)
option(CONJURE_BUILD_SAMPLES  "Build sample projects"                         ON)
option(CONJURE_BUILD_MANAGED  "Build the C# managed assemblies with dotnet"   ON)
option(CONJURE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors"         ON)
option(CONJURE_ENABLE_ASAN    "Enable AddressSanitizer (GCC/Clang/MSVC)"      OFF)
option(CONJURE_ENABLE_UBSAN   "Enable UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
option(CONJURE_PLATFORM_GLFW  "Build the GLFW window backend (OFF = null-only platform library)" ON)
option(CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC
    "Build Jolt with CROSS_PLATFORM_DETERMINISTIC (bit-identical physics across platforms; slower)" OFF)
# Build speed (#221), both OFF by default so the default build still proves that every source file includes what it
# uses. CONJURE_PRECOMPILED_HEADERS precompiles the standard headers for the engine libraries (conjure_add_module,
# conjure_add_core_area in cmake/ConjureModule.cmake) and the standard headers plus doctest for the test programs
# (conjure_add_test_executable in cmake/ConjureTesting.cmake); the header self-check never gets one.
# CONJURE_UNITY_BUILD applies to the engine libraries only; the nightly workflow builds with it ON on Windows so their
# sources stay free of unity-build name collisions. Only the Windows source lists are checked: Linux and macOS build
# other sources (posix files, the Vulkan backend), so their unity batches differ and the configure warns there.
option(CONJURE_PRECOMPILED_HEADERS
    "Precompile the standard headers most sources include (tools/header_audit.py --pch-candidates) and doctest" OFF)
option(CONJURE_UNITY_BUILD    "Compile the engine libraries as unity (jumbo) translation units" OFF)
# The downloadable editor (ticket #101, cmake/ConjurePackaging.cmake; tools/package_editor.py sets both). A tree whose
# binaries ship removes the checkout from what they embed in every configuration, as Distribution always does (code
# sweep F613, cmake/ConjureDistributionPaths.cmake): __FILE__ and std::source_location lose the source and build
# directories, an MSVC binary names its .pdb without a folder, shaders carry no debug information, and the editor does
# not name the engine source's Conjure.Bootstrap project. Log records and failures there are then not clickable.
option(CONJURE_TRIM_BUILD_PATHS
    "Remove the source and build directories from the binaries and shaders of every configuration (a shipped tree)" OFF)
set(CONJURE_VERSION_LABEL "" CACHE STRING
    "The pre-release label of a released build's version, as in 0.1.0-<label> (empty: the bare project version). \
The release workflow passes the label of its tag, preview.1 for v0.1.0-preview.1")
if(NOT CONJURE_VERSION_LABEL MATCHES "^[0-9A-Za-z.]*$")
    message(FATAL_ERROR "CONJURE_VERSION_LABEL '${CONJURE_VERSION_LABEL}' may hold only letters, digits and dots "
                        "(preview.1, rc.2)")
endif()
# The version a person reads (the editor's About box and start screen, the protocol's engineVersion): build_info.h.
set(CONJURE_RELEASE_VERSION "${PROJECT_VERSION}")
if(CONJURE_VERSION_LABEL)
    string(APPEND CONJURE_RELEASE_VERSION "-${CONJURE_VERSION_LABEL}")
endif()
if(CONJURE_UNITY_BUILD AND NOT WIN32)
    message(WARNING "CONJURE_UNITY_BUILD is ON: only the Windows unity batches are checked for name collisions "
        "(the nightly unity-build-windows leg), so a library may fail to compile here with redefinition errors")
endif()

if(WIN32)
    option(CONJURE_RHI_D3D12  "Enable the D3D12 RHI backend"   ON)
    option(CONJURE_RHI_VULKAN "Enable the Vulkan RHI backend"  OFF)
else()
    set(CONJURE_RHI_D3D12 OFF CACHE INTERNAL "D3D12 is Windows only")
    option(CONJURE_RHI_VULKAN "Enable the Vulkan RHI backend"  ON)
endif()

# The editor renders through Dear ImGui's GLFW backend, so it needs the GLFW window backend.
if(CONJURE_BUILD_EDITOR AND NOT CONJURE_PLATFORM_GLFW)
    message(FATAL_ERROR "CONJURE_BUILD_EDITOR requires CONJURE_PLATFORM_GLFW")
endif()

if(CONJURE_WITH_RENDERER AND NOT CONJURE_RHI_D3D12 AND NOT CONJURE_RHI_VULKAN)
    message(FATAL_ERROR "CONJURE_WITH_RENDERER requires at least one of CONJURE_RHI_D3D12 / CONJURE_RHI_VULKAN")
endif()

# The editor is never part of a Distribution build (docs/design/04_editor.md 8). A single-config Distribution
# tree forces the option off. A multi-config tree builds every configuration from one set of targets, so
# cmake/ConjureConfigs.cmake offers the Distribution configuration there only when CONJURE_BUILD_EDITOR is OFF:
# no configuration of any tree links editor code or ImGui into conjure_shared.
if(NOT CONJURE_IS_MULTI_CONFIG AND CMAKE_BUILD_TYPE STREQUAL "Distribution" AND CONJURE_BUILD_EDITOR)
    message(STATUS "Distribution build: editor disabled")
    set(CONJURE_BUILD_EDITOR OFF)
endif()
if(CONJURE_IS_MULTI_CONFIG AND CONJURE_BUILD_EDITOR)
    message(STATUS "Multi-config generator with the editor: configurations are ${CMAKE_CONFIGURATION_TYPES} "
        "(Distribution needs -DCONJURE_BUILD_EDITOR=OFF or a single-config *-dist preset)")
endif()

# The engine, the runtime and the editor need the renderer: without CONJURE_WITH_RENDERER the rhi module is skipped, and
# conjure_engine, the runtime, the editor and the bindings go with it, so a configure that asks for an executable would
# build none and say so only in a STATUS line (code sweep F038). It stops here, before any dependency is fetched. A
# renderer-off tree builds the modules that do not need it (core, assets, text and the others) and runs their tests;
# the nightly workflow's renderer-off-linux job is that tree.
if(NOT CONJURE_WITH_RENDERER AND (CONJURE_BUILD_RUNTIME OR CONJURE_BUILD_EDITOR))
    set(conjureRendererOffOptions "")
    if(CONJURE_BUILD_RUNTIME)
        string(APPEND conjureRendererOffOptions " -DCONJURE_BUILD_RUNTIME=OFF")
    endif()
    if(CONJURE_BUILD_EDITOR)
        string(APPEND conjureRendererOffOptions " -DCONJURE_BUILD_EDITOR=OFF")
    endif()
    message(FATAL_ERROR
        "CONJURE_WITH_RENDERER is OFF, which removes the engine library the runtime and the editor are built from, so "
        "no executable would be built. Configure with${conjureRendererOffOptions} as well, or turn the renderer on."
    )
endif()

# Scripting needs the .NET host pack (nethost.h and libnethost, cmake/FindNetHost.cmake). A machine without
# the SDK configures with scripting and the managed build off instead of failing every preset; the configure
# summary shows the result, and -DCONJURE_WITH_SCRIPTING=OFF makes the choice explicit and silent.
if(CONJURE_WITH_SCRIPTING)
    find_package(NetHost QUIET)
    if(NOT NetHost_FOUND)
        message(WARNING "CONJURE_WITH_SCRIPTING is ON but no .NET ${CONJURE_DOTNET_MIN_MAJOR}+ host pack was found "
            "(install the .NET SDK or set DOTNET_ROOT): scripting and the managed build are disabled for this tree")
        set(CONJURE_WITH_SCRIPTING OFF)
        set(CONJURE_BUILD_MANAGED OFF)
    endif()
endif()

#------------------------------------------------------------------------------
# Global compiler settings
#------------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Conjure declares no C++20 modules, so no source is scanned for them: with C++20 and Ninja CMake would otherwise add
# a scan step to every C++ source (about 13% of a clean build, #221) and leave every scanned source out of a unity
# build. Set before any target so every target, third-party ones included, takes it as its CXX_SCAN_FOR_MODULES
# default. A future module target turns the scan back on for itself (set_target_properties(<target> PROPERTIES
# CXX_SCAN_FOR_MODULES ON)).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# All build products in predictable places so the editor, runtime, shaders and
# managed assemblies can find each other without installation.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")

if(MSVC)
    # Multi-processor compilation, UTF-8 sources, correct __cplusplus, strict preprocessor.
    add_compile_options(/MP /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc /bigobj)
endif()

include(ConjureWarnings)
include(ConjureModule)
include(ConjureSharedLibrary)
include(ConjureTesting)
include(ConjureSanitizers)

#------------------------------------------------------------------------------
# Third-party dependencies (declared once, pinned)
#------------------------------------------------------------------------------
add_subdirectory(third_party)

#------------------------------------------------------------------------------
# Engine, tools and executables
#------------------------------------------------------------------------------
add_subdirectory(engine)

# The umbrella shared library conjure_shared and the ABI identity header are created once every
# engine module has been declared (docs/design/07_modules.md 5, R17): executables, game modules and
# the LINK_ENGINE_SHARED test modules link conjure::shared and nothing else from the engine.
conjure_finalise_engine()

# cmake/ConjureManaged.cmake is included here rather than in managed/ alone: the dotnet program and the helper's own
# paths it sets are variables of the including directory, and the samples, a sibling of managed/, declare managed
# projects with conjure_add_managed_project too.
if(CONJURE_BUILD_MANAGED AND CONJURE_WITH_SCRIPTING)
    include(ConjureManaged)
    add_subdirectory(managed)
endif()

if(CONJURE_BUILD_EDITOR)
    add_subdirectory(editor)
endif()

if(CONJURE_BUILD_RUNTIME)
    add_subdirectory(runtime)
endif()

# Before tests/: the samples declare targets the tests look for with if(TARGET ...) (the game assembly of feature_test,
# conjure_managed_feature_test_scripts), and a target declared later is invisible to that check. The samples need the
# managed SDK, which managed/ above has declared.
if(CONJURE_BUILD_SAMPLES)
    add_subdirectory(samples)
endif()

# The benchmarks live in the test tree (they share the support library and doctest), so the directory is
# entered for either option; tests/CMakeLists.txt gates the test modules on CONJURE_BUILD_TESTS.
if(CONJURE_BUILD_TESTS OR CONJURE_BUILD_BENCHMARKS)
    enable_testing()
    add_subdirectory(tests)
endif()

# The install rules and packages of the downloadable editor (ticket #101), once every target exists.
include(ConjurePackaging)

conjure_print_configuration_summary()
