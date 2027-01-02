# editor tests (docs/design/04_editor.md 10, 08_testing.md 3.7 and 6.3): one test_<header>.cpp per public
# header of conjure/editor (and conjure/editor/ui) plus the topic files the design names: the command
# catalogue fixtures under data/commands/, the batch command, the per-area command files, the protocol
# robustness and golden cases, the loopback end-to-end session, the headless runner and the Grid Sweeper
# command file. test_editor_test_support tests the paced wait of the shared fixtures (code sweep FT2), and
# test_ui_parity the parity suite's rows 1, 2, 3 and 5 (docs/design/19_ui_system.md 21.8).
# Everything runs headless over the null platform, rhi and audio backends, except the [gpu]
# screenshot case of test_scene_view and parity row 5, which draw on WARP and skip (exit 77) without
# precondition::SOFTWARE_GPU_ADAPTER; the UI cases build an ImGui frame without a renderer backend
# (imgui_frame_scope). test_editor_process (label process) spawns the real conjure_editor executable (on Windows its
# console twin conjure_editor_cli, 04_editor.md D29) and the [slow] cases (label slow) take seconds each; both are
# excluded from the default test presets.

if(NOT TARGET conjure::editor_core)
    return()
endif()

set(CONJURE_EDITOR_TEST_SOURCES
    editor_test_support.cpp
    editor_test_support.h
    prefab_reload_support.cpp
    prefab_reload_support.h
    test_asset_duplicate.cpp
    test_asset_move.cpp
    test_asset_resolution.cpp
    test_asset_undo_files.cpp
    test_ai_builds_grid_sweeper.cpp
    test_ai_protocol_e2e.cpp
    test_batch_command.cpp
    test_background_imports.cpp
    test_box_precision.cpp
    test_box_select.cpp
    test_builtin_commands.cpp
    test_command_catalogue.cpp
    test_command_desc.cpp
    test_command_dispatcher.cpp
    test_command_registry.cpp
    test_command_support.cpp
    test_commands_asset_prefab.cpp
    test_commands_asset_properties.cpp
    test_commands_component.cpp
    test_commands_entity.cpp
    test_object_commands.cpp
    test_object_text.cpp
    test_commands_enum.cpp
    test_commands_input.cpp
    test_commands_modules.cpp
    test_commands_project_trust.cpp
    test_commands_render.cpp
    test_commands_scene_project.cpp
    test_example_packs.cpp
    test_starter_content.cpp
    test_prefab_draft.cpp
    test_prefab_rows.cpp
    test_project_lists.cpp
    test_project_rename.cpp
    test_commands_script.cpp
    test_commands_theme.cpp
    test_commands_view.cpp
    test_console_buffer.cpp
    test_editor_application.cpp
    test_opening.cpp
    test_editor_camera.cpp
    test_editor_command.cpp
    test_editor_context.cpp
    test_editor_error.cpp
    test_editor_module_consumer.cpp
    test_editor_options.cpp
    test_editor_process.cpp
    test_editor_test_support.cpp
    test_editor_ui_host.cpp
    test_entity_ref.cpp
    test_event_broadcaster.cpp
    test_export_log.cpp
    test_headless_runner.cpp
    test_kit_panel_desc.cpp
    test_log_category.cpp
    test_message_target.cpp
    test_object_shapes.cpp
    test_overlay_shapes.cpp
    test_panel_desc.cpp
    test_persist_list.cpp
    test_picker.cpp
    test_play_controller.cpp
    test_play_edit_log.cpp
    test_project_trust.cpp
    test_property_help.cpp
    test_protocol_robustness.cpp
    test_reflection_commands.cpp
    test_reflection_path.cpp
    test_safe_mode.cpp
    test_scene_assets.cpp
    test_scene_autosave.cpp
    test_scene_text.cpp
    test_scene_view.cpp
    test_schema_validator.cpp
    test_screenshot_service.cpp
    test_script_build.cpp
    test_script_move.cpp
    test_script_source.cpp
    test_selection_set.cpp
    test_theme.cpp
    test_theme_colour_math.cpp
    test_theme_library.cpp
    test_undo_payload_store.cpp
    test_undo_stack.cpp
    test_user_settings.cpp
    test_view_range.cpp
    game_ui/test_commands_game_ui.cpp
    game_ui/test_game_ui_codegen.cpp
    game_ui/hud_test_support.h
    protocol/test_access_token.cpp
    protocol/test_audit_log.cpp
    protocol/test_line_splitter.cpp
    protocol/test_loopback_transport.cpp
    protocol/test_protocol_message.cpp
    protocol/test_protocol_server.cpp
    protocol/test_protocol_transport.cpp
    protocol/test_stdio_transport.cpp
    protocol/test_tcp_transport.cpp
)

