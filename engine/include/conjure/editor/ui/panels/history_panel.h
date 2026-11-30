#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

// The undo history (docs/design/04_editor.md 3.3; docs/design/04b_editor_widget_kit.md 3.16.5, 3.16.11), drawn with
// the widget kit alone: a tool strip with Clear over a kit::list_view in the HISTORY look of a leading Start row (the
// state before every entry) and the undo stack's entries, oldest first, and a footer with the entry count and the
// bytes the stack holds.
//
// - A row reads the entry's label and, as its detail, who made it, as told when the entry was pushed
//   (undo_entry::source): "Editor" for the editor's own UI (client 0), "Agent N" for an agent connected over TCP or
//   stdio (still, once it disconnected), "Client N" for any other client (an in-process session). The last entry
//   applied (the one below the stack's cursor) has the selected look, Start while none is applied; entries undone
//   (above the cursor) are dimmed. The pointer resting on a row shows how many commands it holds and its size.
// - The list shows the entry the stack is at: scrolled to it as the panel comes into view (opened, or its tab brought
//   forward) and whenever the stack moves (undo_stack::revision: an edit, also one at the depth cap that evicts the
//   oldest entry, an undo or redo, the entry Stop pushes), so the current entry is never left below the fold. Between
//   those, the list stays where the user scrolled it.
// - A click (or Enter or Space on the row the keyboard is on; the arrows move between rows) steps the stack to that
//   entry: history.undo or history.redo with the count that makes it the last one applied; a click on Start undoes
//   every entry applied (rewind). A click on the row already current changes nothing.
// - While play freezes the undo stack the rows keep their look, readable as at rest (the frozen stack is still the
//   history to read), and a click on one sends nothing (the commands would be refused): the footer says the stack is
//   frozen, and so does the tooltip of the row under the pointer, under what the entry holds.
// - Clear forgets every entry (history.clear); it is disabled while there is none, and while play freezes the stack
//   (history.clear is refused then).
// - With no entry the panel shows an empty state.
//
// Ctrl+Z and Ctrl+Y stay the workspace's (Edit > Undo and Redo): the panel has no Undo or Redo button (3.16.12).

namespace conjure::editor::ui {

    class CONJURE_API history_panel final : public editor_panel {
        public:
            /// <summary>
            /// The keys of the panel's kit widgets (tests and automation find them in the frame record): the tool
            /// strip's Clear, the list of entries and the empty state.
            /// </summary>
            static constexpr std::string_view CLEAR_KEY = "clear";
            static constexpr std::string_view ENTRIES_KEY = "entries";
            static constexpr std::string_view EMPTY_KEY = "no_entries";

        private:
            std::string mFooterStart = "";              // "12 entries", kept so steady frames reuse its memory
            std::string mFooterEnd = "";                // "340 KiB", or that the stack is frozen
            std::array<char, 32> mSource = {};          // the row being drawn's detail ("Agent 12")
            std::array<char, 160> mHint = {};           // the hovered row's tooltip
            usize mRevealRow = kit::NO_VIEW_ROW;        // the row of the entry to scroll to (Start is row 0)
            u64 mShownRevision = 0;                     // the stack's revision as the list last drew it
            u32 mRevealFrames = 0;                      // frames the list still scrolls to mRevealRow
            u32 mEntriesDrawn = 0;
            bool mDrawnSinceUpdate = false;             // the list drew since the last update()
            bool mShownLastFrame = false;               // the list drew in the frame before this one

        public:
            history_panel();
            ~history_panel() override;

        public:
            /// <summary>
            /// How many frames of a list that draws the current entry's row it is scrolled to after it came into view
            /// or the stack moved: a list that has just appeared does not know its height yet, and a docked window's
            /// first frame draws nothing (as the Hierarchy's reveal, hierarchy_panel::REVEAL_FRAMES).
            /// </summary>
            static constexpr u32 REVEAL_FRAMES = 3;

            /// <summary>
            /// The tooltip of a row while play freezes the stack: why its click sends nothing.
            /// </summary>
            static constexpr std::string_view FROZEN_HINT = "Frozen while playing: the history steps again after Stop";

            /// <summary>
            /// Clear's tooltip, and its tooltip while play freezes the stack (it is disabled then: history.clear is
            /// refused in play, as undo and redo are).
            /// </summary>
            static constexpr std::string_view CLEAR_HINT =
              "Forgets every entry: nothing can be undone or redone after it";
            static constexpr std::string_view CLEAR_FROZEN_HINT = "Frozen while playing: Clear works again after Stop";

            /// <summary>
            /// Notes whether the list drew in the frame before (a list drawn again after a frame without it reveals the
            /// current entry).
            /// </summary>
            void update(editor_context &context) override;

            /// <summary>
            /// The body begins at the window's edges (kit::panel_shell::set_flush): the strip and the rows run across
            /// the panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The rows the last draw drew (the list's visible entries).
            /// </summary>
            [[nodiscard]] u32 entries_drawn() const noexcept {
                return mEntriesDrawn;
            }

            /// <summary>
            /// Steps the undo stack so the entry at 'index' (oldest first) is the last one applied: history.undo with
            /// the count of entries after it that are applied, or history.redo with the count up to it that are not.
            /// What a click on a row sends; public so tests and tools drive it. Nothing for the entry already last
            /// applied, an index past the entries, or while the stack is frozen. Returns whether a command was sent.
            /// </summary>
            bool step_to(editor_context &context, usize index);

            /// <summary>
            /// Undoes every entry applied, one history.undo with the cursor's count: what a click on the leading Start
            /// row sends. Nothing while none is applied or the stack is frozen. Returns whether a command was sent.
            /// </summary>
            bool rewind(editor_context &context);

            /// <summary>
            /// Who made an entry, as a row shows it: "Editor" for the editor's own UI, "Agent N" for an agent, "Client
            /// N" for another client, from the kind the stack told as the entry was pushed (undo_entry::source) and the
            /// entry's client id. Written into 'buffer' (at least 24 bytes), whose part written is returned.
            /// </summary>
            [[nodiscard]] static std::string_view source_text(
              undo_source source,
              u32 clientId,
              std::span<char> buffer
            ) noexcept;

            /// <summary>
            /// The leading row's label, the state before every entry.
            /// </summary>
            static constexpr std::string_view START_LABEL = "Start";

            /// <summary>
            /// The leading row's tooltip while the stack is not frozen.
            /// </summary>
            static constexpr std::string_view START_HINT = "Before every entry: a click undoes all those applied";

        private:
            void update_footer(editor_context &context);

            /// <summary>
            /// An entry's tooltip, written into mHint: how many commands it undoes and redoes and its size ("1 undo
            /// command, 2 redo commands, 340 bytes"), and on a line of its own FROZEN_HINT while 'frozen'.
            /// </summary>
            [[nodiscard]] std::string_view entry_hint(const undo_entry &entry, bool frozen);
    };
}
