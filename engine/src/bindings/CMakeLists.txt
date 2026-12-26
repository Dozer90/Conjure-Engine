# conjure_bindings - the bindings-owned entries of the native scripting table, the counting thunks, the
# marshalling rules and the subsystem that fills the table before the handshake (docs/design/15_bindings.md).
# Depends publicly on scripting, scene, assets and engine; physics, audio and renderer (the camera group) compile
# in under their CONJURE_WITH_* options (the stubs cover a compiled-out group); the render and rendering groups
# (entries_render.cpp) are always built: without the renderer the render entry answers NOT_SUPPORTED itself and the
# rendering entries answer as without a renderer instance; modules, platform and ui (the game UI runtime the ui group
# drives) stay private. No configuration compiles those no-renderer branches today: CONJURE_WITH_RENDERER OFF also
# drops rhi, and with it the engine and this module (engine/src/rhi/CMakeLists.txt, engine/src/engine/CMakeLists.txt).

if(NOT CONJURE_WITH_SCRIPTING OR NOT TARGET conjure::scripting OR NOT TARGET conjure::engine)
    message(STATUS "bindings: scripting or engine is not available, module skipped")
    return()
endif()

set(CONJURE_BINDINGS_PUBLIC_HEADERS
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/bindings.h
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/bindings_error.h
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/bindings_subsystem.h
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/call_counters.h
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/log_category.h
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/marshal.h
    ${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/native_api_entries.h
)

set(CONJURE_BINDINGS_SOURCES
    bindings_error.cpp
    bindings_subsystem.cpp
    call_counters.cpp
    entries_asset.cpp
    entries_diagnostics.cpp
    entries_entity.cpp
    entries_game.cpp
    entries_input.cpp
    entries_modules.cpp
    entries_prefab.cpp
    entries_mesh.cpp
    entries_render.cpp
    entries_scene.cpp
    entries_spawn.cpp
    entries_time.cpp
    entries_transform.cpp
    entries_ui.cpp
    entry_support.h
    log_category.cpp
    marshal.cpp
    mesh_assignments.h
    native_api_fill.cpp
)

set(CONJURE_BINDINGS_PRIVATE_DEPS
    conjure::modules
    conjure::platform
    conjure::ui
)

# A compiled-out group keeps its stubs (15_bindings.md B3); the real entries exist only with the module.
if(CONJURE_WITH_PHYSICS AND TARGET conjure::physics)
    list(APPEND CONJURE_BINDINGS_SOURCES entries_physics.cpp)
    list(APPEND CONJURE_BINDINGS_PRIVATE_DEPS conjure::physics)
endif()
if(CONJURE_WITH_AUDIO AND TARGET conjure::audio)
    list(APPEND CONJURE_BINDINGS_SOURCES entries_audio.cpp)
    list(APPEND CONJURE_BINDINGS_PRIVATE_DEPS conjure::audio)
endif()
if(CONJURE_WITH_RENDERER AND TARGET conjure::renderer)
    list(APPEND CONJURE_BINDINGS_SOURCES entries_camera.cpp)
    list(APPEND CONJURE_BINDINGS_PRIVATE_DEPS conjure::renderer)
endif()

conjure_add_module(bindings
    PUBLIC_HEADERS
        ${CONJURE_BINDINGS_PUBLIC_HEADERS}
    SOURCES
        ${CONJURE_BINDINGS_SOURCES}
    PUBLIC_DEPS
        conjure::core
        conjure::ecs
        conjure::assets
        conjure::scene
        conjure::scripting
        conjure::engine
    PRIVATE_DEPS
        ${CONJURE_BINDINGS_PRIVATE_DEPS}
)

# The module ABI covers the public status enum, including the table that bindings_error.h expands.
set_property(TARGET conjure_bindings PROPERTY CONJURE_ABI_EXTRA_HEADERS
    "${PROJECT_SOURCE_DIR}/engine/include/conjure/bindings/bindings_error.inl"
)
