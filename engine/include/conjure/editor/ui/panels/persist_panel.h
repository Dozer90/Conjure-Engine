#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"

#include <optional>
#include <string>
#include <string_view>

namespace conjure::scene {
    class scene;
}

// The Persist panel (docs/design/04_editor.md D16, 3.13, 3.14; docs/design/04b_editor_widget_kit.md 3.16.3; registry
// name "persist", open by default, docked beside Assets), drawn with the widget kit alone. While playing or paused a
// tool row says what Stop does with the pins and offers Unpin all, and a kit::table_view lists every pin of the play
// session in pin order (the mockup's columns 150 170 1fr 150 26): the entity by its name (its guid shortened where it
// has none or is gone), what the pin keeps in the inspector's names (target_text: "Transform > Position", "Sprite",
// "Whole entity"), the edit (a value's short form when play started, before_summary, an arrow, and as it is now,
// value_summary: the value Stop keeps, read when play stops) with what Stop does otherwise than apply it (destroyed in
// play: skipped; created in play or a component added in play: kept whole), who changed it last in play
// (changed_by_text of play_controller::changed_by: the Inspector, a gizmo drag, the editor, an AI client or the game),
// and a persist-toned unpin on each row. While editing it says how pins are made and shows what the last stop did with
// them (applied, and a table of the skipped pins with the reason) until the next play.start.
//
// The pins' table is selectable (editor UX round 2, item 16: the panel took the job of the toolbar's Persist pill,
// item 5). A row's click, or its activation (a double click, Enter on the row the keyboard is on), goes to its pin:
// the entity is selected through selection.set from the UI client, and the workspace takes the go-to request
// (take_go_to_request) to bring the Inspector forward and send it to the pin (inspector_panel::reveal_pin: it scrolls
// to what the pin keeps and lights it, 3.16.11 phase 3). A pin whose entity was destroyed in play goes nowhere: its row
// sends nothing and the selection stays. The rows of the primary selection's entity draw selected; the unpin in a row
// takes its own click and does not press the row. The tab counts the pins (decorate).
//
// It works on play_controller directly as the UI client (0) for the pins themselves: pins are UI state, not commands,
// so drawing and unpinning never change the scene revision; the tab's badge counts the same list.

namespace conjure::editor::ui {

    class CONJURE_API persist_panel final : public editor_panel {
        public:
            /// <summary>
            /// The keys of the panel's kit widgets (tests and automation find them in the frame record): Unpin all in
            /// the tool row, each pin's unpin under its row's index in the pins' table, the pins' table, the skipped
            /// pins' table and the empty state; and the names the unpins carry.
            /// </summary>
            static constexpr std::string_view UNPIN_ALL_KEY = "unpin_all";
            static constexpr std::string_view UNPIN_KEY = "unpin";
            static constexpr std::string_view TABLE_KEY = "pins";
            static constexpr std::string_view SKIPPED_KEY = "skipped";
            static constexpr std::string_view EMPTY_KEY = "nothing_pinned";
            static constexpr std::string_view UNPIN_LABEL = "Unpin";
            static constexpr std::string_view UNPIN_ALL_LABEL = "Unpin all";

            /// <summary>
            /// The registry name of the panel a row's go-to brings forward (the workspace shows it and hands it the
            /// pin).
            /// </summary>
            static constexpr std::string_view INSPECTOR_PANEL = "inspector";

            /// <summary>
            /// What an ENTITY pin keeps, as its row in the table says it.
            /// </summary>
            static constexpr std::string_view WHOLE_ENTITY = "Whole entity";
            static constexpr std::string_view WHOLE_ENTITY_WITH_CHILDREN = "Whole entity + children";

            /// <summary>
            /// The longest value summary in bytes; a longer one is cut at a character boundary and ends in an
            /// ellipsis (U+2026).
            /// </summary>
            static constexpr usize SUMMARY_LENGTH = 48;

        private:
            /// <summary>
            /// What a pin's row asked for in the frame it was drawn.
            /// </summary>
            enum class pin_action : u8 {
                NONE = 0,
                GO_TO,          // the row was pressed or activated
                UNPIN           // its unpin was pressed
            };

            std::optional<persist_entry> mGoTo = std::nullopt;     // the pin take_go_to_request() hands out
            u32 mRowsDrawn = 0;
            u32 mSkipsDrawn = 0;

        public:
            persist_panel();
            ~persist_panel() override;

        public:
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The tab's badge: the count of values pinned in the play session (persisted()) while there is one, in
            /// the persist tone. In play the body begins at the window's edges (kit::panel_shell::set_flush) so the
            /// tool row and the table run across the panel; while editing its sentences keep the window's padding.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The pin a row went to since the last call (nullopt when none), and forgets it: a copy of the entry whose
            /// row was pressed or activated, set once its entity was selected (never for a pin whose entity is gone, or
            /// when selection.set was refused). The workspace takes it after its panels drew, shows INSPECTOR_PANEL
            /// (editor_workspace::show_panel, which gives it the focus) and hands it the pin
            /// (inspector_panel::reveal_pin).
            /// </summary>
            [[nodiscard]] std::optional<persist_entry> take_go_to_request() noexcept;

            /// <summary>
            /// Pins the last draw listed (the visible rows; 0 while editing).
            /// </summary>
            [[nodiscard]] u32 rows_drawn() const noexcept {
                return mRowsDrawn;
            }

