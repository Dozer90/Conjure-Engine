#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <charconv>
#include <cstring>

// The state rules the kit's controls and fields share (docs/design/04b_editor_widget_kit.md 3.16.2).

namespace conjure::editor::kit::detail {

    colour_token field_line(item_state_flags look, bool editing, bool invalid, bool persisted) noexcept {
        if (editing || (look & item_state_flags::HELD) == item_state_flags::HELD) {
            return colour_token::ACCENT;
        }
        if (invalid) {
            return colour_token::ERR;
        }
        if (persisted) {
            return colour_token::PERSIST;
        }
        if ((look & item_state_flags::HOVERED) == item_state_flags::HOVERED) {
            return colour_token::FAINT;
        }
        return colour_token::CONTROL_LINE;
    }

    void focus_ring(const painter &paint, item_state_flags look, const rect &bounds, f32 radius, corner_flags corners) {
        if ((look & item_state_flags::FOCUSED) != item_state_flags::FOCUSED) {
            return;
        }
        paint.ring(bounds, colour_token::FOCUS_RING, radius, paint.tokens().px(metric::LINE_WIDTH), 0.0f, corners);
    }

    widget_options options_of(widget_kind kind, bool passive) noexcept {
        widget_options options = {};
        options.kind = kind;
        options.interactive = !passive;
        options.focusable = !passive;
        return options;
    }

    widget_options field_options(widget_kind kind) noexcept {
        widget_options options = {};
        options.kind = kind;
        options.interactive = false;
        options.typed = true;
        return options;
    }

    widget_options frame_options(widget_kind kind) noexcept {
        widget_options options = {};
        options.kind = kind;
        options.interactive = false;
        options.hoverable = false;
        options.focusable = false;
        return options;
    }

    math::vec2 fill_size(const math::vec2 &size, f32 width) {
        if (width > 0.0f) {
            return math::vec2(width, size.y);
        }
        return math::vec2(std::max(0.0f, available_width()), size.y);
    }

    hidden_label::hidden_label(std::string_view key) noexcept {
        CONJURE_ASSERT(key.size() <= MAX_FIELD_KEY, "a field key is at most MAX_FIELD_KEY bytes");
        const usize length = std::min(key.size(), MAX_FIELD_KEY);
        mText[0] = '#';
        mText[1] = '#';
        if (length > 0) {
            std::memcpy(mText.data() + 2, key.data(), length);
        }
        mLength = length + 2;
        mText[mLength] = '\0';
    }

    std::string_view index_key(usize index, std::array<char, 24> &buffer) noexcept {
        const std::to_chars_result written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), index);
        return std::string_view(buffer.data(), static_cast<usize>(written.ptr - buffer.data()));
    }
}
