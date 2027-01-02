#pragma once

#include "conjure/editor/console_buffer.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/api.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The Console: per-user Levels and Group duplicates, a search, Auto-scroll and Clear. Keep matching
// sequence numbers in arrival order. A repeat moves its group to the latest occurrence. Only arrivals, evictions
// and filter or grouping changes update the row index. Steady frames read the visible rows by number and allocate
// nothing (3.16.10).
// The tab's badge still counts the warnings and errors since the last clear.
//
// Wide panels keep the two fields in the strip. In a narrow panel, a button slides them open over the other controls.
// They stay while either holds text or the focus. Ctrl+F focuses the message field in both layouts. Both filters
// last for the session.

namespace conjure::editor::ui {

    /// <summary>
    /// What a double click on a message leads to: an object of the open scene, or a file or folder from "assets".
    /// </summary>
    struct console_goal {
        core::uuid object = {};
        std::string path = "";
    };

    class CONJURE_API console_panel final : public editor_panel {
        public:
            /// <summary>
            /// The keys of the panel's kit widgets (tests and automation find them in the frame record): the level
            /// dropdown and its list, the narrow search button, the message and category fields (an edit's id
            /// is kit::field_id(MESSAGE_KEY)), the wide message clear button, the narrow button that clears both,
            /// the Group duplicates and Auto-scroll checkboxes, the Clear button, the lines, and what stands in their
            /// place when the search finds none.
            /// </summary>
            static constexpr std::string_view LEVEL_KEY = "level";
            static constexpr std::string_view LEVEL_LIST_KEY = "level_list";
            static constexpr std::string_view SEARCH_KEY = "search";
            static constexpr std::string_view MESSAGE_KEY = "message";
            static constexpr std::string_view CATEGORY_KEY = "category";
            static constexpr std::string_view CLEAR_MESSAGE_KEY = "clear_message";
            static constexpr std::string_view CLEAR_SEARCH_KEY = "clear_search";
            static constexpr std::string_view GROUP_KEY = "group";
            static constexpr std::string_view FOLLOW_KEY = "follow";
            static constexpr std::string_view CLEAR_KEY = "clear";
            static constexpr std::string_view LINES_KEY = "lines";
            static constexpr std::string_view NO_MATCH_KEY = "no_match";

        private:
            struct groups;

            /// <summary>
            /// A row of the list: a message's own, or one occurrence under a group's headline.
            /// </summary>
            struct row_id {
                u64 sequence = 0;                       // kit::log_line::sequence; 0 is no row
                bool occurrence = false;

                [[nodiscard]] bool operator==(const row_id &) const = default;
            };

            std::unique_ptr<groups> mGroups{};
            u32 mLevels = DEFAULT_CONSOLE_LEVELS;
            u32 mMatchedLevels = 0;
            bool mLevelOverride = false;
            bool mGrouped = true;
            bool mMatchedGrouped = false;
            bool mSaveWarned = false;
            std::string mMessageFilter = "";
            std::string mCategoryFilter = "";
            std::string mMatchedCategory = "";          // the filters the matches were made with
            std::string mMatchedMessage = "";
            std::vector<u64> mMatches = {};             // the matching lines' numbers, oldest first, from mMatchStart
            console_record mLine = {};                  // the line being drawn, its strings reused frame to frame
            std::array<char, core::LOG_TIME_LENGTH> mTimeText = {};     // the drawn line's time, "12:02:41.118"
            usize mMatchStart = 0;
            u64 mIndexedFirst = 1;                      // the oldest slot still held, including lines hidden by filters
            u64 mIndexedThrough = 0;
            u64 mNewestSeqShown = 0;
            u32 mLinesDrawn = 0;
            f32 mSearchShown = 0.0f;                    // how far the search has slid open, 0 to 1, before easing
            bool mSearchOpen = false;                   // where it slides to
            bool mWide = true;                          // start wide if the fields fit on the first draw
            bool mFocusSearch = false;                  // the message field takes the focus when it is drawn next
            bool mAutoScroll = true;
            row_id mSelected = {};
            std::string mSelectedText = "";             // what Ctrl+C copies
            std::string_view mNote = {};                // why the selected row leads nowhere
            std::optional<console_goal> mGoal = std::nullopt;       // what take_goal() hands out

        public:
            console_panel();
            ~console_panel() override;

        public:
            /// <summary>
            /// The tab's badge: the console's warnings and errors since the last clear (console_buffer::warning_count),
            /// in the play tone; none while there are none. The body begins at the window's edges
            /// (kit::panel_shell::set_flush): the filter strip and the lines run across the panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The lines the last draw drew (the list's visible rows).
            /// </summary>
            [[nodiscard]] u32 lines_drawn() const noexcept {
                return mLinesDrawn;
            }

            /// <summary>
            /// The lines the last draw listed: every line the ring holds that the filter matches.
            /// </summary>
            [[nodiscard]] usize lines_listed() const noexcept {
                return mMatches.size() - mMatchStart;
            }

            /// <summary>
            /// The sequence number of the newest record the last draw listed (0 when it listed none). The panel
            /// lists every matching record the ring holds, so this follows console_buffer::last_seq() for unfiltered
            /// logs.
            /// </summary>
            [[nodiscard]] u64 newest_seq_shown() const noexcept {
                return mNewestSeqShown;
            }

            /// <summary>The lowest ticked level, OFF if none.</summary>
            [[nodiscard]] core::log_level min_level() const noexcept;

            /// <summary>For this panel, select this level and all higher ones.</summary>
            void set_min_level(core::log_level level) noexcept;

            /// <summary>
            /// The text searched for in the messages ("" for every message): a line is listed when its message contains
            /// it, in any letter case, and its category matches category_filter() too.
            /// </summary>
            [[nodiscard]] const std::string &message_filter() const noexcept {
                return mMessageFilter;
            }

            /// <summary>
            /// Sets the part of a message the lines are filtered by; "" lists every message. A text opens the search.
            /// </summary>
            void set_message_filter(std::string_view message) {
                mMessageFilter.assign(message);
            }

            /// <summary>
            /// The text the lines are filtered by ("" for every category): a line is listed when its category contains
            /// it, in any letter case (console_query::categoryPart).
            /// </summary>
            [[nodiscard]] const std::string &category_filter() const noexcept {
                return mCategoryFilter;
            }

            /// <summary>
            /// Sets the part of a category's name the lines are filtered by; "" lists every category. A text opens the
            /// search.
            /// </summary>
            void set_category_filter(std::string_view category) {
                mCategoryFilter.assign(category);
            }

            /// <summary>
            /// What the last double click leads to, once. The workspace takes it after its panels drew and shows it in
            /// the Scene view and the Inspector, or in Assets.
            /// </summary>
            [[nodiscard]] std::optional<console_goal> take_goal() noexcept {
                return std::exchange(mGoal, std::nullopt);
            }

            /// <summary>
            /// True while the list keeps to its newest line (Auto-scroll).
            /// </summary>
            [[nodiscard]] bool auto_scroll() const noexcept {
                return mAutoScroll;
            }

        private:
            void draw_strip(editor_context &context);
            [[nodiscard]] f32 draw_search(kit::toolbar_strip &strip, f32 controlsWidth);
            void open_search(bool open);
            void save_choice(editor_context &context, u32 levelBit);
            void refresh_matches(const console_buffer &console);
            void follow_line(editor_context &context);
    };
}