set(CONJURE_EDITOR_TEST_DEPS
    conjure::editor_core
    conjure::engine
    conjure::scene
    conjure::ecs
    conjure::assets
    conjure::platform
    conjure::modules
    conjure::ui
)
if(TARGET conjure::renderer)
    list(APPEND CONJURE_EDITOR_TEST_SOURCES test_line_and_trail.cpp)
    list(APPEND CONJURE_EDITOR_TEST_DEPS conjure::renderer conjure::rhi)
endif()
if(TARGET conjure::physics)
    list(APPEND CONJURE_EDITOR_TEST_DEPS conjure::physics)
endif()
if(TARGET conjure::scripting)
    list(APPEND CONJURE_EDITOR_TEST_DEPS conjure::scripting)
endif()
if(TARGET conjure::bindings)
    list(APPEND CONJURE_EDITOR_TEST_DEPS conjure::bindings)
endif()
if(TARGET conjure::editor_ui)
    # test_ui_parity checks the Game and Scene panels' targets (docs/design/19_ui_system.md 21.8), so it needs the
    # panels and the picture fixture.
    list(APPEND CONJURE_EDITOR_TEST_SOURCES
        test_ui_parity.cpp
        ui/test_default_layout.cpp
        ui/test_display_text.cpp
        ui/test_editor_icon.cpp
        ui/test_editor_layer.cpp
        ui/test_editor_panel.cpp
        ui/test_editor_workspace.cpp
        ui/test_import_guard.cpp
        ui/test_own_layouts.cpp
        ui/test_splash.cpp
        ui/draw_test_support.cpp
        ui/draw_test_support.h
        ui/font_test_support.cpp
        ui/font_test_support.h
        ui/test_gizmo_controller.cpp
        ui/test_hierarchy_cache.cpp
        ui/test_imgui_frame_scope.cpp
        ui/module_test_support.cpp
        ui/module_test_support.h
        ui/panel_test_support.cpp
        ui/panel_test_support.h
        ui/picture_test_support.cpp
        ui/picture_test_support.h
        ui/test_asset_pictures.cpp
        ui/test_new_project_form.cpp
        ui/test_project_flow.cpp
        ui/test_project_icon.cpp
        ui/test_prompt.cpp
        ui/test_inspector_selection.cpp
        ui/test_property_drawer.cpp
        ui/test_scene_overlays.cpp
        ui/test_scene_picture.cpp
        ui/test_volume_overlay.cpp
        ui/test_box_selection_cards.cpp
        ui/test_settings_window.cpp
        ui/test_start_screen.cpp
        ui/test_object_clipboard.cpp
        ui/test_status_bar.cpp
        ui/test_theme_applier.cpp
        ui/panels/test_ai_session_panel.cpp
        ui/panels/test_asset_browser_panel.cpp
        ui/panels/test_asset_properties_panel.cpp
        ui/panels/test_import_changes.cpp
        ui/panels/test_model_tab.cpp
        ui/panels/test_picture_view.cpp
        ui/panels/test_sound_tab.cpp
        ui/panels/test_sprite_sheet_window.cpp
        ui/panels/test_asset_drop.cpp
        ui/panels/test_console_panel.cpp
        ui/panels/test_export_dialog.cpp
        ui/panels/test_game_panel.cpp
        ui/panels/test_hierarchy_panel.cpp
        ui/panels/test_history_panel.cpp
        ui/panels/test_priority_list.cpp
        ui/panels/test_inspector_panel.cpp
        ui/panels/test_inspector_scripts.cpp
        ui/panels/test_persist_panel.cpp
        ui/panels/test_preferences_panel.cpp
        ui/panels/test_profiler_panel.cpp
        ui/panels/test_project_settings_panel.cpp
        ui/panels/test_theme_editor_panel.cpp
        ui/panels/test_toolbar_panel.cpp
        ui/panels/test_viewport_panel.cpp
        ui/panels/test_volume_rows.cpp
        ui/panels/test_widget_gallery_panel.cpp
    )
    list(APPEND CONJURE_EDITOR_TEST_DEPS conjure::editor_ui)
