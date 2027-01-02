# Benchmarks (docs/design/08_testing.md D10, 2.4, 3.6, 4.7, 7.1; ARCHITECTURE.md 10 / 11): the in-house
# harness library conjure::bench_harness (include/conjure/bench), its doctest self-tests (tests/) and the
# executable conjure_benchmarks, one scenario file per module. Every scenario is one CTest entry
# "benchmark.<module>.<scenario>" (label "benchmark", plus the module name) that runs the executable with
# --filter <name>; the default test presets exclude the label, so benchmarks never slow a unit run.
#
# Thresholds (thresholds.json next to this file) are enforced in Development and Distribution (exit 1 on a
# breach or a missing entry) and only reported in Debug (CONJURE_BENCH_ENFORCE_DEFAULT); --enforce /
# --no-enforce override either default. A scenario that never measured or called fail() exits 1 in every
# configuration. A scenario whose machine precondition is unmet (no .NET runtime) exits 77, which CTest
# reports as Not Run.

if(NOT TARGET conjure::engine)
    message(STATUS "benchmarks: conjure::engine is not available, benchmarks skipped")
    return()
endif()

set(CONJURE_BENCH_HARNESS_HEADERS
    include/conjure/bench/bench_runner.h
    include/conjure/bench/benchmark.h
)

set(CONJURE_BENCH_HARNESS_SOURCES
    src/bench_runner.cpp
    src/benchmark.cpp
)

add_library(conjure_bench_harness STATIC ${CONJURE_BENCH_HARNESS_HEADERS} ${CONJURE_BENCH_HARNESS_SOURCES})
add_library(conjure::bench_harness ALIAS conjure_bench_harness)
target_include_directories(conjure_bench_harness PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(conjure_bench_harness
    PUBLIC
        conjure::core
        conjure::test_support
        conjure::platform_defines
    PRIVATE
        conjure::warnings
        conjure::sanitizers
)
set_target_properties(conjure_bench_harness PROPERTIES FOLDER "Tests/Benchmarks")
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${CONJURE_BENCH_HARNESS_HEADERS} ${CONJURE_BENCH_HARNESS_SOURCES})

# The scenario files and the CTest entry names they register (CONJURE_BENCHMARK). The two lists are kept
# in step by hand: a scenario without an add_test runs only by hand, an add_test without a scenario fails
# with exit code 2 ("no scenario matches").
set(CONJURE_BENCHMARK_SOURCES
    bench_assets.cpp
    bench_core.cpp
    bench_ecs.cpp
    bench_headless_engine.cpp
    bench_prefab.cpp
    bench_scene.cpp
    bench_support.cpp
    bench_support.h
    bench_full_frame_10k.cpp
)
set(CONJURE_BENCHMARK_SCENARIOS
    core.job_parallel_for_1m
    ecs.iterate_100k
    ecs.spawn_destroy_10k
    ecs.query_changed_10k
    ecs.renderer_loop_20_archetypes
    ecs.renderer_loop_200_archetypes
    ecs.renderer_loop_1000_archetypes
    ecs.sound_loop_20_archetypes
    ecs.sound_loop_200_archetypes
    ecs.sound_loop_1000_archetypes
    ecs.physics_loop_20_archetypes
    ecs.physics_loop_200_archetypes
    ecs.physics_loop_1000_archetypes
    scene.transform_propagation_10k
    scene.transform_propagation_10k_sparse
    scene.snapshot_capture_restore_10k
    scene.load_10k
    scene.prefab_apply_1k
    scene.prefab_apply_10k
    scene.prefab_follow_1k
    scene.prefab_follow_10k
    assets.first_scan_100
    engine.headless_engine_construct
)
set(CONJURE_BENCHMARK_DEPS
    conjure::bench_harness
    conjure::engine
    conjure::test_support_engine
    conjure::assets
    conjure::ecs
    conjure::scene
)

