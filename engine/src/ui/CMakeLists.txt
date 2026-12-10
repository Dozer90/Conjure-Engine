# conjure_ui - the game UI runtime: documents, the presentation store, layout, input, painting to ui::draw_data.
# Depends on conjure::core, conjure::assets, conjure::platform and conjure::text, and never on the ECS, the scene,
# scripting, physics, the renderer or audio: conjure_forbid_dependency (cmake/ConjureDependencyRules.cmake) fails the
# configure if any of them reaches its link interface. For now the module holds only its log category.

conjure_add_module(ui
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/ui/log_category.h
    SOURCES
        log_category.cpp
    PUBLIC_DEPS
        conjure::core
        conjure::assets
        conjure::platform
        conjure::text
)

conjure_forbid_dependency(conjure_ui
    conjure_ecs
    conjure_scene
    conjure_scripting
    conjure_physics
    conjure_renderer
    conjure_audio
)