endif()
# The widget kit (docs/design/04b_editor_widget_kit.md 3.16.10): one test file per public header of conjure/editor/kit
# plus the kit's test support (a headless kit frame, the stock-item counter's probe, draw probes), and the typography
# with its text/ folder (private headers: the font loader, the GSUB reader, the code ligatures over a hand-built font
# and the bundled Fira Code).
if(TARGET conjure::editor_kit)
    list(APPEND CONJURE_EDITOR_TEST_SOURCES
        kit/support/kit_test_support.cpp
        kit/support/kit_test_support.h
        kit/test_catalogue.cpp
        kit/test_colour_picker.cpp
        kit/test_containers.cpp
        kit/test_controls.cpp
        kit/test_fields.cpp
        kit/test_icons.cpp
        kit/test_input.cpp
        kit/test_kit.cpp
        kit/test_kit_context.cpp
        kit/test_layout.cpp
        kit/test_paint.cpp
        kit/test_popups.cpp
        kit/test_record.cpp
        kit/test_shaded_line.cpp
        kit/test_tokens.cpp
        kit/test_typography.cpp
        kit/test_views.cpp
        kit/test_widget.cpp
        kit/test_wordmark.cpp
        kit/text/bundled_font_support.cpp
        kit/text/bundled_font_support.h
        kit/text/test_accents.cpp
        kit/text/test_added_glyphs.cpp
        kit/text/test_code_ligatures.cpp
        kit/text/test_font_loader.cpp
        kit/text/test_glyph_substitution.cpp
        kit/text/test_ligature_atlas.cpp
        kit/text/test_shaped_run_cache.cpp
    )
    # The painter's coverage cases rasterise its draw lists with soft_raster (conjure::test_support_engine).
    list(APPEND CONJURE_EDITOR_TEST_DEPS conjure::editor_kit conjure::test_support_engine)
endif()
# The kit's goldens (04b 3.16.10 item 5): the Widget gallery's sections and the default layout on the Grid Sweeper
# fixture, rasterised by soft_raster and compared with the references in data/kit_golden (kit/golden/kit_golden.h),
# lossless JPEG XL that the renderer's codec reads and writes. Only the cases that read or write references need the
# renderer, and they compile with it alone; the harness and the Grid Sweeper fixture, which ui/test_default_layout.cpp
# shares, build without it.
if(TARGET conjure::editor_kit AND TARGET conjure::editor_ui)
    list(APPEND CONJURE_EDITOR_TEST_SOURCES
        kit/golden/grid_sweeper_layout.cpp
        kit/golden/grid_sweeper_layout.h
        kit/golden/kit_golden.cpp
        kit/golden/kit_golden.h
        kit/golden/test_kit_golden.cpp
    )
endif()