if(CONJURE_WITH_PHYSICS AND TARGET conjure::physics)
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_physics.cpp)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS
        physics.step_10k_active
        physics.step_10k_sleeping
        physics.step_10k_sleeping_1k_triggers
        physics.sync_10k
        physics.step_2k_settling
        engine.full_frame_10k_physics
    )
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::physics)
endif()
if(CONJURE_WITH_RENDERER AND TARGET conjure::renderer)
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_render_null_frame.cpp bench_render_extract.cpp bench_render_lists.cpp)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS
        renderer.draw_list_10k
        renderer.sprite_batch_10k
        renderer.extract_10k
        renderer.null_frame_10k
        renderer.null_frame_10k_aa
        renderer.null_frame_10k_two_views
        renderer.null_frame_10k_isolated
        renderer.particle_overlap_4k
        engine.full_frame_10k_transform_render
        engine.render_extract_8_views
        engine.post_volumes_empty_1_view
        engine.post_volumes_empty_2_views
        engine.post_volumes_sparse_100_1_view
        engine.post_volumes_sparse_100_2_views
        engine.post_volumes_overlap_100_1_view
        engine.post_volumes_overlap_100_2_views
    )
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::renderer conjure::rhi)
endif()
if(CONJURE_WITH_SCRIPTING AND TARGET conjure::scripting)
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_scripts_update_phase.cpp)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS
        scripting.update_10k
        scripting.update_10k_dod
        scripting.native_call_100k
        engine.full_frame_10k_scripts
    )
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::scripting)
endif()
if(TARGET conjure::bindings)
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_bindings_spawn.cpp)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS
        bindings.entity_spawn_1k
        bindings.entity_spawn_1k_in_scope
        bindings.entity_spawn_1k_plain_fourth
        bindings.entity_spawn_1k_asset_ref
    )
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::bindings conjure::scripting)
    if(CONJURE_WITH_AUDIO AND TARGET conjure::audio)
        list(APPEND CONJURE_BENCHMARK_SCENARIOS bindings.script_assets_5k)
        list(APPEND CONJURE_BENCHMARK_DEPS conjure::audio)
    endif()
    # The UI property writes and the UI event handlers go through the bindings' ui group, so they build with the
    # bindings; the HUD fixture is the UI tests' own.
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_ui_dispatch.cpp bench_ui_property_set.cpp bench_ui_support.h)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS scripting.ui_dispatch_1k_events scripting.ui_property_set_100k)
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::ui conjure::assets)
    set(CONJURE_BENCH_UI_HUD_FILE "${PROJECT_SOURCE_DIR}/tests/ui/data/gameplay_hud.ui.json")
endif()
# The glyph pool's figures are those of the real rasteriser, so the scenarios load this build's conjure_freetype.
if(TARGET conjure_freetype)
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_text_pool.cpp)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS text.dynamic_rasterise_200_cold text.dynamic_pool_cjk_scroll)
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::text)
endif()
# The widget kit's frame budgets (docs/design/04b_editor_widget_kit.md 3.16.10 item 4): a headless editor drawn without
# a renderer backend, with the Grid Sweeper command file of the editor tests and the fonts conjure_editor_ui installs.
if(TARGET conjure::editor_ui)
    set(CONJURE_BENCH_EDITOR_COMMANDS_DIR "${PROJECT_SOURCE_DIR}/tests/editor/data/commands")
    list(APPEND CONJURE_BENCHMARK_SOURCES bench_editor.cpp)
    list(APPEND CONJURE_BENCHMARK_SCENARIOS
        editor.default_layout_frame
        editor.scene_reach_flat_10k
        editor.scene_reach_deep_10k
        editor.hierarchy_frame_10k
        editor.hierarchy_frame_100k
        editor.console_frame
        editor.console_scroll_ligatures
    )
    list(APPEND CONJURE_BENCHMARK_DEPS
        conjure::editor_ui
        conjure::editor_kit
        conjure::editor_core
        conjure::thirdparty::imgui
    )
endif()

# The frame of samples/stress_test (in bench_full_frame_10k.cpp): the sample's command file replayed through an
# in-process headless editor over a scratch copy, both by the engine test support library (stress_sample.h), then its
# 10,000 dynamic boxes stepped and drawn on the null device. It needs physics, the renderer and the editor core.
set(CONJURE_BENCH_HAS_STRESS_SAMPLE FALSE)
if(CONJURE_WITH_PHYSICS AND TARGET conjure::physics AND CONJURE_WITH_RENDERER AND TARGET conjure::renderer
   AND TARGET conjure::editor_core AND TARGET conjure::test_support_engine)
    set(CONJURE_BENCH_HAS_STRESS_SAMPLE TRUE)
    set(CONJURE_BENCH_STRESS_SAMPLE_DIR "${PROJECT_SOURCE_DIR}/samples/stress_test")
    list(APPEND CONJURE_BENCHMARK_SCENARIOS engine.full_frame_10k_stress_sample)
    list(APPEND CONJURE_BENCHMARK_DEPS conjure::editor_core)
    list(REMOVE_DUPLICATES CONJURE_BENCHMARK_DEPS)
endif()

