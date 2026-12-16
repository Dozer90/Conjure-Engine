# ui tests: one test_<header>.cpp per public header of conjure/ui. Every public header also compiles on its own.

if(NOT TARGET conjure::ui)
    return()
endif()

conjure_add_test_module(ui
    SOURCES
        test_context.cpp
        test_draw_data.cpp
        test_handles.cpp
        test_instance.cpp
        test_log_category.cpp
        test_store.cpp
        test_ui_registry.cpp
        test_value.cpp
)

conjure_header_check(conjure_ui)

# conjure_ui's dependency rule: engine/src/ui/CMakeLists.txt must forbid exactly these six libraries. The rule itself
# ignores a name that is no target, so without this check a deleted call or a misspelt name would pass every build
# and test.
conjure_require_dependency_rule(conjure_ui
    conjure_ecs
    conjure_scene
    conjure_scripting
    conjure_physics
    conjure_renderer
    conjure_audio
)