conjure_add_test_module(editor
    SOURCES
        ${CONJURE_EDITOR_TEST_SOURCES}
    DEPS
        ${CONJURE_EDITOR_TEST_DEPS}
    TIMEOUT 300
)

# Private module headers (the socket layer the tcp tests connect with) are reached through engine/src; the
# shared fixture header is reached from the protocol/ and ui/ subdirectories through this directory.
target_include_directories(conjure_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/engine/src" "${CMAKE_CURRENT_SOURCE_DIR}")
if(TARGET conjure::renderer)
    # The [gpu] screenshot case of test_scene_view creates its WARP renderer through the renderer tests' support
    # (the software device, the shader index, the probe of precondition::SOFTWARE_GPU_ADAPTER) instead of a copy.
    target_sources(conjure_editor_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/renderer/gltf_test_builder.cpp"
        "${PROJECT_SOURCE_DIR}/tests/renderer/gltf_test_builder.h"
        "${PROJECT_SOURCE_DIR}/tests/renderer/renderer_test_support.cpp"
        "${PROJECT_SOURCE_DIR}/tests/renderer/renderer_test_support.h"
    )
    target_include_directories(conjure_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/renderer")
endif()
if(TARGET conjure::audio)
    # The play controller's sound (test_play_controller) is read from the audio engine itself.
    target_link_libraries(conjure_editor_tests PRIVATE conjure::audio)
endif()
if(TARGET conjure::editor_ui)
    # The UI and kit cases drive ImGui directly (frames, windows, IO) around the panels and widgets.
    target_link_libraries(conjure_editor_tests PRIVATE conjure::thirdparty::imgui)
endif()

# Fixtures, the generated protocol document and the real executable for the process test. The C# 14 probe of the
# test scripts is also compiled into a project script.create made, against the language version its Game.csproj pins.
# The game template is the file script.create writes as that Game.csproj, and the Scripts folder holds the
# .cs.template files it writes a new script from; cases compare what it writes with both (also without scripting: the
# command and its embedded copies exist in every configuration).
set(editorDataDirectory "${CMAKE_CURRENT_SOURCE_DIR}/data")
set(editorProtocolDocument "${PROJECT_SOURCE_DIR}/docs/generated/editor_protocol.json")
# The C# API model of the SDK, whose public top-level type names a UI contract cannot take.
set(editorCsharpApi "${PROJECT_SOURCE_DIR}/docs/generated/csharp_api.json")
set(editorLanguageProbe "${PROJECT_SOURCE_DIR}/managed/Conjure.TestScripts/LanguageVersionProbe.cs")
set(editorGameProjectTemplate "${PROJECT_SOURCE_DIR}/managed/Conjure.Templates/Game/Game.csproj")
set(editorScriptTemplates "${PROJECT_SOURCE_DIR}/managed/Conjure.Templates/Scripts")
# The UI facade generator's committed output: the facades of the UI fixtures, which Conjure.TestScripts compiles.
set(editorUiFixtures "${PROJECT_SOURCE_DIR}/tests/ui/data")
set(editorUiFacades "${PROJECT_SOURCE_DIR}/managed/Conjure.TestScripts/Generated/UI")
set(editorTestScriptsProject "${PROJECT_SOURCE_DIR}/managed/Conjure.TestScripts/Conjure.TestScripts.csproj")
target_compile_definitions(conjure_editor_tests PRIVATE
    CONJURE_EDITOR_TEST_DATA_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${editorDataDirectory}>"
    CONJURE_EDITOR_PROTOCOL_DOCUMENT="$<PATH:CMAKE_PATH,NORMALIZE,${editorProtocolDocument}>"
    CONJURE_EDITOR_TEST_CSHARP_API="$<PATH:CMAKE_PATH,NORMALIZE,${editorCsharpApi}>"
    CONJURE_EDITOR_TEST_LANGUAGE_PROBE="$<PATH:CMAKE_PATH,NORMALIZE,${editorLanguageProbe}>"
    CONJURE_EDITOR_TEST_GAME_PROJECT_TEMPLATE="$<PATH:CMAKE_PATH,NORMALIZE,${editorGameProjectTemplate}>"
    CONJURE_EDITOR_TEST_SCRIPT_TEMPLATES_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${editorScriptTemplates}>"
    CONJURE_EDITOR_TEST_UI_FIXTURES_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${editorUiFixtures}>"
    CONJURE_EDITOR_TEST_UI_FACADES_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${editorUiFacades}>"
    CONJURE_EDITOR_TEST_TEST_SCRIPTS_PROJECT="$<PATH:CMAKE_PATH,NORMALIZE,${editorTestScriptsProject}>"
    # The public headers, which the widget catalogue's test reads to hold the catalogue to the widgets' declarations.
    CONJURE_EDITOR_TEST_INCLUDE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/include>"
)
# The process cases run the editor as a terminal or a script does: on Windows through its console twin, which a shell
# waits for (04_editor.md D29). CONJURE_EDITOR_GUI_EXECUTABLE is the editor the shortcuts start, whose subsystem a
# case checks; elsewhere the two are one executable. Building conjure_editor builds the twin.
if(TARGET conjure_editor)
    set(editorProcessTarget conjure_editor)
    if(TARGET conjure_editor_cli)
        set(editorProcessTarget conjure_editor_cli)
    endif()
    target_compile_definitions(conjure_editor_tests PRIVATE
        CONJURE_EDITOR_EXECUTABLE="$<TARGET_FILE:${editorProcessTarget}>"
        CONJURE_EDITOR_GUI_EXECUTABLE="$<TARGET_FILE:conjure_editor>"
    )
    add_dependencies(conjure_editor_tests conjure_editor)
endif()
# Whether the editor knows the Conjure.Bootstrap project of this checkout, under the condition
# engine/src/editor/CMakeLists.txt gives it CONJURE_EDITOR_BOOTSTRAP_PROJECT: the project.export cases that publish
# managed code from the engine source compile only then. A tree built to be installed (CONJURE_TRIM_BUILD_PATHS,
# ticket #101) has scripting but keeps no source path in the editor.
if(CONJURE_WITH_SCRIPTING AND TARGET conjure::scripting AND NOT CONJURE_TRIM_BUILD_PATHS)
    target_compile_definitions(conjure_editor_tests PRIVATE CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE=1)
else()
    target_compile_definitions(conjure_editor_tests PRIVATE CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE=0)
endif()

# The bindings cases of test_editor_application (the subsystem the editor adds at startup step 16) compile only
# with the module; the [dotnet] case loads the managed SDK and Conjure.TestScripts the same way tests/bindings do.
if(TARGET conjure::bindings)
    target_compile_definitions(conjure_editor_tests PRIVATE CONJURE_EDITOR_TEST_HAS_BINDINGS=1)
endif()
if(TARGET conjure_managed_sdk AND TARGET conjure_managed_test_scripts_v1)
    add_dependencies(conjure_editor_tests conjure_managed_sdk conjure_managed_test_scripts_v1)
    target_compile_definitions(conjure_editor_tests PRIVATE
        CONJURE_EDITOR_TEST_HAS_DOTNET=1
        CONJURE_EDITOR_TEST_MANAGED_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_SDK_DIR}>"
        CONJURE_EDITOR_TEST_SCRIPTS_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_TEST_SCRIPTS_DIR}>"
    )
    # The installed-layout cases of project.export (owner decision OWN-INSTALL) copy the export-flavoured SDK of this
    # tree into a stand-in editor folder.
    if(TARGET conjure_managed_sdk_export)
        add_dependencies(conjure_editor_tests conjure_managed_sdk_export)
        target_compile_definitions(conjure_editor_tests PRIVATE
            CONJURE_EDITOR_TEST_MANAGED_EXPORT_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_SDK_EXPORT_DIR}>"
        )
    endif()
    # script.list's [dotnet] case compares the classes it reads from the sample's sources with those of its Game.dll.
    if(TARGET conjure_managed_feature_test_scripts)
        add_dependencies(conjure_editor_tests conjure_managed_feature_test_scripts)
        set(editorFeatureTestScripts "${PROJECT_SOURCE_DIR}/samples/feature_test/assets/scripts")
        target_compile_definitions(conjure_editor_tests PRIVATE
            CONJURE_EDITOR_TEST_FEATURE_TEST_SCRIPTS="$<PATH:CMAKE_PATH,NORMALIZE,${editorFeatureTestScripts}>"
            CONJURE_EDITOR_TEST_FEATURE_TEST_MANAGED="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_FEATURE_TEST_MANAGED_DIR}>"
        )
    endif()
    # The [dotnet][slow] project.export case (follow-up FU-PDB) exports tests/assets/projects/scripted with the runtime
    # of this tree and runs the exported runtime.
    if(TARGET conjure_runtime)
        add_dependencies(conjure_editor_tests conjure_runtime)
        set(editorScriptedProject "${PROJECT_SOURCE_DIR}/tests/assets/projects/scripted")
        target_compile_definitions(conjure_editor_tests PRIVATE
            CONJURE_EDITOR_TEST_RUNTIME_EXECUTABLE="$<TARGET_FILE:conjure_runtime>"
            CONJURE_EDITOR_TEST_SCRIPTED_PROJECT="$<PATH:CMAKE_PATH,NORMALIZE,${editorScriptedProject}>"
        )
    endif()
