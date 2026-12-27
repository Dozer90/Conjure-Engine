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

// The Console: per-user Levels and Group duplicates, a category filter, Auto-scroll and Clear. Keep matching
// sequence numbers in arrival order. A repeat moves its group to the latest occurrence. Only arrivals, evictions
// and clicks update the row index. Steady frames read the visible rows by number and allocate nothing (3.16.10).
// The tab's badge still counts the warnings and errors since the last clear.

namespace conjure::editor::ui {

    class CONJURE_API console_panel final : public editor_panel {
        public:
            /// <summary>
            /// The keys of the panel's kit widgets (tests and automation find them in the frame record): the level
            /// dropdown and its list, the category field (its edit's id is kit::field_id(CATEGORY_KEY)), the
            /// Group duplicates and Auto-scroll checkboxes, the Clear button and the lines.
            /// </summary>
            static constexpr std::string_view LEVEL_KEY = "level";
            static constexpr std::string_view LEVEL_LIST_KEY = "level_list";
            static constexpr std::string_view CATEGORY_KEY = "category";
            static constexpr std::string_view GROUP_KEY = "group";
            static constexpr std::string_view FOLLOW_KEY = "follow";
            static constexpr std::string_view CLEAR_KEY = "clear";
            static constexpr std::string_view LINES_KEY = "lines";

        private:
            struct groups;

            std::unique_ptr<groups> mGroups{};
            u32 mLevels = DEFAULT_CONSOLE_LEVELS;
            u32 mMatchedLevels = 0;
            bool mLevelOverride = false;
            bool mGrouped = true;
            bool mMatchedGrouped = false;
            bool mSaveWarned = false;
            std::string mCategoryFilter = "";
            console_query mMatched = {};                // the filter mMatches was made with (category, level)
            std::vector<u64> mMatches = {};             // the matching lines' numbers, oldest first, from mMatchStart
            console_record mLine = {};                  // the line being drawn, its strings reused frame to frame
            std::array<char, core::LOG_TIME_LENGTH> mTimeText = {};     // the drawn line's time, "12:02:41.118"
            usize mMatchStart = 0;
            u64 mMatchedThrough = 0;                    // the newest line number the matches looked at
            u64 mNewestSeqShown = 0;
            u32 mLinesDrawn = 0;
            bool mAutoScroll = true;
            bool mMatchesKnown = false;                 // mMatches holds the matches of mMatched's filter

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
            /// The text the lines are filtered by ("" for every category): a line is listed when its category contains
            /// it, in any letter case (console_query::categoryPart).
            /// </summary>
            [[nodiscard]] const std::string &category_filter() const noexcept {
                return mCategoryFilter;
            }

            /// <summary>
            /// Sets the part of a category's name the lines are filtered by; "" lists every category.
            /// </summary>
            void set_category_filter(std::string_view category) {
                mCategoryFilter.assign(category);
            }

            /// <summary>
            /// True while the list keeps to its newest line (Auto-scroll).
            /// </summary>
            [[nodiscard]] bool auto_scroll() const noexcept {
                return mAutoScroll;
            }

        private:
            void draw_strip(editor_context &context);
            void save_choice(editor_context &context, u32 levelBit);
            void refresh_matches(const console_buffer &console);
    };
}
