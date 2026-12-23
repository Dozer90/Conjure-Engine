#include "conjure/editor/ui/panels/console_panel.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/console_buffer.h"
#include "conjure/editor/kit/kit.h"

#include "conjure/core/json/document.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string_view>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view CONSOLE_PANEL_STRIP_KEY = "tools";

        // The least level a line needs to be listed, in the order the dropdown's list shows them: every line, then
        // each level and those above it.
        constexpr std::array<core::log_level, 6> LEVELS = {
            core::log_level::TRACE,
            core::log_level::DEBUG,
            core::log_level::INFO,
            core::log_level::WARN,
            core::log_level::ERR,
            core::log_level::FATAL,
        };
        constexpr std::array<kit::list_row, LEVELS.size()> LEVEL_ROWS = {{
            {.text = "All levels"},
            {.text = "Debug"},
            {.text = "Info"},
            {.text = "Warning"},
            {.text = "Error"},
            {.text = "Fatal"},
        }};

        /// <summary>
        /// The dropdown's row of a level: the first level at or above it (a level past FATAL shows as Fatal).
        /// </summary>
        [[nodiscard]] usize level_row(core::log_level level) noexcept {
            for (usize index = 0; index < LEVELS.size(); ++index) {
                if (level <= LEVELS[index]) {
                    return index;
                }
            }
            return LEVELS.size() - 1;
        }

        /// <summary>
        /// A field of 'height' across 'area', centred in it.
        /// </summary>
        [[nodiscard]] kit::rect console_panel_centred_field(const kit::rect &area, f32 height) noexcept {
            return kit::rect::at(
              math::vec2(area.min.x, kit::centre_in(area.min.y, area.height(), height)),
              math::vec2(std::max(0.0f, area.width()), height)
            );
        }
    }

    console_panel::console_panel() :
        editor_panel("Console") {}

    console_panel::~console_panel() = default;

    void console_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        shell.set_flush(true);
        const u64 warnings = context.console().warning_count();
        if (warnings == 0) {
            return;
        }
        // A fixed buffer: the badge is published every frame and allocates nothing.
        std::array<char, 24> digits = {};
        const std::to_chars_result written = std::to_chars(digits.data(), digits.data() + digits.size(), warnings);
        const std::string_view count(digits.data(), static_cast<usize>(written.ptr - digits.data()));
        shell.set_badge(count, kit::tone::PLAY);
    }

    void console_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mLinesDrawn = 0;
        draw_strip(context);
        const console_buffer &console = context.console();
        refresh_matches(console);
        if (!shell.begin_content()) {
            return;
        }
        // Each line with the time it was logged at, in the time column (12 cells); Auto-scroll keeps the list at its
        // newest line while it is there. The time, level and category columns drag wider or narrower (#327).
        const kit::list_view_props props = {
          .rows = lines_listed(),
          .look = kit::list_look::LOG,
          .follow = mAutoScroll,
          .showTime = true,
          .resizable = true,
          .persistScope = "log:console",
        };
        kit::list_view lines(LINES_KEY, props);
        while (lines.step()) {
            for (usize index = lines.first(); index < lines.last(); ++index) {
                usize timeLength = 0;
                if (console.read_one(mMatches[mMatchStart + index], mLine)) {
                    // Into a buffer the panel keeps: a steady frame allocates nothing.
                    timeLength = core::format_log_time(mLine.time, mTimeText);
                } else {
                    // Let go by the ring since the frame began (another thread's push): an empty line this frame,
                    // gone from the list in the next.
                    mLine.category.clear();
                    mLine.text.clear();
                    mLine.level = core::log_level::INFO;
                }
                const kit::log_line line = {
                  .time = std::string_view(mTimeText.data(), timeLength),
                  .category = mLine.category,
                  .message = mLine.text,
                  .level = mLine.level,
                };
                lines.line(index, line);
                ++mLinesDrawn;
            }
        }
    }

    void console_panel::draw_strip(editor_context &context) {
        kit::toolbar_strip strip(CONSOLE_PANEL_STRIP_KEY, kit::strip_size::TOOL);
        const kit::token_set &tokens = kit::require_kit().tokens();

        // The least level shown: a dropdown whose list opens on the current one.
        const usize current = level_row(mMinLevel);
        const kit::dropdown_props level = {
          .label = LEVEL_ROWS[current].text,
          .height = kit::control_height::TINY,
          .open = kit::is_popup_open(LEVEL_LIST_KEY),
        };
        if (kit::dropdown(LEVEL_KEY, level)) {
            kit::open_popup(LEVEL_LIST_KEY);
        }
        (void) kit::tooltip("Lists the lines at this level and above");
        const kit::popup_list_props listProps = {.selected = current};
        if (const std::optional<usize> chosen = kit::popup_list(LEVEL_LIST_KEY, LEVEL_ROWS, listProps)) {
            mMinLevel = LEVELS[*chosen];
        }

        // The category filter takes the room the other items leave; a line is listed when its category contains the
        // text, whatever its letter case, as in the search boxes. Applied as it is typed (a live field).
        const kit::rect room = strip.spacer();
        const kit::text_field_props field = {
          .placeholder = "Filter by category",
          .height = kit::field_height::SMALL,
          .live = true,
        };
        (void) kit::text_field(
          CATEGORY_KEY,
          mCategoryFilter,
          field,
          console_panel_centred_field(room, tokens.px(kit::metric::ROW))
        );

        if (kit::checkbox(FOLLOW_KEY, {.label = "Auto-scroll", .checked = mAutoScroll})) {
            mAutoScroll = !mAutoScroll;
        }
        (void) kit::tooltip("Keeps the list at its newest line while it is there");
        if (kit::button(CLEAR_KEY, {.label = "Clear", .height = kit::control_height::TINY})) {
            support::fire_command(context, "console.clear", core::json::document::object());
        }

        // The ring's entry count, in a fixed buffer: the strip is drawn every frame and allocates nothing.
        const usize entries = context.console().size();
        const std::to_chars_result written = std::to_chars(mCountText.data(), mCountText.data() + 20, entries);
        const usize digits = static_cast<usize>(written.ptr - mCountText.data());
        // As people read a count: "1 entry", "2 entries".
        const std::string_view suffix = display::noun_for(entries, " entry", " entries");
        std::copy_n(suffix.data(), suffix.size(), mCountText.data() + digits);
        const std::string_view count(mCountText.data(), digits + suffix.size());
        kit::label({.text = count, .role = kit::type_role::CAPTION, .colour = kit::colour_token::MUTED});
    }

    void console_panel::refresh_matches(const console_buffer &console) {
        // Another filter starts the matches over: one walk of the ring, in the frame the filter changes.
        const bool sameFilter = mMatchesKnown && mMatched.minLevel == mMinLevel && mMatched.category == mCategoryFilter;
        if (!sameFilter) {
            mMatched.minLevel = mMinLevel;
            mMatched.category.assign(mCategoryFilter);
            mMatched.categoryPart = true;
            mMatches.clear();
            mMatchStart = 0;
            mMatchedThrough = 0;
            mMatchesKnown = true;
        }
        // The lines the ring let go (overwritten by new ones, or cleared) leave the front; the front's memory is
        // handed back once it is half the list, so a busy log costs a constant amount a line.
        const u64 first = console.first_seq();
        while (mMatchStart < mMatches.size() && mMatches[mMatchStart] < first) {
            ++mMatchStart;
        }
        if (mMatchStart > 0 && mMatchStart * 2 >= mMatches.size()) {
            mMatches.erase(mMatches.begin(), mMatches.begin() + static_cast<std::ptrdiff_t>(mMatchStart));
            mMatchStart = 0;
        }
        // Then the lines pushed since the last look, and only those.
        mMatched.sinceSeq = mMatchedThrough;
        mMatchedThrough = console.match(mMatched, mMatches);
        mNewestSeqShown = mMatches.size() > mMatchStart ? mMatches.back() : 0;
    }
}