else()
    target_compile_definitions(conjure_editor_tests PRIVATE CONJURE_EDITOR_TEST_HAS_DOTNET=0)
endif()
# script.compile and project.export meet a dotnet without an SDK in conjure_process_child (tests/core/system), which
# answers every command, --version included, with its usage line and exit code 2.
add_dependencies(conjure_editor_tests conjure_process_child)
target_compile_definitions(conjure_editor_tests PRIVATE
    CONJURE_EDITOR_TEST_PROCESS_CHILD="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_process_child>>"
)
# test_commands_modules.cpp compares what module.build and project.export tell cmake: conjure_export_tool_stub
# (tests/engine) writes its arguments down, which a .replay copy of conjure_process_child replaces.
add_dependencies(conjure_editor_tests conjure_export_tool_stub)
target_compile_definitions(conjure_editor_tests PRIVATE
    CONJURE_EDITOR_TEST_TOOL_STUB="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_export_tool_stub>>"
)
if(TARGET conjure_shaders)
    add_dependencies(conjure_editor_tests conjure_shaders)
    get_target_property(editorShaderDir conjure_shaders CONJURE_SHADER_OUTPUT_DIR)
    target_compile_definitions(conjure_editor_tests PRIVATE
        CONJURE_TEST_SHADER_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${editorShaderDir}>"
    )
