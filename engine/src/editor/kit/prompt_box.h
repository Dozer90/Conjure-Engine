#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/types.h"

#include <optional>
#include <span>
#include <string_view>

namespace conjure::editor::kit::detail {
    struct view_frame;

    /// <summary>
    /// The darker box a prompt puts its content in, as wide as the line. Content taller than 'shown' scrolls. Place the
    /// content from origin() on while open() is true.
    /// </summary>
    class prompt_box final {
        private:
            widget_scope mFrame;
            layout_guard mBelow = {};       // the next line goes below the box, wherever its content ends
            view_frame *mView = nullptr;
            math::vec2 mOrigin = {};
            f32 mScroll = 0.0f;
            bool mOpen = false;

        public:
            prompt_box(f32 height, f32 shown, const math::vec2 &inset, f32 radius);
            ~prompt_box();

            prompt_box(const prompt_box &) = delete;
            prompt_box &operator=(const prompt_box &) = delete;
            prompt_box(prompt_box &&) = delete;
            prompt_box &operator=(prompt_box &&) = delete;

        public:
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            [[nodiscard]] const math::vec2 &origin() const noexcept {
                return mOrigin;
            }

            /// <summary>
            /// Distance from the content origin to the visible top. Uniform rows can skip
            /// directly to the first visible one without submitting the rows above it.
            /// </summary>
            [[nodiscard]] f32 scroll() const noexcept {
                return mScroll;
            }

            /// <summary>
            /// False for a line that is scrolled out of the box.
            /// </summary>
            [[nodiscard]] static bool shows(const rect &area);

            /// <summary>
            /// Scrolls the box, and the prompt around it, until all of 'area' is in view.
            /// </summary>
            static void reveal(const rect &area);
    };

    /// <summary>
    /// What is in a log_box: the room it takes and where each entry of it begins, from the top.
    /// </summary>
    struct log_content {
        math::vec2 size = {};
        f32 row = 0.0f;                         // the height of one row of text
        std::span<const f32> tops = {};
        std::span<const usize> numbers = {};    // rising; an entry keeps its own while others go. Empty: none goes
    };

    /// <summary>
    /// The box around the output of a step: 'area' whatever is in it. Output that is wider or taller than the room
    /// inside scrolls, with a thin bar for each direction it needs, and with the arrow and page keys once Tab has
    /// brought the keyboard to the box. It opens at the end of the output and stays there while lines are added, until
    /// somebody scrolls up. Then the lines in view stay where they are, also when older ones go. A change of 'state'
    /// brings it back to the end, and to the left. Place the lines from origin() on while open() is true.
    /// </summary>
    class log_box final {
        private:
            layout_guard mAround = {};      // the lines after the box go where they would without it
            widget_scope mFrame;
            math::vec2 mOrigin = {};
            bool mOpen = false;

        public:
            log_box(const rect &area, const log_content &content, i32 state);
            ~log_box();

            log_box(const log_box &) = delete;
            log_box &operator=(const log_box &) = delete;
            log_box(log_box &&) = delete;
            log_box &operator=(log_box &&) = delete;

        public:
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            [[nodiscard]] const math::vec2 &origin() const noexcept {
                return mOrigin;
            }

            /// <summary>
            /// How tall the box is that shows this much of the output, above the bar at its bottom.
            /// </summary>
            [[nodiscard]] static f32 height_for(f32 content);

            /// <summary>
            /// How much of a line shows in a box this wide, beside the bar at its right.
            /// </summary>
            [[nodiscard]] static f32 room(f32 width);
    };

    /// <summary>
    /// The pointer over something that a click follows.
    /// </summary>
    void show_link_pointer();

    /// <summary>
    /// The number of a step that is running, inside a ring. An arc as long as 'share' lies on it, or one that goes
    /// round while nobody knows how much is left.
    /// </summary>
    void running_mark(const rect &area, std::string_view number, std::optional<f32> share);

    /// <summary>
    /// Quiet words with a small triangle before them that show or hide something below: the triangle points right while
    /// it is hidden and down while it shows. True when they were pressed.
    /// </summary>
    [[nodiscard]] f32 disclosure_width(std::string_view label);
    [[nodiscard]] bool disclosure(std::string_view key, std::string_view label, const rect &area, bool shown);

    /// <summary>
    /// Puts the next line 'gap' below the last one instead of the window's own gap.
    /// </summary>
    void set_line_gap(f32 gap);

    /// <summary>
    /// Keeps the window's own gap below a widget that ends without one, such as a list.
    /// </summary>
    void ensure_line_gap();
}
