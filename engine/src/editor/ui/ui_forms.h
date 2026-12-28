#pragma once

#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/types.h"

#include <string>
#include <string_view>

// The form helpers of the surfaces drawn with the widget kit (docs/design/04b_editor_widget_kit.md 3.16.11): the
// sentences and the labelled fields of the workspace's dialogs, the start screen and the Export dialog, and the wrapped
// notes of a property section (Project Settings, the Theme editor). They draw with
// the kit alone, at the layout cursor of the current window, so a surface held to the kit-only rule of
// tools/check_style.py may include this header; ui_forms.cpp defines it. Main thread, inside an ImGui frame and window,
// with a current kit context.

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::kit {
    class property_section;
}

namespace conjure::editor::ui {
    class string_builder;
}

namespace conjure::editor::ui::support {

    /// <summary>
    /// The least width of the workspace's dialogs at 100 % UI scale: their fields fill it, and Script errors' list is
    /// at least its body wide.
    /// </summary>
    inline constexpr f32 DIALOG_WIDTH = 420.0f;

    /// <summary>
    /// Where the first line of 'text' ends when it is wrapped at 'width' pixels in a role: the length of the longest
    /// run of whole words (split at spaces) that fits, and never less than the first word, which a line too narrow for
    /// it holds alone; a line break ('\n') ends the line earlier. The spaces after the last word are not counted. 0
    /// for a text that starts with a line break or holds only spaces. Pure.
    /// </summary>
    [[nodiscard]] usize wrap_line_end(
      std::string_view text,
      f32 width,
      kit::type_role role,
      const kit::text_metrics &metrics
    );

    /// <summary>
    /// A text wrapped at the width left on the line of the current window (wrap_line_end, the spaces between lines and
    /// any empty line left out): one passive LABEL at the layout cursor, as wide as its widest line and one line height
    /// per line, its lines drawn one under the other. A word wider than the width ends in an ellipsis, so the text
    /// never widens the window it is in. The frame record keeps its lines joined by single spaces. In DISABLED_TEXT
    /// inside a disabled_scope. Nothing for a text without a word. A positive 'limit' wraps it earlier, at that many
    /// pixels.
    /// </summary>
    void paragraph(std::string_view text, kit::type_role role, kit::colour_token colour, f32 limit = 0.0f);

    /// <summary>
    /// A text in an area for 'lines' lines of BODY, wrapped as paragraph() does. The last line ends in an ellipsis when
    /// there is more, and resting the pointer on the text then shows all of it.
    /// </summary>
    void cut_paragraph(
      std::string_view key,
      std::string_view text,
      const kit::rect &area,
      usize lines,
      kit::colour_token colour
    );

    /// <summary>
    /// A note across the body of an open property section, wrapped into lines of whole words at the body's width (the
    /// header's, less PAD_CONTROL at each side; wrap_line_end, the spaces between lines and any empty line left out):
    /// one line of the body as tall as its lines, each a CAPTION label in 'colour' one line height under the last, so
    /// the note is read whole however narrow the panel. A word wider than the body ends in an ellipsis, and that line's
    /// tooltip shows the whole note. Nothing for a text without a word.
    /// </summary>
    void section_note(kit::property_section &section, std::string_view text, kit::colour_token colour);

    /// <summary>
    /// A sentence that says what went wrong, wrapped (BODY in ERR, under the field it is about); nothing for an empty
    /// text.
    /// </summary>
    void problem_line(std::string_view text);

    /// <summary>
    /// Names the open scene in a prompt's line: its file, or "Untitled" for one that was never saved.
    /// </summary>
    void append_open_scene(string_builder &line, const editor_context &context);

    /// <summary>
    /// A sentence that says what to do or what a field takes, wrapped (BODY in MUTED).
    /// </summary>
    void hint_line(std::string_view text);

    /// <summary>
    /// A sentence that says what succeeded but needs attention, wrapped (BODY in WARNING); nothing for an empty
    /// text.
    /// </summary>
    void warning_line(std::string_view text);

    /// <summary>
    /// A text field across the width left on the line (field_height::REGULAR) under its label (BODY in MUTED): what
    /// the dialogs, the start screen and the Export dialog ask for. 'role' is the field's text role (MONO for paths);
    /// its placeholder is a sentence in BODY, as kit::path_field's. The field is keyed 'key' (its ImGui id is
    /// kit::field_id(key)) and reports what kit::text_field reports; 'value' changes only when an edit commits.
    /// 'takeFocus' starts its edit in this frame (text_field_props::takeFocus): a dialog's first field as the dialog
    /// appears.
    /// </summary>
    [[nodiscard]] kit::edit_result labelled_field(
      std::string_view key,
      std::string_view label,
      std::string &value,
      std::string_view placeholder,
      kit::type_role role = kit::type_role::BODY,
      bool takeFocus = false
    );
}
