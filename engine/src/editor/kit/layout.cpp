#include "conjure/editor/kit/layout.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"

#include <charconv>
#include <cmath>
#include <format>
#include <string>
#include <system_error>

// The pure layout core (docs/design/04b_editor_widget_kit.md 3.16.1, graft 3).

namespace conjure::editor::kit {

    namespace {
        [[nodiscard]] f32 non_negative(f32 value) noexcept {
            return std::isfinite(value) && value > 0.0f ? value : 0.0f;
        }

        /// <summary>
        /// Reads an unsigned decimal number of the track list ("150", "2.5"); false for anything else, a sign included.
        /// </summary>
        [[nodiscard]] bool parse_length(std::string_view text, f32 &value) noexcept {
            if (text.empty() || text.front() == '-' || text.front() == '+') {
                return false;
            }
            f32 parsed = 0.0f;
            const std::from_chars_result read = std::from_chars(text.data(), text.data() + text.size(), parsed);
            if (read.ec != std::errc() || read.ptr != text.data() + text.size() || !std::isfinite(parsed)) {
                return false;
            }
            value = parsed;
            return true;
        }

        [[nodiscard]] core::error template_error(usize position, std::string_view track, std::string_view reason) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("track {} ('{}') {}", position + 1, track, reason)
            );
        }
    }

    rect snap(const rect &area) noexcept {
        return rect{
          math::vec2(std::round(area.min.x), std::round(area.min.y)),
          math::vec2(std::round(area.max.x), std::round(area.max.y))
        };
    }

    row_layout::row_layout(f32 gap, f32 paddingStart, f32 paddingEnd) noexcept :
        mGap(non_negative(gap)),
        mPaddingStart(non_negative(paddingStart)),
        mPaddingEnd(non_negative(paddingEnd)) {}

    usize row_layout::fixed(f32 size) noexcept {
        return add(slot{slot_kind::FIXED, size, 1.0f});
    }

    usize row_layout::fit(f32 measuredSize) noexcept {
        return add(slot{slot_kind::FIT, measuredSize, 1.0f});
    }

    usize row_layout::fill(f32 weight, f32 minimum) noexcept {
        return add(slot{slot_kind::FILL, minimum, weight});
    }

    usize row_layout::add(const slot &value) noexcept {
        CONJURE_ASSERT(mCount < MAX_ROW_SLOTS, "a row_layout holds at most MAX_ROW_SLOTS slots");
        if (mCount >= MAX_ROW_SLOTS) {
            return MAX_ROW_SLOTS;
        }
        slot cleaned = value;
        cleaned.size = non_negative(value.size);
        cleaned.weight = std::isfinite(value.weight) && value.weight > 0.0f ? value.weight : 1.0f;
        mSlots[mCount] = cleaned;
        ++mCount;
        return mCount - 1;
    }

    const slot &row_layout::at(usize index) const noexcept {
        CONJURE_ASSERT(index < mCount, "row_layout::at past the last slot");
        return mSlots[index < mCount ? index : 0];
    }

    f32 row_layout::minimum_extent() const noexcept {
        f32 total = mPaddingStart + mPaddingEnd;
        for (usize index = 0; index < mCount; ++index) {
            total += mSlots[index].size;
        }
        if (mCount > 1) {
            total += mGap * static_cast<f32>(mCount - 1);
        }
        return total;
    }

    row_arrangement row_layout::arrange(f32 origin, f32 extent) const noexcept {
        row_arrangement result = {};
        result.count = mCount;
        const f32 available = non_negative(extent);
        const f32 free = available - minimum_extent();
        f32 totalWeight = 0.0f;
        for (usize index = 0; index < mCount; ++index) {
            if (mSlots[index].kind == slot_kind::FILL) {
                totalWeight += mSlots[index].weight;
            }
        }
        result.overflow = free < 0.0f ? -free : 0.0f;
        const f32 shared = free > 0.0f && totalWeight > 0.0f ? free : 0.0f;

        f32 cursor = (std::isfinite(origin) ? origin : 0.0f) + mPaddingStart;
        for (usize index = 0; index < mCount; ++index) {
            const slot &current = mSlots[index];
            f32 size = current.size;
            if (current.kind == slot_kind::FILL) {
                size += shared * current.weight / totalWeight;
            }
            result.boxes[index] = slot_box{cursor, size};
            cursor += size + mGap;
        }
        return result;
    }

    core::result<row_layout> row_layout::from_template(
      std::string_view tracks,
      f32 gap,
      f32 paddingStart,
      f32 paddingEnd
    ) {
        constexpr std::string_view FRACTION_SUFFIX = "fr";
        constexpr std::string_view FIT_PREFIX = "fit:";
        row_layout row(gap, paddingStart, paddingEnd);
        usize position = 0;
        usize cursor = 0;
        while (cursor < tracks.size()) {
            if (tracks[cursor] == ' ' || tracks[cursor] == '\t') {
                ++cursor;
                continue;
            }
            usize end = cursor;
            while (end < tracks.size() && tracks[end] != ' ' && tracks[end] != '\t') {
                ++end;
            }
            const std::string_view track = tracks.substr(cursor, end - cursor);
            cursor = end;
            if (row.size() == MAX_ROW_SLOTS) {
                return template_error(position, track, std::format("exceeds the {} tracks a row holds", MAX_ROW_SLOTS));
            }
            f32 value = 0.0f;
            if (track.starts_with(FIT_PREFIX)) {
                if (!parse_length(track.substr(FIT_PREFIX.size()), value)) {
                    return template_error(position, track, "is not fit:<pixels>");
                }
                (void) row.fit(value);
            } else if (track.ends_with(FRACTION_SUFFIX)) {
                if (!parse_length(track.substr(0, track.size() - FRACTION_SUFFIX.size()), value) || !(value > 0.0f)) {
                    return template_error(position, track, "is not a positive fraction such as 1fr");
                }
                (void) row.fill(value);
            } else {
                if (!parse_length(track, value)) {
                    return template_error(position, track, "is not a length in pixels, a fraction or fit:<pixels>");
                }
                (void) row.fixed(value);
            }
            ++position;
        }
        if (row.empty()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "the track list is empty");
        }
        return row;
    }

    f32 centre_in(f32 start, f32 extent, f32 size) noexcept {
        return std::floor(start + (extent - size) * 0.5f);
    }
}
