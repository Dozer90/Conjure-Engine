# conjure_editor_core, conjure_editor_kit and conjure_editor_ui (docs/design/04_editor.md 1.1, D1, D13, D28). All
# three are ordinary conjure_add_module() static libraries. editor_core holds everything the AI protocol and the
# headless mode need (commands, undo, protocol, dispatcher, play, picking, screenshots, headless runner, the editor
# application) and never includes ImGui or sockets in a public header; editor_kit is the widget kit every panel and
# module draws with (docs/design/04b_editor_widget_kit.md); editor_ui holds the Dear ImGui workspace, the panels, the
# property drawers and the ImGuizmo gizmos. Nothing here is built in
# Distribution: the root CMakeLists.txt forces CONJURE_BUILD_EDITOR off there and editor/CMakeLists.txt
# only reaches this directory when the option is on.

if(NOT CONJURE_BUILD_EDITOR)
    return()
endif()

#------------------------------------------------------------------------------
# conjure_editor_kit_hooks (docs/design/04b_editor_widget_kit.md 3.16.7, stock-item counter)
#------------------------------------------------------------------------------
# ImGui is built with IMGUI_ENABLE_TEST_ENGINE (third_party/CMakeLists.txt), so every link that holds ImGui's objects
# must define its four test-engine hooks: the editor, but also the engine and renderer tests, which link ImGui without
# the editor. The kit defines them in this small archive, which the ImGui target links as an interface dependency, so
# each of those links resolves them; they forward to the probe a test installs (kit/item_probe.h) and cost nothing
# otherwise. It needs only ImGui's headers, so it does not link ImGui back.
if(TARGET conjure_thirdparty_imgui)
    add_library(conjure_editor_kit_hooks STATIC kit/imgui_test_hooks.cpp kit/item_probe.h)
    add_library(conjure::editor_kit_hooks ALIAS conjure_editor_kit_hooks)
    target_include_directories(conjure_editor_kit_hooks
        PUBLIC
            "${PROJECT_SOURCE_DIR}/engine/include"
        PRIVATE
            "${PROJECT_SOURCE_DIR}/engine/src"
    )
    target_include_directories(conjure_editor_kit_hooks SYSTEM PRIVATE
        "$<TARGET_PROPERTY:conjure_thirdparty_imgui,INTERFACE_INCLUDE_DIRECTORIES>"
    )
    target_compile_definitions(conjure_editor_kit_hooks PRIVATE
        "$<TARGET_PROPERTY:conjure_thirdparty_imgui,INTERFACE_COMPILE_DEFINITIONS>"
    )
    target_link_libraries(conjure_editor_kit_hooks
        PUBLIC
            conjure::platform_defines
        PRIVATE
            conjure::warnings
            conjure::sanitizers
    )
    set_target_properties(conjure_editor_kit_hooks PROPERTIES
        FOLDER "Engine"
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    target_link_libraries(conjure_thirdparty_imgui INTERFACE conjure_editor_kit_hooks)
    source_group(TREE "${PROJECT_SOURCE_DIR}/engine" FILES kit/imgui_test_hooks.cpp kit/item_probe.h)
endif()

if(NOT TARGET conjure::engine)
    message(STATUS "editor: conjure::engine is not available, editor libraries skipped")
    return()
endif()

set(CONJURE_EDITOR_INCLUDE "${PROJECT_SOURCE_DIR}/engine/include/conjure/editor")

#------------------------------------------------------------------------------
# conjure_editor_core
#------------------------------------------------------------------------------
set(CONJURE_EDITOR_CORE_PUBLIC_HEADERS
    ${CONJURE_EDITOR_INCLUDE}/background_imports.h
    ${CONJURE_EDITOR_INCLUDE}/builtin_commands.h
    ${CONJURE_EDITOR_INCLUDE}/command_desc.h
    ${CONJURE_EDITOR_INCLUDE}/command_dispatcher.h
    ${CONJURE_EDITOR_INCLUDE}/command_registry.h
    ${CONJURE_EDITOR_INCLUDE}/console_buffer.h
    ${CONJURE_EDITOR_INCLUDE}/editor_application.h
    ${CONJURE_EDITOR_INCLUDE}/editor_camera.h
    ${CONJURE_EDITOR_INCLUDE}/editor_command.h
    ${CONJURE_EDITOR_INCLUDE}/editor_context.h
    ${CONJURE_EDITOR_INCLUDE}/editor_error.h
    ${CONJURE_EDITOR_INCLUDE}/editor_module_consumer.h
    ${CONJURE_EDITOR_INCLUDE}/editor_options.h
    ${CONJURE_EDITOR_INCLUDE}/editor_ui_host.h
    ${CONJURE_EDITOR_INCLUDE}/entity_ref.h
    ${CONJURE_EDITOR_INCLUDE}/event_broadcaster.h
    ${CONJURE_EDITOR_INCLUDE}/example_packs.h
    ${CONJURE_EDITOR_INCLUDE}/headless_runner.h
    ${CONJURE_EDITOR_INCLUDE}/kit_panel_desc.h
    ${CONJURE_EDITOR_INCLUDE}/log_category.h
    ${CONJURE_EDITOR_INCLUDE}/panel_desc.h
    ${CONJURE_EDITOR_INCLUDE}/persist_list.h
    ${CONJURE_EDITOR_INCLUDE}/picker.h
    ${CONJURE_EDITOR_INCLUDE}/play_controller.h
    ${CONJURE_EDITOR_INCLUDE}/play_edit_log.h
    ${CONJURE_EDITOR_INCLUDE}/project_trust.h
    ${CONJURE_EDITOR_INCLUDE}/reflection_path.h
    ${CONJURE_EDITOR_INCLUDE}/schema_validator.h
    ${CONJURE_EDITOR_INCLUDE}/scene_assets.h
    ${CONJURE_EDITOR_INCLUDE}/screenshot_service.h
    ${CONJURE_EDITOR_INCLUDE}/selection_set.h
    ${CONJURE_EDITOR_INCLUDE}/theme.h
    ${CONJURE_EDITOR_INCLUDE}/theme_library.h
    ${CONJURE_EDITOR_INCLUDE}/undo_stack.h
    ${CONJURE_EDITOR_INCLUDE}/user_settings.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/access_token.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/audit_log.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/line_splitter.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/loopback_transport.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/protocol_message.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/protocol_server.h
    ${CONJURE_EDITOR_INCLUDE}/protocol/protocol_transport.h
)

set(CONJURE_EDITOR_CORE_SOURCES
    core/background_imports.cpp
    core/box_precision.cpp
    core/box_precision.h
    core/box_select.cpp
    core/box_select.h
    core/builtin_commands.cpp
    core/builtin_theme_data.h
    core/command_dispatcher.cpp
    core/command_registry.cpp
    core/component_access.cpp
    core/component_access.h
    core/document_scripts.h
    core/console_buffer.cpp
    core/editor_application.cpp
    core/opening.cpp
    core/opening.h
    core/project_rename.h
    core/prefab_changes.cpp
    core/prefab_changes.h
    core/property_display.h
    core/prefab_follow.cpp
    core/prefab_follow.h
    core/prefab_view.cpp
    core/prefab_view.h
    core/project_rename.cpp
    core/editor_camera.cpp
    core/editor_command.cpp
    core/editor_context.cpp
    core/editor_error.cpp
    core/editor_module_consumer.cpp
    core/editor_options.cpp
    core/export_log.cpp
    core/export_note.cpp
    core/editor_ui_host.cpp
    core/entity_ref.cpp
    core/event_broadcaster.cpp
    core/headless_runner.cpp
    core/log_category.cpp
    core/object_shapes.cpp
    core/object_shapes.h
    core/overlay_shapes.cpp
    core/overlay_shapes.h
    core/persist_list.cpp
    core/picker.cpp
    core/play_controller.cpp
    core/play_placement.cpp
    core/play_placement.h
    core/project_lists.cpp
    core/project_lists.h
    core/example_packs.cpp
    core/example_store.cpp
    core/example_store.h
    core/example_transfer.cpp
    core/example_transfer.h
    core/starter_content.cpp
    core/starter_content.h
    core/play_edit_log.cpp
    core/project_trust.cpp
    core/property_help.cpp
    core/import_facts.h
    core/import_help.h
    core/property_help.h
    core/property_help_texts.h
    core/reflection_path.cpp
    core/scene_assets.cpp
    core/scene_view.cpp
    core/scene_view.h
    core/scene_view_items.cpp
    core/scene_view_items.h
    core/view_placement.cpp
    core/view_placement.h
    core/schema_validator.cpp
    core/screenshot_service.cpp
    core/script_build.cpp
    core/script_build.h
    core/script_move.cpp
    core/script_move.h
    core/script_source.h
    core/selection_set.cpp
    core/theme.cpp
    core/theme_colour_math.cpp
    core/theme_colour_math.h
    core/theme_library.cpp
    core/asset_move_files.cpp
    core/asset_move_files.h
    core/path_text.h
    core/message_target.cpp
    core/scene_autosave.cpp
    core/scene_autosave.h
    core/undo_payload_store.cpp
    core/undo_payload_store.h
    core/undo_stack.cpp
    core/user_paths.cpp
    core/user_paths.h
    core/game_shapes.cpp
    core/game_shapes.h
    core/sprite_choices.cpp
    core/sprite_choices.h
    core/user_settings.cpp
    core/view_range.cpp
    core/view_range.h
    core/object_commands.cpp
    core/object_commands.h
    core/object_placement.cpp
    core/object_text.cpp
    core/object_text.h
    core/commands/asset_undo_files.cpp
    core/commands/asset_undo_files.h
    core/commands/command_support.cpp
    core/commands/command_support.h
    core/commands/asset_duplicate.cpp
    core/commands/asset_duplicate.h
    core/commands/asset_duplicate_files.cpp
    core/commands/asset_duplicate_plan.cpp
    core/commands/asset_move.cpp
    core/commands/asset_move.h
    core/commands/asset_resolution.h
    core/commands/asset_resolution_plan.cpp
    core/commands/asset_resolution_edits.cpp
    core/commands/asset_resolution_files.cpp
    core/commands/asset_resolution.cpp
    core/commands/asset_usage.cpp
    core/commands/asset_usage.h
    core/commands/asset_move_paths.cpp
    core/commands/commands_asset.cpp
    core/commands/material_edit.cpp
    core/commands/material_edit.h
    core/commands/commands_component.cpp
    core/commands/commands_console.cpp
    core/commands/commands_editor.cpp
    core/commands/commands_entity.cpp
    core/commands/commands_game_ui.cpp
    core/commands/commands_history.cpp
    core/commands/commands_input.cpp
    core/commands/commands_modules.cpp
    core/commands/commands_physics.cpp
    core/commands/commands_play.cpp
    core/commands/commands_prefab.cpp
    core/commands/model_base.cpp
    core/commands/model_base.h
    core/commands/model_merge.cpp
    core/commands/prefab_draft.h
    core/commands/prefab_files.cpp
    core/commands/prefab_files.h
    core/commands/commands_profiler.cpp
    core/commands/commands_project.cpp
    core/commands/commands_reflection.cpp
    core/commands/commands_render.cpp
    core/commands/commands_scene.cpp
    core/commands/commands_script.cpp
    core/commands/commands_selection.cpp
    core/commands/commands_session.cpp
    core/commands/commands_theme.cpp
    core/commands/commands_view.cpp
    core/commands/script_files.cpp
    core/commands/script_files.h
    core/commands/starting_objects.cpp
    core/commands/starting_objects.h
    core/game_ui/game_ui_codegen.cpp
    core/game_ui/game_ui_codegen.h
    core/net/socket.h
    core/protocol/access_token.cpp
    core/protocol/audit_log.cpp
    core/protocol/line_splitter.cpp
    core/protocol/loopback_transport.cpp
    core/protocol/protocol_message.cpp
    core/protocol/protocol_server.cpp
    core/protocol/protocol_transport.cpp
    core/protocol/stdio_transport.cpp
    core/protocol/stdio_transport.h
    core/protocol/tcp_transport.cpp
    core/protocol/tcp_transport.h
)

# The two platform-specific file pairs of the module, selected here so that no other file needs an #ifdef: the
# socket layer (04_editor.md 3.12) and the per-user state folder that holds the project trust store (D27).
if(WIN32)
    list(APPEND CONJURE_EDITOR_CORE_SOURCES core/net/socket_win32.cpp core/user_paths_windows.cpp)
else()
    list(APPEND CONJURE_EDITOR_CORE_SOURCES core/net/socket_posix.cpp core/user_paths_posix.cpp)
endif()

set(CONJURE_EDITOR_CORE_PRIVATE_DEPS "")
if(CONJURE_WITH_RENDERER AND TARGET conjure::renderer)
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEPS conjure::renderer conjure::rhi)
    list(APPEND CONJURE_EDITOR_CORE_SOURCES core/commands/model_prefab.cpp)
