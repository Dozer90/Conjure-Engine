# ui tests: one test_<header>.cpp per public header of conjure/ui. Every public header also compiles on its own.

if(NOT TARGET conjure::ui)
    return()
endif()

conjure_add_test_module(ui
    SOURCES
        test_aspect_frame.cpp
        test_capabilities.cpp
        test_containers.cpp
        test_context.cpp
        test_contract.cpp
        test_draw_data.cpp
        test_handles.cpp
        test_input_router.cpp
        test_instance.cpp
        test_label_text.cpp
        test_layout.cpp
        test_layout_axis.cpp
        test_log_category.cpp
        test_model_includes.cpp
        test_paint.cpp
        test_providers.cpp
        test_register.cpp
        test_render_transform.cpp
        test_store.cpp
        test_ui_document.cpp
        test_ui_registry.cpp
        test_ui_runtime.cpp
        test_value.cpp
        test_value_data.cpp
        ui_paint_support.h
        ui_test_support.h
        model/test_binding_compiler.cpp
        model/test_date_pattern.cpp
        model/test_importer.cpp
        model/test_inheritance.cpp
        model/test_layout_forms.cpp
        model/test_literal.cpp
        model/test_stored_forms.cpp
    DEPS
        conjure::thirdparty::yyjson
        conjure::text_test_fakes
)

# The model, layout and paint tests reach the module's private headers ("ui/model/document.h", "ui/paint.h"), and the
# paint tests import fonts through the text tests' fixture with the fake glyph rasteriser; the fixtures are read from
# the source tree, and the include rule's test reads the model's sources.
target_include_directories(conjure_ui_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/engine/src"
    "${PROJECT_SOURCE_DIR}/tests/text"
)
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

# The CPU goldens of the element kinds (docs/design/19_ui_system.md 21.4) in an executable of their own, under the
# label ui_visual: the test presets leave the label out by name and CI runs it on the legs whose compiler made the
# references, with the 600 s golden timeout. The labels draw the engine font through the build's conjure_freetype,
# found by its absolute path, and the references are read and written with the renderer's JPEG XL codec, so the
# goldens exist where soft_raster, the renderer and the component do.
if(TARGET conjure_test_support_soft_raster AND TARGET conjure::renderer AND TARGET conjure_freetype)
    conjure_add_test_module(ui_visual
        SOURCES
            visual/test_ui_visual.cpp
        DEPS
            conjure::ui
            conjure::renderer
            conjure::test_support_soft_raster
            conjure::text_test_fakes
        TIMEOUT 600
    )
    target_include_directories(conjure_ui_visual_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/tests/text"
        "${PROJECT_SOURCE_DIR}/engine/src"
    )
    target_compile_definitions(conjure_ui_visual_tests PRIVATE
        CONJURE_UI_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
        CONJURE_TEST_FREETYPE_COMPONENT="$<TARGET_FILE:conjure_freetype>"
        CONJURE_TEST_ENGINE_CONTENT_DIRECTORY="$<TARGET_FILE_DIR:conjure_ui_visual_tests>/engine"
    )
    add_dependencies(conjure_ui_visual_tests conjure_freetype)
else()
    message(STATUS "tests/ui: conjure_ui_visual_tests skipped (needs soft_raster, the renderer and conjure_freetype)")
endif()
