# physics tests: one test_<header>.cpp per public header of conjure/physics plus the topic files of
# docs/design/14_physics.md 10 (test_layers, test_rigid_body, test_colliders, test_fixed_step,
# test_component_sync, test_physics_stack, test_determinism, test_resting_bodies). Everything is headless;
# the world-level cases run under for_each_job_mode (0 workers inline, 4 workers parallel).
#
# The [slow] cases (the 0-versus-4-workers determinism run and the 10,000-body allocation gate, seconds
# each in Debug and far longer under the sanitizer legs) live in the second executable
# conjure_physics_slow_tests, labelled "physics;slow" so the default test presets skip them and the nightly
# presets run them (the same split as tests/scripting).

if(NOT TARGET conjure::physics)
    return()
endif()

conjure_add_test_module(physics
    SOURCES
        determinism_scenario.h
        drawn_poses.h
        loaded_mesh.h
        physics_test_fixture.h
        test_character_controller.cpp
        test_colliders.cpp
        test_child_colliders.cpp
        test_collision_mesh_asset.cpp
        test_component_sync.cpp
        test_components.cpp
        test_contact_events.cpp
        test_determinism.cpp
        test_fixed_step.cpp
        test_moving_platform.cpp
        test_one_way_paths.cpp
        test_one_way_platforms.cpp
        test_platform_baseline.cpp
        test_joints.cpp
        test_jolt_job_system.cpp
        test_layers.cpp
        test_log_category.cpp
        test_object_activity.cpp
        test_physics.cpp
        test_physics_debug_draw.cpp
        test_physics_error.cpp
        test_physics_layers.cpp
        test_physics_settings.cpp
        test_physics_stack.cpp
        test_physics_world.cpp
        test_queries.cpp
        test_register.cpp
        test_resting_bodies.cpp
        test_rigid_body.cpp
        test_switched_off.cpp
    # The bridge cases (#298, test_jolt_job_system) and the collector cases drive Jolt types directly.
    DEPS conjure::thirdparty::jolt
    TIMEOUT 300
)

conjure_add_test_module(physics_slow
    SOURCES
        determinism_scenario.h
        physics_test_fixture.h
        slow/test_component_sync_10k.cpp
        slow/test_determinism_parallel.cpp
    DEPS conjure::physics
    LABELS physics;slow
    TIMEOUT 600
)
target_include_directories(conjure_physics_slow_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

conjure_header_check(conjure_physics)
