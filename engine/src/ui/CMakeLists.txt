# conjure_ui - the game UI runtime: documents, the presentation store, layout, input, painting to ui::draw_data.
# Depends on conjure::core, conjure::assets, conjure::platform and conjure::text, and never on the ECS, the scene,
# scripting, physics, the renderer or audio: conjure_forbid_dependency (cmake/ConjureDependencyRules.cmake) fails the
# configure if any of them reaches its link interface. The module holds handles, values, the presentation store,
# instances, contexts, the registry document, UI documents with their importers, the elements with their layout, paint
# and pointer routing, the draw data, and the runtime with its screen manager, event queue and capability table. The
# document readers use yyjson directly (privately), because core::json keeps no positions and every diagnostic names the
# line of its member. model/ holds the document model, reader and compiler:
# it includes only core, yyjson and core-only UI headers (tests/ui/test_model_includes.cpp) and links outside the folder
# only to core, yyjson and handles.cpp's ui_error_name, so it can become a library of its own that takes handles.cpp
# along.

conjure_add_module(ui
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/context.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/contract.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/draw_data.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/handles.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/instance.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/layout_axis.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/log_category.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/providers.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/register.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/store.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/ui_document.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/ui_registry.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/ui_runtime.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/value.h
    SOURCES
        capability_table.h
        context.cpp
        draw_data.cpp
        handles.cpp
        importer.cpp
        input_router.cpp
        input_router.h
        instance.cpp
        interpreter.cpp
        layout.cpp
        layout.h
        loader.cpp
        log_category.cpp
        manager.cpp
        paint.cpp
        paint.h
        providers.cpp
        register.cpp
        registry.cpp
        runtime_parts.h
        store.cpp
        ui_assets.h
        ui_document.cpp
        ui_runtime.cpp
        value.cpp
        elements/button.cpp
        elements/element_tree.cpp
        elements/elements.h
        elements/image.cpp
        elements/label.cpp
        elements/panel.cpp
        model/binding_compiler.cpp
        model/binding_compiler.h
        model/contract.cpp
        model/document.cpp
        model/document.h
        model/json_reader.cpp
        model/json_reader.h
        model/program.cpp
        model/program.h
    PUBLIC_DEPS
        conjure::core
        conjure::assets
        conjure::platform
        conjure::text
    PRIVATE_DEPS
        conjure::thirdparty::yyjson
)

conjure_forbid_dependency(conjure_ui
    conjure_ecs
    conjure_scene
    conjure_scripting
    conjure_physics
    conjure_renderer
    conjure_audio
)
