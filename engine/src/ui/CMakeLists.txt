# conjure_ui - the game UI runtime: documents, the presentation store, layout, input, painting to ui::draw_data.
# Depends on conjure::core, conjure::assets, conjure::platform and conjure::text, and never on the ECS, the scene,
# scripting, physics, the renderer or audio: conjure_forbid_dependency (cmake/ConjureDependencyRules.cmake) fails the
# configure if any of them reaches its link interface. The module holds handles, values, the presentation store,
# instances, contexts, the registry document and the draw data; the registry reader uses yyjson directly (privately),
# because core::json keeps no positions and every diagnostic names the line of its member.

conjure_add_module(ui
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/context.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/draw_data.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/handles.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/instance.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/log_category.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/store.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/ui_registry.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/value.h
    SOURCES
        context.cpp
        draw_data.cpp
        handles.cpp
        instance.cpp
        log_category.cpp
        registry.cpp
        store.cpp
        value.cpp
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
