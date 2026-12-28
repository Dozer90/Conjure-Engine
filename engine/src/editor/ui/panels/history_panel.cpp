#include "conjure/editor/ui/panels/history_panel.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view HISTORY_PANEL_STRIP_KEY = "tools";

        // A client's unfinished edits become a step before the command moves the cursor.
        [[nodiscard]] const undo_stack &history_for_click(editor_context &context) {
            auto &stack = context.undo();
            if (!stack.frozen() && !stack.has_transaction(0)) {
                stack.split_client_groups();
            }
            return stack;
        }

        /// <summary>
        /// 'prefix', the number and 'suffix' written into 'buffer'; the part written (cut at the buffer's end).
        /// </summary>
        [[nodiscard]] std::string_view write_count(
          std::span<char> buffer,
          std::string_view prefix,
          u64 value,
          std::string_view suffix
        ) noexcept {
            usize length = std::min(prefix.size(), buffer.size());
            std::copy_n(prefix.data(), length, buffer.data());
            char *end = buffer.data() + buffer.size();
            const std::to_chars_result written = std::to_chars(buffer.data() + length, end, value);
            if (written.ec != std::errc()) {
                return std::string_view(buffer.data(), length);
            }
            length = static_cast<usize>(written.ptr - buffer.data());
            const usize copied = std::min(buffer.size() - length, suffix.size());
            std::copy_n(suffix.data(), copied, buffer.data() + length);
            return std::string_view(buffer.data(), length + copied);
        }
    }

    history_panel::history_panel() :
        editor_panel("History", false) {}

    history_panel::~history_panel() = default;

    std::string_view history_panel::source_text(undo_source source, u32 clientId, std::span<char> buffer) noexcept {
        if (source == undo_source::EDITOR) {
            return "Editor";
        }
        // The kind the stack told while the client was connected: an agent stays one after it disconnects.
        return write_count(buffer, source == undo_source::AGENT ? "Agent " : "Client ", clientId, {});
    }

    bool history_panel::rewind(editor_context &context) {
        const undo_stack &stack = history_for_click(context);
        const usize cursor = stack.cursor();
        if (stack.frozen() || cursor == 0) {
            return false;
        }
        support::fire_command(
          context,
          "history.undo",
          core::json::object({{"count", static_cast<u64>(cursor)}, {"countSkipped", true}})
        );
        return true;
    }

    bool history_panel::step_to(editor_context &context, usize index) {
        const undo_stack &stack = history_for_click(context);
        if (stack.frozen() || index >= stack.size()) {
            return false;
        }
        // The entry at 'index' is the last one applied when the cursor lies just above it.
        const usize wanted = index + 1;
        const usize cursor = stack.cursor();
        if (wanted == cursor) {
            return false;
        }
        const bool undo = wanted < cursor;
        const usize count = undo ? cursor - wanted : wanted - cursor;
        support::fire_command(
          context,
          undo ? "history.undo" : "history.redo",
          core::json::object({{"count", static_cast<u64>(count)}, {"countSkipped", true}})
        );
        return true;
    }

    void history_panel::update(editor_context &context) {
        (void) context;
        mShownLastFrame = mDrawnSinceUpdate;
        mDrawnSinceUpdate = false;
    }

    void history_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void history_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mEntriesDrawn = 0;
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        const undo_stack &stack = context.undo();
        {
            kit::toolbar_strip strip(HISTORY_PANEL_STRIP_KEY, kit::strip_size::TOOL);
            (void) strip.spacer();
            // Nothing to forget, or a stack play freezes: history.clear would be refused then, as undo and redo are.
            const bool clearable = stack.size() > 0 && !stack.frozen();
            const kit::disabled_scope off(!clearable);
            if (kit::button(CLEAR_KEY, {.label = "Clear", .height = kit::control_height::TINY}) && clearable) {
                support::fire_command(context, "history.clear", core::json::document::object());
            }
            (void) kit::tooltip(stack.frozen() ? CLEAR_FROZEN_HINT : CLEAR_HINT);
        }
        update_footer(context);
        shell.footer(mFooterStart, mFooterEnd);
        if (!shell.begin_content()) {
            return;
        }
        if (stack.size() == 0) {
            (void) kit::empty_state(EMPTY_KEY, {.icon = "history.undo", .text = "Nothing to undo yet"});
            return;
        }

        // Start first, then the entries oldest first: the stack's entries below its cursor are applied, the one just
        // below it is the current one (Start while none is). Row r > 0 is the entry r - 1, so the current one's row is
        // the cursor.
        const std::vector<const undo_entry *> entries = stack.entries();
        const usize cursor = stack.cursor();
        const bool frozen = stack.frozen();
        // The current entry is scrolled to as the list comes into view and whenever the stack moves; in between the
        // list stays where the user put it.
        if (!mShownLastFrame || stack.revision() != mShownRevision) {
            mRevealRow = cursor;
            mRevealFrames = REVEAL_FRAMES;
        }
        mShownRevision = stack.revision();
        mDrawnSinceUpdate = true;
        std::optional<usize> pressed = std::nullopt;
        bool pressedStart = false;
        {
            // While play freezes the stack the rows keep their look, readable (the history is still there to read);
            // history.undo and history.redo would be refused then, so step_to() and rewind() send nothing.
            kit::list_view list(ENTRIES_KEY, {.rows = entries.size() + 1, .look = kit::list_look::HISTORY});
            if (mRevealRow != kit::NO_VIEW_ROW) {
                list.reveal(mRevealRow);
            }
            while (list.step()) {
                for (usize row = list.first(); row < list.last(); ++row) {
                    if (row == mRevealRow && mRevealFrames > 0) {
                        --mRevealFrames;
                    }
                    if (row == 0) {
                        const kit::history_entry start = {.label = START_LABEL, .current = cursor == 0};
                        pressedStart = list.entry(0, start) || pressedStart;
                        (void) kit::tooltip(frozen ? FROZEN_HINT : START_HINT);
                        continue;
                    }
                    const usize index = row - 1;
                    const undo_entry &entry = *entries[index];
                    const kit::history_entry shown = {
                      .label = entry.label,
                      .detail = source_text(entry.source, entry.clientId, mSource),
                      .undone = index >= cursor,
                      .current = index + 1 == cursor,
                    };
                    if (list.entry(row, shown)) {
                        pressed = index;
                    }
                    // What the entry holds, and why its click sends nothing while play freezes the stack, while the
                    // pointer rests on its row (the row is the item submitted last).
                    (void) kit::tooltip(entry_hint(entry, frozen));
                    ++mEntriesDrawn;
                }
            }
        }
        if (mRevealFrames == 0) {
            mRevealRow = kit::NO_VIEW_ROW;
        }
        if (pressedStart) {
            (void) rewind(context);
        } else if (pressed.has_value()) {
            (void) step_to(context, *pressed);
        }
    }

    std::string_view history_panel::entry_hint(const undo_entry &entry, bool frozen) {
        const usize undo = entry.undo.size();
        const usize redo = entry.redo.size();
        const u64 bytes = entry.byteSize + entry.diskBytes;
        const std::format_to_n_result written = std::format_to_n(
          mHint.data(),
          static_cast<std::ptrdiff_t>(mHint.size()),
          "{} undo {}, {} redo {}, {}{}{}",
          undo,
          display::noun_for(undo, "command", "commands"),
          redo,
          display::noun_for(redo, "command", "commands"),
          core::str::format_bytes(bytes),
          frozen ? "\n" : "",
          frozen ? FROZEN_HINT : std::string_view()
        );
        const usize length = std::min(static_cast<usize>(std::max<std::ptrdiff_t>(written.size, 0)), mHint.size());
        return std::string_view(mHint.data(), length);
    }

    void history_panel::update_footer(editor_context &context) {
        const undo_stack &stack = context.undo();
        std::array<char, 48> text = {};
        const usize count = stack.size();
        mFooterStart.assign(write_count(text, {}, count, display::noun_for(count, " entry", " entries")));
        if (stack.frozen()) {
            mFooterEnd.assign("Frozen while playing");
            return;
        }
        const u64 bytes = stack.total_size();
        const bool large = bytes >= 10 * MIB;
        mFooterEnd.assign(write_count(text, {}, bytes / (large ? MIB : KIB), large ? " MiB" : " KiB"));
    }
}
