#pragma once

#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/paint.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>

// The frame Project Settings and Preferences share: a window of its own (kit::panel_shell::set_window) with a search
// field over a list of pages at its left and the chosen page beside it. A search keeps the pages that hold a match and,
// on the page shown, only the rows that do. Drawn with the widget kit alone; main thread, inside an ImGui frame with a
// current kit context.

namespace conjure::editor::ui {

    /// <summary>
    /// One page of the list. Pages of one group follow each other, under its name.
    /// </summary>
    struct settings_page {
        std::string_view key = {};
        std::string_view title = {};
        std::string_view group = {};
    };

    /// <summary>
    /// What a search found something by, the weakest first. A page counts by the strongest match on it.
    /// </summary>
    enum class settings_match : u8 {
        NONE = 0,
        HELP,       // only what a row's help says
        NAME,       // a row's label, its name in the file, or an entry of a list
        TITLE       // the name of the page, or of a section on it
    };

    class settings_window {
        public:
            /// <summary>
            /// The window's first size at 100 % UI scale, for kit::panel_shell::set_window.
            /// </summary>
            static constexpr math::vec2 SIZE = math::vec2(900.0f, 560.0f);

            static constexpr std::string_view SEARCH_KEY = "search";
            static constexpr std::string_view NO_MATCH_KEY = "no_match";

        private:
            std::string mSelected = "";     // the chosen page's key; "": the first page
            std::string mShown = "";        // the key of the page the last frame drew; "": none
            std::string mQuery = "";
            std::string mSelectedQuery = "";    // what was searched for when the page was chosen
            bool mWholePage = true;         // the page shown was found by its title: every row of it shows

        public:
            /// <summary>
            /// Draws the column and opens the content for the page to draw, which is returned: the chosen one or, when
            /// a search finds others by more (settings_match), the first of those. A page chosen in the list of what
            /// this search found stays. Another page than in the last frame starts at its top. nullptr when nothing is
            /// to be drawn: the window's contents are clipped away, or no page matches, which the content then says.
            /// 'bestMatch' gives the strongest match among a page's rows and sections; it is not asked about a page
            /// whose title matches, as every title does without a search.
            /// </summary>
            [[nodiscard]] const settings_page *begin(
              kit::panel_shell &shell,
              std::span<const settings_page> pages,
              const std::function<settings_match(const settings_page &page)> &bestMatch
            );

            /// <summary>
            /// Whether a row of the page shown is drawn: always without a search, and on a page whose title matches it.
            /// Its label, its help, and its name in the file are searched.
            /// </summary>
            [[nodiscard]] bool shows(std::initializer_list<std::string_view> texts) const;

            /// <summary>
            /// Whether the search finds one of the texts, in any letter case. Every text matches an empty search.
            /// </summary>
            [[nodiscard]] bool finds(std::initializer_list<std::string_view> texts) const;

            /// <summary>
            /// How the search finds a row, by one of its names or by its help, and a section by one of its names.
            /// </summary>
            [[nodiscard]] settings_match match_row(
              std::initializer_list<std::string_view> names,
              std::string_view help
            ) const;
            [[nodiscard]] settings_match match_section(std::initializer_list<std::string_view> names) const;

            /// <summary>
            /// Whether the page shown was only found by some of its rows: the others are left out.
            /// </summary>
            [[nodiscard]] bool narrowed() const noexcept {
                return !mWholePage;
            }

            void select(std::string_view key);

            [[nodiscard]] std::string_view selected() const noexcept {
                return mSelected;
            }

            [[nodiscard]] std::string_view query() const noexcept {
                return mQuery;
            }

            void set_query(std::string_view query);
    };

    /// <summary>
    /// The field of a page's row, 'width' pixels wide at 100 % UI scale and never wider than the row's value slot.
    /// </summary>
    [[nodiscard]] kit::rect setting_slot(const kit::property_row &row, f32 width);
}
