# Self-tests of the engine-level test support library (docs/design/08_testing.md 11):
# conjure_support_engine_tests, one test_<header>.cpp per public header of tests/support/engine. Everything
# is headless (the null window, the null audio backend, in-memory and temp-directory file systems) and runs on
# the null rhi device, except the [gpu] cases: those render on D3D12's software adapter (WARP) behind the
# D3D12-only SOFTWARE_GPU_ADAPTER probe that test_headless_engine.cpp installs, and report 77 where D3D12 is
# not compiled. The protocol client is exercised against an in-memory scripted channel.
#
# conjure_support_engine_child is a second doctest program the self-tests spawn through core::process
# (support_engine_child_runner.h) to observe a headless_engine failing its case from a constructor, a
# destructor or step_frames: the exit code, the failure text and that each failure is reported exactly once.
# It is never registered with CTest.

if(NOT TARGET conjure::test_support_engine)
    message(STATUS "tests/support/tests/engine: conjure::test_support_engine is not built, self-tests skipped")
    return()
endif()

set(CONJURE_SUPPORT_ENGINE_TEST_SOURCES
    support_engine_child_runner.h
    test_fake_ui_router.cpp
    test_golden_image.cpp
    test_headless_engine.cpp
    test_input_script.cpp
    test_log_category.cpp
    test_protocol_client.cpp
    test_raster_draw_list.cpp
    test_recording_window.cpp
    test_sample_project.cpp
    test_soft_raster.cpp
    test_ui_golden.cpp
    test_world_builder.cpp
)

set(CONJURE_SUPPORT_ENGINE_TEST_DEPS
    conjure::test_support_engine
    conjure::engine
    conjure::ecs
    conjure::platform
    conjure::rhi
    conjure::scene
)
foreach(optionalModule IN ITEMS renderer physics audio scripting bindings)
    if(TARGET conjure::${optionalModule})
        list(APPEND CONJURE_SUPPORT_ENGINE_TEST_DEPS conjure::${optionalModule})
    endif()
endforeach()
# binding_exclusions exists where the bindings do.
if(TARGET conjure::bindings)
    list(APPEND CONJURE_SUPPORT_ENGINE_TEST_SOURCES test_binding_exclusions.cpp)
endif()
# soft_raster's core is tested in every tree (test_soft_raster.cpp); its ImGui entry exists where ImGui does, and
# its self-test draws real ImGui frames and holds the adapter's bytes to the core's (test_soft_raster_imgui.cpp).
if(TARGET conjure_thirdparty_imgui)
    list(APPEND CONJURE_SUPPORT_ENGINE_TEST_SOURCES test_soft_raster_imgui.cpp)
    list(APPEND CONJURE_SUPPORT_ENGINE_TEST_DEPS conjure::thirdparty::imgui)
endif()
# stress_sample exists where the editor core does; its self-test replays small command files of its own and reads
# the committed samples/stress_test.
if(TARGET conjure::editor_core)
    list(APPEND CONJURE_SUPPORT_ENGINE_TEST_SOURCES test_stress_sample.cpp)
endif()

conjure_add_test_executable(conjure_support_engine_child
    SOURCES
        support_engine_child.cpp
    DEPS
        ${CONJURE_SUPPORT_ENGINE_TEST_DEPS}
)

conjure_add_test_module(support_engine
    ENGINE
    SOURCES
        ${CONJURE_SUPPORT_ENGINE_TEST_SOURCES}
    DEPS
        ${CONJURE_SUPPORT_ENGINE_TEST_DEPS}
    LABELS
        support
    TIMEOUT 300
)

add_dependencies(conjure_support_engine_tests conjure_support_engine_child)

# The golden update-mode cases run this executable again with --conjure-update-golden (the flag is a
# process-wide setting test_main parses, so it can only be observed from a second process); the fixture
# failure cases run the child.
target_compile_definitions(conjure_support_engine_tests PRIVATE
    CONJURE_SUPPORT_ENGINE_TESTS_PATH="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_support_engine_tests>>"
    CONJURE_SUPPORT_ENGINE_CHILD_PATH="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_support_engine_child>>"
)

# The managed SDK the library's DOTNET_RUNTIME probe looks for (CONJURE_TEST_MANAGED_DIR is private to the
# library), so the probe case can compute its expectation on its own instead of trusting the probe.
if(TARGET conjure_managed_sdk AND CONJURE_MANAGED_SDK_DIR)
    target_compile_definitions(conjure_support_engine_tests PRIVATE
        CONJURE_SUPPORT_ENGINE_TEST_MANAGED_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_SDK_DIR}>"
    )
endif()

# The committed stress sample, whose cube mesh uuid and stage the stress_sample cases read.
if(TARGET conjure::editor_core)
    set(supportEngineStressSampleDir "${PROJECT_SOURCE_DIR}/samples/stress_test")
    target_compile_definitions(conjure_support_engine_tests PRIVATE
        CONJURE_SUPPORT_ENGINE_TEST_STRESS_SAMPLE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${supportEngineStressSampleDir}>"
    )
endif()
