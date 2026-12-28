# conjure_test_support_engine: the engine-level test support library (docs/design/08_testing.md D2, 2.3,
# 4.4-4.6). Depends on conjure::engine (and on the optional renderer, physics, audio and scripting
# libraries when they are compiled); never installed or shipped. Test modules link it through
# conjure_add_test_module(... ENGINE) (cmake/ConjureTesting.cmake).
#
# Public headers live under include/conjure/testing/ next to the core library's. The self-tests are in
# tests/support/tests/engine (conjure_support_engine_tests).
#
# conjure_test_support_engine_shared is the same library compiled against the umbrella conjure::shared and
# conjure::test_support_shared, for the LINK_ENGINE_SHARED test modules (07_modules.md D1): an executable
# that links conjure_shared must not also link a second copy of the engine through the support library.
#
# conjure_test_support_soft_raster (and its _shared variant) is the CPU rasteriser of the goldens in a library of its
# own, declared first because the UI goldens need no headless engine: conjure_test_support_engine links it, and a module
# that links no engine test support (conjure_renderer_tests) links it directly.

# The CPU rasteriser (soft_raster.h, docs/design/19_ui_system.md 13.5) builds in every tree: its core draws
# raster_draw_list.h's lists and knows no ImGui. Its ImGui entry (soft_raster_imgui.cpp, the adapter the kit's goldens
# use, docs/design/04b_editor_widget_kit.md 3.16.10) exists where ImGui does, in a tree that builds the editor. It reads
# ImGui's draw structures only, so it takes ImGui's headers and defines and links no ImGui: the static and the shared
# variant alike use the ImGui of whoever links them.
set(CONJURE_TEST_SUPPORT_SOFT_RASTER_HEADERS
    include/conjure/testing/raster_draw_list.h
    include/conjure/testing/soft_raster.h
    include/conjure/testing/ui_golden.h
)

set(CONJURE_TEST_SUPPORT_SOFT_RASTER_SOURCES
    src/soft_raster.cpp
    src/ui_golden.cpp
)
if(TARGET conjure_thirdparty_imgui)
    list(APPEND CONJURE_TEST_SUPPORT_SOFT_RASTER_SOURCES src/soft_raster_imgui.cpp)
endif()

# conjure_add_test_support_soft_raster_library(<target> <alias> <core library>)
function(conjure_add_test_support_soft_raster_library target alias coreLibrary)
    add_library(${target} STATIC
        ${CONJURE_TEST_SUPPORT_SOFT_RASTER_HEADERS}
        ${CONJURE_TEST_SUPPORT_SOFT_RASTER_SOURCES}
    )
    add_library(${alias} ALIAS ${target})

    target_include_directories(${target}
        PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(${target}
        PUBLIC
            ${coreLibrary}
            conjure::platform_defines
        PRIVATE
            conjure::warnings
            conjure::sanitizers
    )

    # Only the reference codec needs the renderer. The shared variant already has it through conjure::shared.
    if(TARGET conjure::renderer AND coreLibrary STREQUAL "conjure::core")
        target_link_libraries(${target} PRIVATE conjure::renderer)
    endif()

    if(TARGET conjure_thirdparty_imgui)
        target_include_directories(${target} SYSTEM PRIVATE
            "$<TARGET_PROPERTY:conjure_thirdparty_imgui,INTERFACE_INCLUDE_DIRECTORIES>"
        )
        target_compile_definitions(${target} PRIVATE
            "$<TARGET_PROPERTY:conjure_thirdparty_imgui,INTERFACE_COMPILE_DEFINITIONS>"
        )
        # soft_raster.h declares its ImGui entry only where soft_raster_imgui.cpp defines it.
        target_compile_definitions(${target} PUBLIC CONJURE_TESTING_SOFT_RASTER_IMGUI=1)
    endif()

    # Registered like a module's public headers so conjure_header_check() compiles each one alone.
    set(absoluteHeaders "")
    foreach(header IN LISTS CONJURE_TEST_SUPPORT_SOFT_RASTER_HEADERS)
        list(APPEND absoluteHeaders "${CMAKE_CURRENT_SOURCE_DIR}/${header}")
    endforeach()
    set_property(TARGET ${target} PROPERTY CONJURE_PUBLIC_HEADERS "${absoluteHeaders}")

    set_target_properties(${target} PROPERTIES FOLDER "Tests")
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES ${CONJURE_TEST_SUPPORT_SOFT_RASTER_HEADERS} ${CONJURE_TEST_SUPPORT_SOFT_RASTER_SOURCES}
    )
endfunction()

