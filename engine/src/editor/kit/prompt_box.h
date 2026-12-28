#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/types.h"

#include <optional>

namespace conjure::editor::kit::detail {
    struct view_frame;

    /// <summary>
    /// The darker box a prompt puts its content in, as wide as the line. Content taller than 'shown' scrolls, and moves
    /// once to 'start' pixels from its top when that is given. Place the content from origin() on while open() is true.
    /// </summary>
    class prompt_box final {
        private:
            widget_scope mFrame;
            layout_guard mBelow = {};       // the next line goes below the box, wherever its content ends
            view_frame *mView = nullptr;
            math::vec2 mOrigin = {};
            bool mOpen = false;

        public:
            prompt_box(
              f32 height,
              f32 shown,
              const math::vec2 &inset,
              f32 radius,
              bool follow = false,
              std::optional<f32> start = {}
            );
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
            /// False for a line that is scrolled out of the box.
            /// </summary>
            [[nodiscard]] static bool shows(const rect &area);
    };

    /// <summary>
    /// A text on one line. When it is wider than its area, the wheel or a drag moves it sideways, and dots stand at
    /// each end that has more.
    /// </summary>
    void sliding_text(std::string_view key, std::string_view text, const rect &area);

    /// <summary>
    /// The pointer over something that a click follows.
    /// </summary>
    void show_link_pointer();

    /// <summary>
    /// The number of a step that is running, on a disc that swells and fades.
    /// </summary>
    void running_mark(const rect &area, std::string_view number);

    /// <summary>
    /// Puts the next line 'gap' below the last one instead of the window's own gap.
    /// </summary>
    void set_line_gap(f32 gap);

    /// <summary>
    /// Keeps the window's own gap below a widget that ends without one, such as a list.
    /// </summary>
    void ensure_line_gap();
}