endif()
if(CONJURE_WITH_PHYSICS AND TARGET conjure::physics)
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEPS conjure::physics)
endif()
if(CONJURE_WITH_SCRIPTING AND TARGET conjure::scripting)
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEPS conjure::scripting)
endif()
# play_controller holds and ends the game's sound (04_editor.md 3.7).
if(CONJURE_WITH_AUDIO AND TARGET conjure::audio)
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEPS conjure::audio)
endif()
# The bindings module precedes the editor in CONJURE_ENGINE_MODULES: when it exists, editor_application adds
# bindings::scripting_bindings_subsystem before initialise() (04_editor.md 3.1, startup step 16), the way
# runtime/CMakeLists.txt does with CONJURE_RUNTIME_WITH_BINDINGS.
set(CONJURE_EDITOR_CORE_PRIVATE_DEFINES "")
if(TARGET conjure::bindings)
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEPS conjure::bindings)
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEFINES CONJURE_EDITOR_WITH_BINDINGS=1)
endif()
if(WIN32)
    # ws2_32: the socket layer. shell32, ole32 and uuid: SHGetKnownFolderPath, CoTaskMemFree and the known-folder
    # identifiers of core/user_paths_windows.cpp.
    list(APPEND CONJURE_EDITOR_CORE_PRIVATE_DEPS ws2_32 shell32 ole32 uuid)