conjure_add_test_support_soft_raster_library(conjure_test_support_soft_raster conjure::test_support_soft_raster
    conjure::core
)
conjure_header_check(conjure_test_support_soft_raster INCLUDE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(TARGET conjure::shared)
    conjure_add_test_support_soft_raster_library(conjure_test_support_soft_raster_shared
        conjure::test_support_soft_raster_shared
        conjure::shared
    )
endif()

if(NOT TARGET conjure::engine)
    message(STATUS "tests/support/engine: conjure::engine is not available, conjure_test_support_engine skipped")
    return()
endif()

set(CONJURE_TEST_SUPPORT_ENGINE_HEADERS
    include/conjure/testing/fake_ui_router.h
    include/conjure/testing/golden_image.h
    include/conjure/testing/headless_engine.h
    include/conjure/testing/input_script.h
    include/conjure/testing/log_category.h
    include/conjure/testing/protocol_client.h
    include/conjure/testing/recording_window.h
    include/conjure/testing/sample_project.h
    include/conjure/testing/world_builder.h
)

set(CONJURE_TEST_SUPPORT_ENGINE_SOURCES
    src/fake_ui_router.cpp
    src/golden_image.cpp
    src/headless_engine.cpp
    src/input_script.cpp
    src/log_category.cpp
    src/protocol_client.cpp
    src/recording_window.cpp
    src/sample_project.cpp
    src/world_builder.cpp
)

# binding_exclusions.h applies the rules of tests/binding_exclusions.json, which name the scripting bindings' native
# entries, so it exists where the bindings do (both variants: conjure_shared holds the bindings too).
if(TARGET conjure::bindings)
    list(APPEND CONJURE_TEST_SUPPORT_ENGINE_HEADERS include/conjure/testing/binding_exclusions.h)
    list(APPEND CONJURE_TEST_SUPPORT_ENGINE_SOURCES src/binding_exclusions.cpp)
endif()

# The optional engine libraries the fixtures reach directly (null backend statistics, body and script
# spawning, the bindings' entry names). Each is a public dependency so a test module linking ENGINE sees their
# headers too.
set(CONJURE_TEST_SUPPORT_ENGINE_OPTIONAL_DEPS "")
foreach(optionalModule IN ITEMS renderer physics audio scripting bindings)
    if(TARGET conjure::${optionalModule})
        list(APPEND CONJURE_TEST_SUPPORT_ENGINE_OPTIONAL_DEPS conjure::${optionalModule})
    endif()
endforeach()

# conjure_add_test_support_engine_library(<target> <alias> <support library> <engine libraries...>)
function(conjure_add_test_support_engine_library target alias supportLibrary)
    add_library(${target} STATIC ${CONJURE_TEST_SUPPORT_ENGINE_HEADERS} ${CONJURE_TEST_SUPPORT_ENGINE_SOURCES})
    add_library(${alias} ALIAS ${target})

    target_include_directories(${target}
        PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(${target}
        PUBLIC
            ${supportLibrary}
            ${ARGN}
            conjure::platform_defines
        PRIVATE
            conjure::warnings
            conjure::sanitizers
    )

    # headless_engine runs the renderer (on the null device, or with softwareDevice on a backend's software
    # adapter) from the shader index conjure_shaders writes (the same arrangement as tests/renderer); without
    # the shader target the renderer stays disabled and golden_image::render_headless returns UNSUPPORTED.
    if(TARGET conjure_shaders)
        add_dependencies(${target} conjure_shaders)
        get_target_property(shaderOutputDir conjure_shaders CONJURE_SHADER_OUTPUT_DIR)
        target_compile_definitions(${target} PRIVATE
            CONJURE_TEST_SHADER_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${shaderOutputDir}>"
        )
    endif()

    # The real .NET host (enableScripting without useNullScriptHost) loads the managed SDK this tree built;
    # the DOTNET_RUNTIME precondition probe looks for Conjure.Managed.dll there and never holds without it.
    if(TARGET conjure_managed_sdk AND CONJURE_MANAGED_SDK_DIR)
        add_dependencies(${target} conjure_managed_sdk)
        target_compile_definitions(${target} PRIVATE
            CONJURE_TEST_MANAGED_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_SDK_DIR}>"
        )
    endif()

    # Registered like a module's public headers so conjure_header_check() compiles each one alone.
    set(absoluteHeaders "")
    foreach(header IN LISTS CONJURE_TEST_SUPPORT_ENGINE_HEADERS)
        list(APPEND absoluteHeaders "${CMAKE_CURRENT_SOURCE_DIR}/${header}")
    endforeach()
    set_property(TARGET ${target} PROPERTY CONJURE_PUBLIC_HEADERS "${absoluteHeaders}")

    set_target_properties(${target} PROPERTIES FOLDER "Tests")
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES ${CONJURE_TEST_SUPPORT_ENGINE_HEADERS} ${CONJURE_TEST_SUPPORT_ENGINE_SOURCES}
    )
endfunction()

conjure_add_test_support_engine_library(conjure_test_support_engine conjure::test_support_engine
    conjure::test_support
    conjure::test_support_soft_raster
    conjure::engine
    conjure::assets
    conjure::ecs
    conjure::platform
    conjure::rhi
    conjure::scene
    ${CONJURE_TEST_SUPPORT_ENGINE_OPTIONAL_DEPS}
)

# stress_sample.h replays samples/stress_test's command file through an in-process headless editor, so it exists where
# the editor core does (08_testing.md D2), in the static library only: a LINK_ENGINE_SHARED module has the editor core
# inside conjure_shared and must not link a second copy, and none of them replays the sample.
if(TARGET conjure::editor_core)
    target_sources(conjure_test_support_engine PRIVATE
        include/conjure/testing/stress_sample.h
        src/stress_sample.cpp
    )
    target_link_libraries(conjure_test_support_engine PUBLIC conjure::editor_core)
    set_property(TARGET conjure_test_support_engine APPEND PROPERTY CONJURE_PUBLIC_HEADERS
        "${CMAKE_CURRENT_SOURCE_DIR}/include/conjure/testing/stress_sample.h"
    )
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES include/conjure/testing/stress_sample.h src/stress_sample.cpp
    )
endif()

conjure_header_check(conjure_test_support_engine INCLUDE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/include")

if(TARGET conjure::shared AND TARGET conjure::test_support_shared)
    conjure_add_test_support_engine_library(conjure_test_support_engine_shared conjure::test_support_engine_shared
        conjure::test_support_shared
        conjure::test_support_soft_raster_shared
        conjure::shared
    )
endif()