            /// <summary>
            /// Skipped pins of the last stop the last draw listed (0 while playing).
            /// </summary>
            [[nodiscard]] u32 skips_drawn() const noexcept {
                return mSkipsDrawn;
            }

            /// <summary>
            /// The value a COMPONENT or FIELD pin keeps, as the entity holds it now (a running script's without its
            /// started and created flags), in short as the editor shows a value on one line
            /// (display_text.h's value_text, never JSON), cut to 'maxLength' bytes: a number held in an f32 in the
            /// shortest text that reads back as the same f32 ("0.2", where its JSON form is "0.20000000298023224"), a
            /// vector "(-1.25, -0.5, 0)", a colour "#ffe2b8", an enumerator in sentence words ("World"), an entity
            /// reference shortened. The f32 numbers are those the inspector draws as single-precision fields: below an
            /// F32, vector, quaternion, matrix or transform field of a reflected component, below a script's FLOAT,
            /// vector, quaternion or colour field (or a list of them), and in a list of two to four numbers of JSON
            /// without a description; a colour is a VEC3 or VEC4 field whose name says colour (display::names_colour)
            /// or a script's COLOR field. A whole component, or a struct, has no short form: "". "" also for an ENTITY
            /// pin and when the entity, the component or the path is gone.
            /// </summary>
            [[nodiscard]] static std::string value_summary(
              editor_context &context,
              const persist_entry &entry,
              usize maxLength = SUMMARY_LENGTH
            );

            /// <summary>
            /// The value a FIELD pin keeps as it was when play started (the snapshot's), in short as value_summary
            /// writes it; a script field the snapshot leaves out held its class default. "" for a COMPONENT or ENTITY
            /// pin (no short form), for an entity or a component new in play, and outside play.
            /// </summary>
            [[nodiscard]] static std::string before_summary(
              editor_context &context,
              const persist_entry &entry,
              usize maxLength = SUMMARY_LENGTH
            );

            /// <summary>
            /// The Changed by column's words for an origin (3.16.3): "inspector", "gizmo drag", "editor", "AI client",
            /// "game", and "" for NONE (nothing changed it).
            /// </summary>
            [[nodiscard]] static std::string_view changed_by_text(edit_origin origin) noexcept;

            /// <summary>
            /// The short name of a registered component, as a pin's row names it here ("local_transform" of
            /// "conjure.scene.local_transform").
            /// </summary>
            [[nodiscard]] static std::string_view component_label(std::string_view registered) noexcept;

            /// <summary>
            /// The field a FIELD pin names after its component, as a pin's row shows it here: its path with the
            /// component left out ("position", "scripts[0].fields.x"). "" for a COMPONENT or ENTITY pin.
            /// </summary>
            [[nodiscard]] static std::string_view field_label(const persist_entry &entry) noexcept;

            /// <summary>
            /// What a COMPONENT or FIELD pin keeps, in the names people see (the inspector's section titles and row
            /// labels, display_text.h), as the table's Value column reads it after the entity: "Transform > Position",
            /// "Sprite"; a script's field under its class's own name ("CellBehaviour > Revealed", read from the
            /// entity's script while it is there, else "Script > Revealed"). "" for an ENTITY pin.
            /// </summary>
            [[nodiscard]] static std::string target_title(editor_context &context, const persist_entry &entry);

            /// <summary>
            /// What a pin keeps, as the table's Value column says it: target_title for a COMPONENT or FIELD pin,
            /// WHOLE_ENTITY or WHOLE_ENTITY_WITH_CHILDREN for an ENTITY pin.
            /// </summary>
            [[nodiscard]] static std::string target_text(editor_context &context, const persist_entry &entry);

            /// <summary>
            /// Appends to 'text' the name a pin's row gives its entity, here and in the skipped pins' table: the
            /// entity's name in 'scene', or its guid shortened to its first group (display::short_guid) when 'scene' is
            /// null, the entity is gone (destroyed in play) or it has no name.
            /// </summary>
            static void append_entity_label(std::string &text, const scene::scene *scene, const core::uuid &guid);

        private:
            /// <summary>
            /// The short form of the value at a pin's place in a component's JSON (the whole component for a COMPONENT
            /// pin, which has none); with 'classDefaults' a script field the JSON leaves out reads as its class's
            /// default.
            /// </summary>
            [[nodiscard]] static std::string summary_at(
              editor_context &context,
              ecs::component_id id,
              const core::json::document &component,
              const persist_entry &entry,
              bool classDefaults,
              usize maxLength
            );

            void draw_playing(editor_context &context, kit::panel_shell &shell);
            void draw_editing(editor_context &context, kit::panel_shell &shell);

            /// <summary>
            /// One pin's row of the table, drawn selected while its entity is the primary selection; what the row
            /// asked for (its unpin's press wins over the row's).
            /// </summary>
            [[nodiscard]] pin_action draw_pin(
              editor_context &context,
              kit::table_view &table,
              const persist_entry &entry,
              usize index
            );

            /// <summary>
            /// Goes to a pin (a row's press or activation): nothing for a pin whose entity is gone (selection.set
            /// would be refused with a WARN); otherwise selection.set from the UI client and, when it worked, the
            /// go-to request (a copy of 'entry').
            /// </summary>
            void go_to_pin(editor_context &context, const persist_entry &entry);
    };
}
