#pragma once

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/theme_applier.h"

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string>
#include <string_view>

// The panels' shared helpers that need no ImGui (engine/src/editor/ui): every edit a panel makes goes through the
// dispatcher as a command_request from client 0 (the local UI), so it is validated, recorded for undo and announced
// exactly like a protocol request. Failures are logged as warnings (the Console panel shows them); selection, camera
// and view toggles are UI state written directly, not commands.
//
// Nothing here includes ImGui, so every surface held to the kit-only rule of tools/check_style.py
// (docs/design/04b_editor_widget_kit.md 3.16.7) may include it; ui_common.cpp defines it.

namespace conjure::editor::ui::support {

    /// <summary>
    /// Dispatches a command from the local UI client. A failure is logged (WARN) and returned.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> run_command(
      editor_context &context,
      std::string_view name,
      core::json::document args,
      u64 coalesceKey = 0
    );

    /// <summary>
    /// run_command whose outcome the caller does not inspect (the log carries any failure).
    /// </summary>
    void fire_command(editor_context &context, std::string_view name, core::json::document args);

    /// <summary>
    /// A stable coalesce key for a widget: FNV-1a of the path and the entity guid, never zero.
    /// </summary>
    [[nodiscard]] u64 coalesce_key(std::string_view guid, std::string_view path);

    /// <summary>
    /// The error text of a failed command result ("INVALID_ARGS: args.name ...").
    /// </summary>
    [[nodiscard]] std::string error_text(const core::error &error);

    /// <summary>
    /// The theme the editor shows: the Theme editor's preview while the attached UI layer's theme applier has one,
    /// otherwise the library's active theme (complete and valid either way).
    /// </summary>
    [[nodiscard]] const theme &shown_theme(const editor_context &context) noexcept;

    /// <summary>
    /// The colour roles of shown_theme().
    /// </summary>
    [[nodiscard]] inline const theme_colours &theme_roles(const editor_context &context) noexcept {
        return shown_theme(context).colours;
    }

    /// <summary>
    /// The theme applier of the UI layer registered as the context's UI host (editor_layer::themes()), or nullptr
    /// without one (headless, a workspace drawn on its own).
    /// </summary>
    [[nodiscard]] theme_applier *theme_applier_of(editor_context &context) noexcept;

    /// <summary>
    /// True while an ImGui frame is open on the current context with its font atlas built (kit::frame_is_open):
    /// panels draw nothing otherwise.
    /// </summary>
    [[nodiscard]] bool frame_is_open() noexcept;

    /// <summary>
    /// A path from UTF-8 text, through char8_t (a narrow string is read in the ANSI code page on Windows).
    /// </summary>
    [[nodiscard]] std::filesystem::path path_from_utf8(std::string_view text);

    /// <summary>
    /// A path as UTF-8 text with forward slashes, for labels, fields and command arguments.
    /// </summary>
    [[nodiscard]] std::string utf8_from_path(const std::filesystem::path &path);

    /// <summary>
    /// A path the user typed or pasted, without the white space around it and without one pair of surrounding
    /// double quotes (a path copied from a file manager often carries them).
    /// </summary>
    [[nodiscard]] std::string_view trim_path_text(std::string_view text) noexcept;

    /// <summary>
    /// The name of the GPU adapter the renderer runs on ("Conjure Null Device" on the null device), "" when the
    /// editor has no renderer.
    /// </summary>
    [[nodiscard]] std::string gpu_adapter_name(editor_context &context);

    /// <summary>
    /// The display name of the graphics backend the renderer runs on ("D3D12", "Vulkan", "Null"), "" when the editor
    /// has no renderer.
    /// </summary>
    [[nodiscard]] std::string_view gpu_backend_name(editor_context &context);
}
