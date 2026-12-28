#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The Preferences window (docs/design/04_editor.md 3.14; registry name "preferences"), opened with Edit >
// Preferences..., on the start screen too: what one person chose for the editor, whatever project is open. A window of
// its own (kit::panel_shell::set_window) with a search and a list of pages at its left: Graphics, Scene View,
// Inspector, Undo History, Themes, and Code Font. The styles of box selection are cards that show what each selects,
// and that stand still where the system asks for less motion. Drawn with the widget kit alone.
//
// Each edit sends editor.preferences.set (a theme editor.theme.set) at once, with the one member that changed: another
// editor may have written the rest. A refused edit keeps the value and shows why under its row.

namespace conjure::editor::ui {

    class settings_window;

    class CONJURE_API preferences_panel final : public editor_panel {
        public:
            static constexpr const char *REGISTRY_NAME = "preferences";

            /// <summary>
            /// The keys of the rows' grid, of a row's field inside it, and of the button that opens the Themes panel. A
            /// row is keyed by its member of editor.preferences.get ("undoSteps"), a page's section by its page.
            /// </summary>
            static constexpr std::string_view GRID_KEY = "preferences";
            static constexpr std::string_view VALUE_KEY = "value";
            static constexpr std::string_view EDIT_THEMES_KEY = "edit_themes";

            /// <summary>
            /// The pages' keys, in the order of the list.
            /// </summary>
            static constexpr std::string_view GRAPHICS_PAGE = "graphics";
            static constexpr std::string_view SCENE_VIEW_PAGE = "scene_view";
            static constexpr std::string_view INSPECTOR_PAGE = "inspector";
            static constexpr std::string_view UNDO_HISTORY_PAGE = "undo_history";
            static constexpr std::string_view THEMES_PAGE = "themes";
            static constexpr std::string_view CODE_FONT_PAGE = "code_font";

        private:
            std::unique_ptr<settings_window> mWindow;
            std::string mLastError = "";
            std::string mErrorRow = "";                             // the row the last refused edit was about
            std::string mHeldRow = "";                              // the number being dragged or typed; "": none
            f64 mHeldNumber = 0.0;
            std::optional<u32> mNeededSizeMib = std::nullopt;       // what a change that did not fit asked for
            f64 mCardSeconds = 0.0;                                 // how long the box selection cards have played
            bool mCardsStill = false;                               // the system asks for less motion
            bool mThemesRequested = false;

        public:
            preferences_panel();
            ~preferences_panel() override;

        public:
            void decorate(editor_context &context, kit::panel_shell &shell) override;
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Shows the page with this key when the window is next drawn, without a search.
            /// </summary>
            void show_page(std::string_view key);

            /// <summary>
            /// Shows Undo History with a line under Size that says how much a change needs, until the size allows it.
            /// Nothing is changed.
            /// </summary>
            void ask_for_undo_size(u32 sizeMib);

            /// <summary>
            /// Whether [Edit Themes...] was pressed since the last call: the workspace then opens the Themes panel.
            /// </summary>
            [[nodiscard]] bool take_themes_request() noexcept;

            /// <summary>
            /// The error of the last refused edit, "" after a successful one.
            /// </summary>
            [[nodiscard]] const std::string &last_error() const noexcept {
                return mLastError;
            }

        private:
            void draw_page(editor_context &context, kit::property_section &section, std::string_view page);
            void draw_box_selection(editor_context &context, kit::property_section &section);
            void draw_themes(editor_context &context, kit::property_section &section);
            void draw_undo_history(editor_context &context, kit::property_section &section);
            void draw_choice(
              editor_context &context,
              kit::property_section &section,
              std::string_view key,
              std::span<const std::string_view> ids,
              std::span<const std::string_view> names,
              std::string_view current
            );
            void draw_flag(
              editor_context &context,
              kit::property_section &section,
              std::string_view key,
              bool checked
            );

            /// <summary>
            /// A number field that keeps what is dragged or typed until its edit ends. The number to send, or nullopt.
            /// 'decimals' as in kit::number_field_props; -1 shows at most three.
            /// </summary>
            [[nodiscard]] std::optional<f64> draw_number(
              const kit::property_row &row,
              std::string_view key,
              f64 stored,
              f64 minimum,
              f64 maximum,
              f64 speed,
              i32 decimals,
              std::string_view unit,
              std::string_view range
            );

            void send(editor_context &context, std::string_view key, const core::json::document &value);
            void draw_problem(kit::property_section &section, std::string_view key) const;
            [[nodiscard]] bool shows(std::string_view key) const;
    };
}
