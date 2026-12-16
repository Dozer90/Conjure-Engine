# ui tests: one test_<header>.cpp per public header of conjure/ui. Every public header also compiles on its own.

if(NOT TARGET conjure::ui)
    return()
endif()

conjure_add_test_module(ui
    SOURCES
        test_context.cpp
        test_contract.cpp
        test_draw_data.cpp
        test_handles.cpp
        test_instance.cpp
        test_log_category.cpp
        test_model_includes.cpp
        test_register.cpp
        test_store.cpp
        test_ui_document.cpp
        test_ui_registry.cpp
        test_value.cpp
        ui_test_support.h
        model/test_binding_compiler.cpp
        model/test_importer.cpp
    DEPS
        conjure::thirdparty::yyjson
)

# The model tests reach the document model's private headers ("ui/model/document.h"); the fixtures are read from the
# source tree, and the include rule's test reads the model's sources.
target_include_directories(conjure_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/engine/src")
target_compile_definitions(conjure_ui_tests PRIVATE
    CONJURE_UI_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    CONJURE_UI_MODEL_DIR="${PROJECT_SOURCE_DIR}/engine/src/ui/model"
    CONJURE_UI_INCLUDE_ROOT="${PROJECT_SOURCE_DIR}/engine/include"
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