# The benchmark executable has its own main (no doctest) but the same global operator new replacement as
# every test executable, so allocation_scope counts std containers exactly (08_testing.md D3).
conjure_add_executable(conjure_benchmarks
    FOLDER "Tests/Benchmarks"
    SOURCES
        ${CONJURE_BENCHMARK_SOURCES}
        src/bench_main.cpp
        src/doctest_implementation.cpp
    DEPS
        ${CONJURE_BENCHMARK_DEPS}
)
conjure_link_tracked_new(conjure_benchmarks)

# Private engine headers (the renderer component names live in engine/src/engine/subsystems).
target_include_directories(conjure_benchmarks PRIVATE "${PROJECT_SOURCE_DIR}/engine/src")
target_compile_options(conjure_benchmarks PRIVATE ${CONJURE_TEST_WARNING_OPTIONS})

set(CONJURE_BENCH_THRESHOLDS_FILE "${CMAKE_CURRENT_SOURCE_DIR}/thresholds.json")
target_compile_definitions(conjure_benchmarks PRIVATE
    CONJURE_BENCH_THRESHOLDS_FILE="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_BENCH_THRESHOLDS_FILE}>"
    CONJURE_BENCH_ENFORCE_DEFAULT=$<IF:$<CONFIG:Debug>,0,1>
)
if(TARGET conjure::bindings)
    target_compile_definitions(conjure_benchmarks PRIVATE
        CONJURE_BENCH_UI_HUD_FILE="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_BENCH_UI_HUD_FILE}>"
    )
endif()
if(TARGET conjure::editor_ui)
    target_compile_definitions(conjure_benchmarks PRIVATE
        CONJURE_BENCH_EDITOR_COMMANDS_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_BENCH_EDITOR_COMMANDS_DIR}>"
    )
endif()

if(TARGET conjure_freetype)
    add_dependencies(conjure_benchmarks conjure_freetype)
    target_compile_definitions(conjure_benchmarks PRIVATE
        CONJURE_BENCH_FREETYPE_COMPONENT="$<TARGET_FILE:conjure_freetype>"
    )
endif()

if(CONJURE_BENCH_HAS_STRESS_SAMPLE)
    target_compile_definitions(conjure_benchmarks PRIVATE
        CONJURE_BENCH_HAS_STRESS_SAMPLE=1
        CONJURE_BENCH_STRESS_SAMPLE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_BENCH_STRESS_SAMPLE_DIR}>"
    )
else()
    target_compile_definitions(conjure_benchmarks PRIVATE CONJURE_BENCH_HAS_STRESS_SAMPLE=0)
endif()

if(TARGET conjure_shaders)
    add_dependencies(conjure_benchmarks conjure_shaders)
    get_target_property(benchShaderDir conjure_shaders CONJURE_SHADER_OUTPUT_DIR)
    target_compile_definitions(conjure_benchmarks PRIVATE
        CONJURE_BENCH_SHADER_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${benchShaderDir}>"
    )
endif()

if(TARGET conjure_managed_sdk AND TARGET conjure_managed_test_scripts_v1)
    add_dependencies(conjure_benchmarks conjure_managed_sdk conjure_managed_test_scripts_v1)
    target_compile_definitions(conjure_benchmarks PRIVATE
        CONJURE_BENCH_HAS_DOTNET=1
        CONJURE_BENCH_MANAGED_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_SDK_DIR}>"
        CONJURE_BENCH_TEST_SCRIPTS_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_TEST_SCRIPTS_DIR}>"
    )
else()
    target_compile_definitions(conjure_benchmarks PRIVATE CONJURE_BENCH_HAS_DOTNET=0)
endif()

# One CTest entry per scenario. The [dotnet] scenarios carry the labels scripting and dotnet as well so a
# CI job without a .NET runtime can leave them out explicitly instead of collecting Not Run entries.
foreach(scenario IN LISTS CONJURE_BENCHMARK_SCENARIOS)
    string(REGEX REPLACE "\\..*$" "" scenarioModule "${scenario}")
    set(scenarioLabels "benchmark;${scenarioModule}")
    if(scenario MATCHES "^scripting\\." OR scenario MATCHES "_scripts$")
        list(APPEND scenarioLabels scripting dotnet)
    endif()
    list(REMOVE_DUPLICATES scenarioLabels)
    add_test(NAME "benchmark.${scenario}"
        COMMAND conjure_benchmarks --filter "${scenario}" --thresholds "${CONJURE_BENCH_THRESHOLDS_FILE}"
        WORKING_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
    )
    set_tests_properties("benchmark.${scenario}" PROPERTIES
        LABELS "${scenarioLabels}"
        TIMEOUT 900
        SKIP_RETURN_CODE 77
    )
endforeach()

add_subdirectory(tests)