endif()

# The process cases spawn conjure_editor and the [slow] cases take seconds each (docs/handbook/testing.md):
# label them so the default presets (which exclude "process" and "slow") skip them; CI's label step runs the
# process cases and the nightly presets run both. doctest's discovery already registered every case; the side
# file adds the label to the cases whose name carries the [process] or [slow] tag. A [dotnet][slow] case runs a real
# dotnet publish, minutes on a cold machine: it gets 1860 s instead of the module's 300, a minute more than its doctest
# timeout, so that a hung command fails the case naming it before CTest kills the process.
#
# The widget kit's conformance suite (04b 3.16.10) carries the label kit_conformance, so a run can select it (ctest -L
# kit_conformance): the cases whose name carries the [kit_conformance] tag (the enforcement sweeps and their mechanism,
# the reverse pass, the structural layout comparison and the stock colour table), the [kit_visual] cases (the goldens,
# also labelled kit_visual, with 600 s, the golden timeout of 08_testing.md 8.3) and the style checker's entries
# (tests/CMakeLists.txt), which hold the editor's sources to the kit-only include rule. The goldens' label holds no
# "golden": the nightly GPU golden jobs select -L golden, a regular expression, and must not find them. The test
# presets leave kit_visual out by name (CMakePresets.json) and CI runs it on its Windows legs. editor.kit_labels holds
# the labels to the tags in the build tree.
set(tagLabelsFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_editor_tests_tag_labels.cmake")
file(WRITE "${tagLabelsFile}"
    "if(DEFINED conjure_editor_tests_TESTS)\n"
    "    foreach(entry IN LISTS conjure_editor_tests_TESTS)\n"
    "        if(entry MATCHES \"\\\\[dotnet\\\\]\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;editor;dotnet;slow\" TIMEOUT 1860)\n"
    "        elseif(entry MATCHES \"\\\\[process\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;editor;process\")\n"
    "        elseif(entry MATCHES \"\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;editor;slow\")\n"
    "        elseif(entry MATCHES \"\\\\[kit_visual\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES\n"
    "                LABELS \"unit;editor;kit_conformance;kit_visual\" TIMEOUT 600)\n"
    "        elseif(entry MATCHES \"\\\\[kit_conformance\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;editor;kit_conformance\")\n"
    "        endif()\n"
    "    endforeach()\n"
    "endif()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${tagLabelsFile}")

# The labels above, checked in the build tree by listing what each selection finds (check_kit_labels.cmake): -L golden
# finds no case of the editor, -L kit_visual exactly the [kit_visual] cases, -L kit_conformance exactly the tagged
# cases and the style entries, and the test presets' filters leave every [kit_visual] case out. The [kit_visual] cases
# compile with the renderer only (the goldens' references are JPEG XL), so the check is registered with it.
if(TARGET conjure::editor_kit AND TARGET conjure::editor_ui AND TARGET conjure::renderer)
    add_test(NAME editor.kit_labels
        COMMAND "${CMAKE_COMMAND}"
            "-DCONJURE_CTEST=${CMAKE_CTEST_COMMAND}"
            "-DCONJURE_BUILD_DIR=${CMAKE_BINARY_DIR}"
            "-DCONJURE_CONFIG=$<CONFIG>"
            "-DCONJURE_PRESETS=${PROJECT_SOURCE_DIR}/CMakePresets.json"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_kit_labels.cmake"
    )
    set_tests_properties(editor.kit_labels PROPERTIES LABELS "build" TIMEOUT 120)
endif()

# A command list piped into --ai-stdio by a script that reads nothing until it has written everything (#356). It needs
# a child whose input and output are both pipes, which core::process does not give, so it is a Python entry. Its label
# is that of the [process] cases, whose CI step runs it.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME editor.example_catalogue
        COMMAND Python3::Interpreter -I -B "${PROJECT_SOURCE_DIR}/tools/make_examples.py"
            --output "$<TARGET_FILE_DIR:conjure_editor_tests>/examples" "--tag=${CONJURE_EXAMPLE_TAG}" --check
    )
    set_tests_properties(editor.example_catalogue PROPERTIES LABELS "editor" TIMEOUT 30)
endif()
if(Python3_Interpreter_FOUND AND TARGET conjure_editor)
    add_test(NAME editor.piped_command_list
        COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/piped_command_list.py"
            "$<TARGET_FILE:${editorProcessTarget}>"
    )
    set_tests_properties(editor.piped_command_list PROPERTIES LABELS "editor;process" TIMEOUT 300)
endif()

# Every public header of both libraries must compile on its own (build-only check, part of ALL).
conjure_header_check(conjure_editor_core)
if(TARGET conjure::editor_kit)
    conjure_header_check(conjure_editor_kit)
endif()
if(TARGET conjure::editor_ui)
    conjure_header_check(conjure_editor_ui)
endif()