endif()

conjure_add_module(editor_core
    PUBLIC_HEADERS
        ${CONJURE_EDITOR_CORE_PUBLIC_HEADERS}
    SOURCES
        ${CONJURE_EDITOR_CORE_SOURCES}
    PUBLIC_DEPS
        conjure::core
        conjure::ecs
        conjure::platform
        conjure::assets
        conjure::scene
        conjure::modules
        conjure::engine
    PRIVATE_DEPS
        conjure::ui
        ${CONJURE_EDITOR_CORE_PRIVATE_DEPS}
    PRIVATE_DEFINES
        ${CONJURE_EDITOR_CORE_PRIVATE_DEFINES}
)

# A unity build compiles these sources alone: they include <windows.h> (see
# conjure_apply_build_speed_options).
set_source_files_properties(
    core/net/socket_win32.cpp core/user_paths_windows.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

# So is this one: display_text.h declares conjure::editor::ui, which would hide conjure::ui, the game UI module, from
# the ui:: names of the sources behind it.
set_source_files_properties(core/commands/commands_component.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

# script.create (core/commands/commands_script.cpp) writes a script from Scripts/Behaviour.cs.template or
# Scripts/Empty.cs.template under managed/Conjure.Templates, the one copy of each, after substituting {NAMESPACE} and
# {NAME}. The .template extension keeps those two out of every **/*.cs glob, and they sit outside Game/, whose files
# tests copy into a project. This generated header embeds each file as a raw string literal, the pattern of
# managed_build.targets (engine/src/engine/CMakeLists.txt, which also embeds Game/Game.csproj). Editing a file re-runs
# the configure; the header is rewritten only when a text changes. It exists in every configuration, since
# script.create does without scripting and without the managed build. The texts hold ';', so they stay quoted.
set(editorTemplateConstants BEHAVIOUR_SCRIPT_TEMPLATE EMPTY_SCRIPT_TEMPLATE)
set(editorTemplateFile_BEHAVIOUR_SCRIPT_TEMPLATE "managed/Conjure.Templates/Scripts/Behaviour.cs.template")
set(editorTemplateFile_EMPTY_SCRIPT_TEMPLATE "managed/Conjure.Templates/Scripts/Empty.cs.template")
set(editorGeneratedSourceDirectory "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(editorTemplatesHeader "#pragma once\n\n")
string(APPEND editorTemplatesHeader
    "// Generated by engine/src/editor/CMakeLists.txt from managed/Conjure.Templates. Do not edit.\n\n"
    "#include <string_view>\n\n"
    "namespace conjure::editor::detail {\n"
)
foreach(editorTemplateConstant IN LISTS editorTemplateConstants)
    set(editorTemplateRelative "${editorTemplateFile_${editorTemplateConstant}}")
    set(editorTemplateFile "${PROJECT_SOURCE_DIR}/${editorTemplateRelative}")
    set(editorTemplateVariable "CONJURE_EDITOR_${editorTemplateConstant}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${editorTemplateFile}")
    file(READ "${editorTemplateFile}" ${editorTemplateVariable})
    string(FIND "${${editorTemplateVariable}}" ")conjure_template\"" editorTemplateDelimiter)
    if(NOT editorTemplateDelimiter EQUAL -1)
        message(FATAL_ERROR "editor: ${editorTemplateFile} holds the raw string delimiter of its generated header")
    endif()
    # MSVC refuses a single string literal longer than 16380 single-byte characters (C2026); the check keeps a margin.
    string(LENGTH "${${editorTemplateVariable}}" editorTemplateLength)
    if(editorTemplateLength GREATER 16000)
        message(FATAL_ERROR
            "editor: ${editorTemplateFile} is ${editorTemplateLength} bytes, more than the 16000 its generated "
            "header may embed (MSVC refuses a string literal above 16380 characters, C2026)"
        )
    endif()
    string(APPEND editorTemplatesHeader
        "    // ${editorTemplateRelative}\n"
        "    inline constexpr std::string_view ${editorTemplateConstant} =\n"
        "      R\"conjure_template(@${editorTemplateVariable}@)conjure_template\";\n"
    )
endforeach()
string(APPEND editorTemplatesHeader "}\n")
file(CONFIGURE
    OUTPUT "${editorGeneratedSourceDirectory}/editor/script_templates.h"
    CONTENT "${editorTemplatesHeader}"
    @ONLY
    NEWLINE_STYLE UNIX
)
target_include_directories(conjure_editor_core PRIVATE "${editorGeneratedSourceDirectory}")

# Example downloads are editor-only. The WinHTTP backend includes OS headers in its own translation unit.
if(WIN32)
    set(exampleWindows "${PROJECT_SOURCE_DIR}/engine/src/platform/example_transfer_windows.cpp")
    target_sources(conjure_editor_core PRIVATE "${exampleWindows}")
    set_source_files_properties("${exampleWindows}" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    target_link_libraries(conjure_editor_core PRIVATE winhttp)
else()
    target_sources(conjure_editor_core PRIVATE core/example_transfer_posix.cpp)
    if(APPLE)
        target_compile_definitions(conjure_editor_core PRIVATE CONJURE_EXAMPLE_CURL="libcurl.4.dylib")
    else()
        target_compile_definitions(conjure_editor_core PRIVATE CONJURE_EXAMPLE_CURL="libcurl.so.4")
    endif()
endif()

# Starter content is editor data, outside engine://. Headless project.create and the editor tests use it too.
set(editorStarterDir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/starter")
if(CMAKE_CONFIGURATION_TYPES)
    set(editorStarterDir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/starter")
endif()
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(CONJURE_EXAMPLE_TAG "" CACHE STRING "Release tag for example downloads (empty to use local archives)")
add_custom_target(conjure_editor_starter
    COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${PROJECT_SOURCE_DIR}/editor/starter" "${editorStarterDir}"
    COMMAND Python3::Interpreter -I -B "${PROJECT_SOURCE_DIR}/tools/make_examples.py"
        --output "${editorStarterDir}/../examples" "--tag=${CONJURE_EXAMPLE_TAG}"
    VERBATIM
)
add_dependencies(conjure_editor_core conjure_editor_starter)

# project.export publishes Conjure.Bootstrap from the engine's own sources (follow-up FU-PDB): an editor run from a
# build tree finds the project where this configure found it (editor_context::bootstrap_project()). Without scripting
# the definition is absent; then, and where the file is gone (an installed editor), project.export copies the prebuilt
# SDK of the managed/ folder beside the editor instead (owner decision OWN-INSTALL, managed/CMakeLists.txt target
# conjure_managed_sdk_export) and refuses an export that asks for managed code when there is none
# (commands_project.cpp). A tree whose binaries ship (CONJURE_TRIM_BUILD_PATHS, ticket #101) builds the installed
# editor: it gets no definition, so the editor names no path of the machine that built it.
if(CONJURE_WITH_SCRIPTING AND TARGET conjure::scripting AND NOT CONJURE_TRIM_BUILD_PATHS)
    set(editorBootstrapProject "${PROJECT_SOURCE_DIR}/managed/Conjure.Bootstrap/Conjure.Bootstrap.csproj")
    target_compile_definitions(conjure_editor_core PRIVATE
        CONJURE_EDITOR_BOOTSTRAP_PROJECT="$<PATH:CMAKE_PATH,NORMALIZE,${editorBootstrapProject}>"
    )
endif()

# The player of an MSVC build with scripting needs nethost.dll beside conjure_shared, which imports it when it loads
# (engine/src/scripting/CMakeLists.txt links the nethost import library there): an installed editor's player/ folder
# without it holds no player (support::player_entries(), core/commands/command_support.cpp, ticket #101).
if(TARGET conjure_scripting_nethost_shared)
    target_compile_definitions(conjure_editor_core PRIVATE CONJURE_PLAYER_LOADS_NETHOST_DLL=1)
endif()

# The built-in themes (docs/design/04_editor.md 3.15) are data files in core/themes/, the one copy of their values.
# At build time core/themes/embed_builtin_themes.cmake turns them into builtin_theme_data.cpp in the build tree
# (core/builtin_theme_data.h), so editing a theme file rebuilds the embedded copy and nothing can go stale. Midnight
# comes first: the other built-ins fall back to it. The generated file joins the target outside conjure_add_module,
# whose source_group(TREE) takes only files below engine/.
set(CONJURE_EDITOR_THEME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/core/themes")
set(CONJURE_EDITOR_THEME_FILES
    ${CONJURE_EDITOR_THEME_DIR}/midnight.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/autumn.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/deep-ocean.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/aurora.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/synthwave.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/high-contrast.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/emerald.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/citrine.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/amethyst.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/ruby.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/tangerine.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/teal.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/rose.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/sky.conjure-theme.json
    ${CONJURE_EDITOR_THEME_DIR}/graphite.conjure-theme.json
)
set(CONJURE_EDITOR_THEME_SCRIPT "${CONJURE_EDITOR_THEME_DIR}/embed_builtin_themes.cmake")
set(CONJURE_EDITOR_THEME_DATA "${CMAKE_CURRENT_BINARY_DIR}/generated/builtin_theme_data.cpp")
string(REPLACE ";" "|" editorThemeFileArgument "${CONJURE_EDITOR_THEME_FILES}")
add_custom_command(
    OUTPUT "${CONJURE_EDITOR_THEME_DATA}"
    COMMAND "${CMAKE_COMMAND}"
        -D "CONJURE_THEME_FILES=${editorThemeFileArgument}"
        -D "CONJURE_THEME_OUTPUT=${CONJURE_EDITOR_THEME_DATA}"
        -P "${CONJURE_EDITOR_THEME_SCRIPT}"
    DEPENDS ${CONJURE_EDITOR_THEME_FILES} "${CONJURE_EDITOR_THEME_SCRIPT}"
    COMMENT "editor: embedding the built-in themes"
    VERBATIM
)
target_sources(conjure_editor_core PRIVATE "${CONJURE_EDITOR_THEME_DATA}" ${CONJURE_EDITOR_THEME_FILES})
source_group("Generated" FILES "${CONJURE_EDITOR_THEME_DATA}")
source_group("Source Files/editor/core/themes" FILES ${CONJURE_EDITOR_THEME_FILES})

#------------------------------------------------------------------------------
# conjure_editor_kit (docs/design/04b_editor_widget_kit.md, 04_editor.md D28)
#------------------------------------------------------------------------------
# The widget kit: tokens, typography, icons, the painter, widget_scope, the pure layout core, the frame record and the
# stock style. It depends on conjure_editor_core for the theme and privately on ImGui and on conjure_ui (its row_layout
# places slots with the game UI's arrange_axis), never on editor_context; it is whole-archived into conjure_shared like
# every engine library, so the editor and every module share one kit.
set(CONJURE_EDITOR_KIT_PUBLIC_HEADERS
    ${CONJURE_EDITOR_INCLUDE}/kit/catalogue.h
    ${CONJURE_EDITOR_INCLUDE}/kit/colour_picker.h
    ${CONJURE_EDITOR_INCLUDE}/kit/containers.h
    ${CONJURE_EDITOR_INCLUDE}/kit/controls.h
    ${CONJURE_EDITOR_INCLUDE}/kit/fields.h
    ${CONJURE_EDITOR_INCLUDE}/kit/icons.h
    ${CONJURE_EDITOR_INCLUDE}/kit/input.h
    ${CONJURE_EDITOR_INCLUDE}/kit/kit.h
    ${CONJURE_EDITOR_INCLUDE}/kit/kit_context.h
    ${CONJURE_EDITOR_INCLUDE}/kit/layout.h
    ${CONJURE_EDITOR_INCLUDE}/kit/paint.h
    ${CONJURE_EDITOR_INCLUDE}/kit/popups.h
    ${CONJURE_EDITOR_INCLUDE}/kit/record.h
    ${CONJURE_EDITOR_INCLUDE}/kit/tokens.h
    ${CONJURE_EDITOR_INCLUDE}/kit/views.h
    ${CONJURE_EDITOR_INCLUDE}/kit/widget.h
)

set(CONJURE_EDITOR_KIT_SOURCES
    kit/builtin_icon_data.h
    kit/catalogue.cpp
    kit/choice_menu.h
    kit/colour_forms.cpp
    kit/colour_forms.h
    kit/colour_picker.cpp
    kit/containers.cpp
    kit/controls.cpp
    kit/edit_session.cpp
    kit/edit_session.h
    kit/fields.cpp
    kit/gradient_stops.cpp
    kit/grid_view.cpp
    kit/icon_fill.cpp
    kit/icon_fill.h
    kit/icon_svg.cpp
    kit/icons.cpp
    kit/input.cpp
    kit/kit_context.cpp
    kit/layout.cpp
    kit/list_view.cpp
    kit/number_math.cpp
    kit/number_math.h
    kit/paint.cpp
    kit/popups.cpp
    kit/prompt_box.cpp
    kit/record.cpp
    kit/shaded_line.cpp
    kit/shaded_line.h
    kit/stock_style.cpp
    kit/split_view.cpp
    kit/table_view.cpp
    kit/tokens.cpp
    kit/tree_view.cpp
    kit/typography.h
    kit/action_list.h
    kit/view_frame.cpp
    kit/tile_drop.h
    kit/view_frame.h
    kit/views.cpp
    kit/widget.cpp
    kit/widget_look.cpp
    kit/widget_look.h
    kit/wordmark.cpp
    kit/wordmark.h
)

# The typography of the type roles and the code ligatures (3.16.2); typography.h is its contract with the core.
# The OpenType reader and the font check they use are conjure_text's (docs/design/19_ui_system.md 3.1).
set(CONJURE_EDITOR_KIT_TEXT_SOURCES
    kit/text/accents.cpp
    kit/text/accents.h
    kit/text/added_glyphs.cpp
    kit/text/added_glyphs.h
    kit/text/baked_characters.h
    kit/text/code_ligatures.cpp
    kit/text/code_ligatures.h
    kit/text/font_loader.cpp
    kit/text/font_loader.h
    kit/text/glyph_substitution.cpp
    kit/text/glyph_substitution.h
    kit/text/imgui_stb.h
    kit/text/latin_characters.h
    kit/text/ligature_atlas.cpp
    kit/text/ligature_atlas.h
    kit/text/shaped_run_cache.cpp
    kit/text/shaped_run_cache.h
    kit/typography.cpp
)

conjure_add_module(editor_kit
    PUBLIC_HEADERS
        ${CONJURE_EDITOR_KIT_PUBLIC_HEADERS}
    SOURCES
        ${CONJURE_EDITOR_KIT_SOURCES}
        ${CONJURE_EDITOR_KIT_TEXT_SOURCES}
    PUBLIC_DEPS
        conjure::editor_core
        conjure::text
    PRIVATE_DEPS
        conjure::ui
        conjure::thirdparty::imgui
        conjure::editor_kit_hooks
)

# With GCC a unity build compiles these sources alone: each defines a class with a member whose type is in the file's
# anonymous namespace, which GCC reports (-Wsubobject-linkage) once the source is part of a unity source (see
# conjure_apply_build_speed_options).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set_source_files_properties(
        kit/icons.cpp kit/text/added_glyphs.cpp
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
    )
endif()

# The built-in icons (3.16.6) are SVG files in kit/icons/, the one copy of them: kit/icons/embed_builtin_icons.cmake
# embeds them at build time into builtin_icon_data.cpp (kit/builtin_icon_data.h), as the built-in themes are embedded.
set(CONJURE_EDITOR_ICON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/kit/icons")
set(CONJURE_EDITOR_ICON_FILES
    ${CONJURE_EDITOR_ICON_DIR}/action.add.svg
    ${CONJURE_EDITOR_ICON_DIR}/action.more.svg
    ${CONJURE_EDITOR_ICON_DIR}/action.remove.svg
    ${CONJURE_EDITOR_ICON_DIR}/asset.file.svg
    ${CONJURE_EDITOR_ICON_DIR}/asset.folder.empty.svg
    ${CONJURE_EDITOR_ICON_DIR}/asset.folder.svg
    ${CONJURE_EDITOR_ICON_DIR}/asset.problem.svg
    ${CONJURE_EDITOR_ICON_DIR}/brand.flame.svg
    ${CONJURE_EDITOR_ICON_DIR}/brand.mark.svg
    ${CONJURE_EDITOR_ICON_DIR}/brand.wordmark.svg
    ${CONJURE_EDITOR_ICON_DIR}/check.tick.svg
    ${CONJURE_EDITOR_ICON_DIR}/chevron.down.svg
    ${CONJURE_EDITOR_ICON_DIR}/component.script.svg
    ${CONJURE_EDITOR_ICON_DIR}/component.sprite.svg
    ${CONJURE_EDITOR_ICON_DIR}/component.transform.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.camera.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.light.directional.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.light.point.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.light.skylight.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.light.spot.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.group.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.prefab.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.scene.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.script.svg
    ${CONJURE_EDITOR_ICON_DIR}/history.redo.svg
    ${CONJURE_EDITOR_ICON_DIR}/history.undo.svg
    ${CONJURE_EDITOR_ICON_DIR}/persist.pin.outline.svg
    ${CONJURE_EDITOR_ICON_DIR}/persist.pin.svg
    ${CONJURE_EDITOR_ICON_DIR}/play.pause.svg
    ${CONJURE_EDITOR_ICON_DIR}/play.play.svg
    ${CONJURE_EDITOR_ICON_DIR}/play.step.svg
    ${CONJURE_EDITOR_ICON_DIR}/play.stop.svg
    ${CONJURE_EDITOR_ICON_DIR}/search.svg
    ${CONJURE_EDITOR_ICON_DIR}/snap.grid.svg
    ${CONJURE_EDITOR_ICON_DIR}/snap.magnet.svg
    ${CONJURE_EDITOR_ICON_DIR}/space.global.svg
    ${CONJURE_EDITOR_ICON_DIR}/space.local.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.environment.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.file.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.folder.empty.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.folder.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.font.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.material.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.model.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.music.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.prefab.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.scene.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.script.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.sound.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.texture.svg
    ${CONJURE_EDITOR_ICON_DIR}/tile.ui.svg
    ${CONJURE_EDITOR_ICON_DIR}/tool.move.svg
    ${CONJURE_EDITOR_ICON_DIR}/tool.rect.svg
    ${CONJURE_EDITOR_ICON_DIR}/tool.rotate.svg
    ${CONJURE_EDITOR_ICON_DIR}/tool.scale.svg
    ${CONJURE_EDITOR_ICON_DIR}/tool.select.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.bounds.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.fly_speed.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.focus.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.gizmos.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.grid.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.icons.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.info.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.orthographic.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.physics.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.shading.svg
    ${CONJURE_EDITOR_ICON_DIR}/view.shading.occlusion.svg
    ${CONJURE_EDITOR_ICON_DIR}/window.close.svg
    ${CONJURE_EDITOR_ICON_DIR}/window.maximise.svg
    ${CONJURE_EDITOR_ICON_DIR}/window.minimise.svg
    ${CONJURE_EDITOR_ICON_DIR}/entity.particles.svg
)
set(CONJURE_EDITOR_ICON_SCRIPT "${CONJURE_EDITOR_ICON_DIR}/embed_builtin_icons.cmake")
set(CONJURE_EDITOR_ICON_DATA "${CMAKE_CURRENT_BINARY_DIR}/generated/builtin_icon_data.cpp")
# File names only, as the folder is the same for all: one path per icon made the command too long for Windows.
set(editorIconNames "${CONJURE_EDITOR_ICON_FILES}")
list(TRANSFORM editorIconNames REPLACE "^.*/" "")
string(REPLACE ";" "|" editorIconFileArgument "${editorIconNames}")
add_custom_command(
    OUTPUT "${CONJURE_EDITOR_ICON_DATA}"
    COMMAND "${CMAKE_COMMAND}"
        -D "CONJURE_ICON_DIR=${CONJURE_EDITOR_ICON_DIR}"
        -D "CONJURE_ICON_FILES=${editorIconFileArgument}"
        -D "CONJURE_ICON_OUTPUT=${CONJURE_EDITOR_ICON_DATA}"
        -P "${CONJURE_EDITOR_ICON_SCRIPT}"
    DEPENDS ${CONJURE_EDITOR_ICON_FILES} "${CONJURE_EDITOR_ICON_SCRIPT}"
    COMMENT "editor: embedding the widget kit's built-in icons"
    VERBATIM
)
target_sources(conjure_editor_kit PRIVATE "${CONJURE_EDITOR_ICON_DATA}" ${CONJURE_EDITOR_ICON_FILES})
source_group("Generated" FILES "${CONJURE_EDITOR_ICON_DATA}")
source_group("Source Files/editor/kit/icons" FILES ${CONJURE_EDITOR_ICON_FILES})

#------------------------------------------------------------------------------
# conjure_editor_ui
#------------------------------------------------------------------------------
if(NOT TARGET conjure::thirdparty::imgui)
    message(STATUS "editor: Dear ImGui is not available, conjure_editor_ui skipped")
    return()
endif()

set(CONJURE_EDITOR_UI_PUBLIC_HEADERS
    ${CONJURE_EDITOR_INCLUDE}/ui/editor_icon.h
    ${CONJURE_EDITOR_INCLUDE}/ui/editor_layer.h
    ${CONJURE_EDITOR_INCLUDE}/ui/editor_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/editor_workspace.h
    ${CONJURE_EDITOR_INCLUDE}/ui/gizmo_controller.h
    ${CONJURE_EDITOR_INCLUDE}/ui/hierarchy_cache.h
    ${CONJURE_EDITOR_INCLUDE}/ui/imgui_frame_scope.h
    ${CONJURE_EDITOR_INCLUDE}/ui/prompt.h
    ${CONJURE_EDITOR_INCLUDE}/ui/property_drawer.h
    ${CONJURE_EDITOR_INCLUDE}/ui/start_screen.h
    ${CONJURE_EDITOR_INCLUDE}/ui/status_bar.h
    ${CONJURE_EDITOR_INCLUDE}/ui/theme_applier.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/ai_session_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/asset_browser_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/asset_properties_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/console_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/export_dialog.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/game_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/hierarchy_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/history_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/inspector_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/persist_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/preferences_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/profiler_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/project_settings_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/theme_editor_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/toolbar_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/viewport_panel.h
    ${CONJURE_EDITOR_INCLUDE}/ui/panels/widget_gallery_panel.h
)

set(CONJURE_EDITOR_UI_SOURCES
    ui/display_text.h
    ui/path_text.h
    ui/editor_icon.cpp
    ui/editor_icon_data.cpp     # generated by tools/generate_brand_icons.py
    ui/editor_icon_data.h
    ui/editor_layer.cpp
    ui/splash.cpp
    ui/splash.h
    ui/splash_picture.cpp
    ui/editor_panel.cpp
    ui/editor_workspace.cpp
    ui/editor_workspace_layout.cpp
    ui/own_layouts.h
    ui/own_layouts.cpp
    ui/editor_workspace_menus.cpp
    ui/folder_picker.cpp
    ui/folder_picker.h
    ui/include_files.cpp
    ui/include_files.h
    ui/example_projects.cpp
    ui/example_projects.h
    ui/new_project_form.cpp
    ui/new_project_form.h
    ui/editor_workspace_script_menus.cpp
    ui/script_attachment.h
    ui/material_drop.cpp
    ui/material_drop.h
    ui/gizmo_controller.cpp
    ui/rotate_rings.cpp
    ui/rotate_rings.h
    ui/handle_view.h
    ui/scale_handles.cpp
    ui/scale_handles.h
    ui/scale_lock.cpp
    ui/scale_lock.h
    ui/light_handles.cpp
    ui/light_handles.h
    ui/volume_overlay.cpp
    ui/volume_overlay.h
    ui/hierarchy_cache.cpp
    ui/imgui_frame_scope.cpp
    ui/module_compat.cpp
    ui/module_compat.h
    ui/project_flow.cpp
    ui/project_flow.h
    ui/project_icon.cpp
    ui/project_icon.h
    ui/prompt.cpp
    ui/copy_changes_window.cpp
    ui/copy_changes_window.h
    ui/prefab_screen.cpp
    ui/prefab_screen.h
    ui/property_drawer.cpp
    ui/property_edit.h
    ui/skylight_rows.cpp
    ui/skylight_rows.h
    ui/component_values.h
    ui/component_values.cpp
    ui/object_clipboard.cpp
    ui/object_clipboard.h
    ui/sprite_rows.cpp
    ui/sprite_rows.h
    ui/volume_rows.cpp
    ui/volume_rows.h
    ui/scene_overlays.cpp
    ui/scene_overlays.h
    ui/asset_picker.cpp
    ui/asset_picker.h
    ui/asset_pictures.cpp
    ui/asset_pictures.h
    ui/clip_kinds.cpp
    ui/clip_kinds.h
    ui/copy_name_menu.cpp
    ui/copy_name_menu.h
    ui/cooked_files.cpp
    ui/cooked_files.h
    ui/scene_picture.cpp
    ui/scene_picture.h
    ui/box_selection_cards.cpp
    ui/box_selection_cards.h
    ui/safe_mode_bar.cpp
    ui/safe_mode_bar.h
    ui/settings_window.cpp
    ui/settings_window.h
    ui/start_screen.cpp
    ui/status_bar.cpp
    ui/theme_applier.cpp
    ui/ui_common.cpp
    ui/ui_common.h
    ui/ui_forms.cpp
    ui/ui_forms.h
    ui/panels/ai_session_panel.cpp
    ui/panels/session_actions.cpp
    ui/panels/session_actions.h
    ui/panels/session_view.cpp
    ui/panels/session_view.h
    ui/panels/asset_browser_panel.cpp
    ui/panels/asset_properties_panel.cpp
    ui/panels/material_properties.cpp
    ui/panels/material_properties.h
    ui/panels/import_changes.cpp
    ui/panels/import_changes.h
    ui/panels/model_preview.cpp
    ui/panels/model_preview.h
    ui/panels/model_tab.cpp
    ui/panels/model_tab.h
    ui/panels/picture_tab.cpp
    ui/panels/picture_tab.h
    ui/panels/sound_preview.cpp
    ui/panels/sound_preview.h
    ui/panels/sound_tab.cpp
    ui/panels/sound_tab.h
    ui/panels/picture_view.h
    ui/panels/sprite_sheet_window.cpp
    ui/panels/sprite_sheet_window.h
    ui/panels/asset_drop.cpp
    ui/panels/asset_folders.cpp
    ui/panels/asset_parts.cpp
    ui/panels/asset_parts.h
    ui/panels/asset_placement.cpp
    ui/panels/asset_placement.h
    ui/panels/entity_menu.cpp
    ui/panels/entity_menu.h
    ui/panels/asset_drop.h
    ui/panels/asset_tile.h
    ui/panels/console_panel.cpp
    ui/panels/export_dialog.cpp
    ui/panels/game_panel.cpp
    ui/panels/game_preview_menu.cpp
    ui/panels/game_preview_menu.h
    ui/panels/hierarchy_panel.cpp
    ui/panels/history_panel.cpp
    ui/panels/priority_list.cpp
    ui/panels/priority_list.h
    ui/panels/priority_order.cpp
    ui/panels/priority_order.h
    ui/panels/inspector_panel.cpp
    ui/panels/inspector_selection.h
    ui/panels/inspector_selection.cpp
    ui/panels/persist_panel.cpp
    ui/panels/preferences_panel.cpp
    ui/panels/profiler_panel.cpp
    ui/panels/project_list_sections.cpp
    ui/panels/project_list_sections.h
    ui/panels/project_settings_panel.cpp
    ui/panels/script_rows.cpp
    ui/panels/script_rows.h
    ui/panels/theme_editor_panel.cpp
    ui/panels/toolbar_panel.cpp
    ui/panels/viewport_panel.cpp
    ui/panels/widget_gallery_panel.cpp
)

# The bundled fonts (third_party/CMakeLists.txt) are data the font loader reads from <executable>/fonts; linking
# their interface target installs them before anything that links the editor's UI.
set(CONJURE_EDITOR_UI_PRIVATE_DEPS conjure::thirdparty::imgui conjure::thirdparty::editor_fonts)
set(CONJURE_EDITOR_UI_PRIVATE_DEFINES "")
# The card's CPU rasteriser owns its static copy of stb_truetype, independent of ImGui.
list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEPS conjure::thirdparty::stb)
set_source_files_properties(ui/splash_picture.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
if(WIN32 AND CONJURE_PLATFORM_GLFW)
    list(APPEND CONJURE_EDITOR_UI_SOURCES ui/splash_windows.cpp)
    list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEPS user32 gdi32)
    list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEFINES CONJURE_EDITOR_STARTUP_WINDOW=1)
    set_source_files_properties(ui/splash_windows.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CONJURE_PLATFORM_GLFW)
    # Use the same X11 development headers as GLFW. Keep the libraries optional at run time.
    list(APPEND CONJURE_EDITOR_UI_SOURCES ui/splash_linux.cpp)
    list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEFINES CONJURE_EDITOR_STARTUP_WINDOW=1 CONJURE_EDITOR_X11_CARD=1)
    set_source_files_properties(ui/splash_linux.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
endif()
if(CONJURE_WITH_RENDERER AND TARGET conjure::renderer)
    list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEPS conjure::renderer)
    if(CONJURE_WITH_PHYSICS AND TARGET conjure::physics)
        list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEPS conjure::physics)
    endif()
endif()
# The Assets panel reads the cooked headers. Sound tabs scan imported clips and play listening voices.
if(CONJURE_WITH_AUDIO AND TARGET conjure::audio)
    list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEPS conjure::audio)
endif()
# The inspector's "changed in play" marker reads the script classes' field defaults (04_editor.md 3.13).
if(CONJURE_WITH_SCRIPTING AND TARGET conjure::scripting)
    list(APPEND CONJURE_EDITOR_UI_PRIVATE_DEPS conjure::scripting)
endif()

conjure_add_module(editor_ui
    PUBLIC_HEADERS
        ${CONJURE_EDITOR_UI_PUBLIC_HEADERS}
    SOURCES
        ${CONJURE_EDITOR_UI_SOURCES}
    PUBLIC_DEPS
        conjure::editor_core
        conjure::editor_kit
    PRIVATE_DEPS
        ${CONJURE_EDITOR_UI_PRIVATE_DEPS}
    PRIVATE_DEFINES
        ${CONJURE_EDITOR_UI_PRIVATE_DEFINES}
)
