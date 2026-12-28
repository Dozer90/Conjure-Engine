#include "conjure/ui/value.h"

#include "conjure/ui/value_data.h"

#include "conjure/core/assert.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace conjure::ui {

    namespace {

        static_assert(std::is_trivially_copyable_v<assets::asset_id>, "an ASSET value is copied as bytes");

        // What a value with nothing in it views: a text whose key is the empty STRING, and the count of no rows.
        constexpr std::string_view VALUE_EMPTY_TEXT = std::string_view("\x05\0\0\0\0", 5);
        constexpr std::string_view VALUE_EMPTY_LIST = std::string_view("\0\0\0\0", 4);
        static_assert(static_cast<u8>(value_kind::STRING) == 5);

        // The bits a FLOAT compares by (19 5.4): every NaN is one quiet NaN and -0 is +0.
        u32 value_canonical_float_bits(f32 value) noexcept {
            if (std::isnan(value)) {
                return std::bit_cast<u32>(std::numeric_limits<f32>::quiet_NaN());
            }
            if (value == 0.0f) {
                return 0u;
            }
            return std::bit_cast<u32>(value);
        }

        template <typename ValueType>
        ValueType value_read_inline(const inline_value &bytes) noexcept {
            static_assert(sizeof(ValueType) <= sizeof(inline_value), "inline values fit their storage");
            ValueType value = {};
            std::memcpy(&value, bytes.data(), sizeof(ValueType));
            return value;
        }

        template <typename ValueType>
        void value_write_inline(inline_value &bytes, const ValueType &value) noexcept {
            static_assert(sizeof(ValueType) <= sizeof(inline_value), "inline values fit their storage");
            std::memcpy(bytes.data(), &value, sizeof(ValueType));
        }

        // An ANCHOR's storage: the entity, then the offset.
        constexpr usize VALUE_ANCHOR_OFFSET = sizeof(u64);

        // Two texts or two records: their fields in turn.
        bool value_fields_equal(std::string_view left, std::string_view right) noexcept {
            if (left == right) {
                return true;
            }
            field_reader leftFields(left);
            field_reader rightFields(right);
            for (;;) {
                const std::optional<value_view> leftField = leftFields.next();
                const std::optional<value_view> rightField = rightFields.next();
                if (!leftField || !rightField) {
                    return leftFields.at_end() && rightFields.at_end();
                }
                if (!values_equal(*leftField, *rightField)) {
                    return false;
                }
            }
        }

        bool value_rows_equal(std::string_view left, std::string_view right) noexcept {
            if (left == right) {
                return true;
            }
            const list_view leftRows(left);
            const list_view rightRows(right);
            if (leftRows.size() != rightRows.size()) {
                return false;
            }
            for (u32 row = 0; row < leftRows.size(); ++row) {
                if (!value_fields_equal(leftRows.row(row), rightRows.row(row))) {
                    return false;
                }
            }
            return true;
        }
    }

    std::string_view value_kind_name(value_kind kind) noexcept {
        switch (kind) {
            case value_kind::BOOL:
                return "BOOL";
            case value_kind::INT:
                return "INT";
            case value_kind::FLOAT:
                return "FLOAT";
            case value_kind::ENUM:
                return "ENUM";
            case value_kind::COLOUR:
                return "COLOUR";
            case value_kind::STRING:
                return "STRING";
            case value_kind::LOCALISED_TEXT:
                return "LOCALISED_TEXT";
            case value_kind::ASSET:
                return "ASSET";
            case value_kind::ID:
                return "ID";
            case value_kind::DATETIME:
                return "DATETIME";
            case value_kind::ANCHOR:
                return "ANCHOR";
            case value_kind::RECORD:
                return "RECORD";
            case value_kind::LIST:
                return "LIST";
            case value_kind::DURATION:
                return "DURATION";
        }
        return "";
    }

    usize inline_size(value_kind kind) noexcept {
        switch (kind) {
            case value_kind::BOOL:
                return 1;
            case value_kind::INT:
            case value_kind::FLOAT:
            case value_kind::ENUM:
                return 4;
            case value_kind::ID:
            case value_kind::DATETIME:
            case value_kind::DURATION:
                return 8;
            case value_kind::COLOUR:
            case value_kind::ASSET:
                return 16;
            case value_kind::ANCHOR:
                return VALUE_ANCHOR_OFFSET + 3 * sizeof(f32);
            case value_kind::STRING:
            case value_kind::LOCALISED_TEXT:
            case value_kind::RECORD:
            case value_kind::LIST:
                return 0;
        }
        return 0;
    }

    value_view value_view::of_bool(bool value) noexcept {
        value_view view = {};
        view.mKind = value_kind::BOOL;
        view.mBytes[0] = value ? std::byte{1} : std::byte{0};
        return view;
    }

    value_view value_view::of_int(i32 value) noexcept {
        value_view view = {};
        view.mKind = value_kind::INT;
        value_write_inline(view.mBytes, value);
        return view;
    }

    value_view value_view::of_float(f32 value) noexcept {
        value_view view = {};
        view.mKind = value_kind::FLOAT;
        value_write_inline(view.mBytes, value);
        return view;
    }

    value_view value_view::of_colour(math::vec4 value) noexcept {
        value_view view = {};
        view.mKind = value_kind::COLOUR;
        const std::array<f32, 4> channels = {value.x, value.y, value.z, value.w};
        value_write_inline(view.mBytes, channels);
        return view;
    }

    value_view value_view::of_string(std::string_view utf8) noexcept {
        value_view view = {};
        view.mKind = value_kind::STRING;
        view.mText = utf8;
        return view;
    }

    value_view value_view::of_asset(assets::asset_id value) noexcept {
        value_view view = {};
        view.mKind = value_kind::ASSET;
        value_write_inline(view.mBytes, value);
        return view;
    }

    value_view value_view::of_enum(u32 place) noexcept {
        value_view view = {};
        view.mKind = value_kind::ENUM;
        value_write_inline(view.mBytes, place);
        return view;
    }

    value_view value_view::of_id(u64 value) noexcept {
        value_view view = {};
        view.mKind = value_kind::ID;
        value_write_inline(view.mBytes, value);
        return view;
    }

    value_view value_view::of_datetime(i64 milliseconds) noexcept {
        value_view view = {};
        view.mKind = value_kind::DATETIME;
        value_write_inline(view.mBytes, milliseconds);
        return view;
    }

    value_view value_view::of_duration(i64 milliseconds) noexcept {
        value_view view = {};
        view.mKind = value_kind::DURATION;
        value_write_inline(view.mBytes, milliseconds);
        return view;
    }

    value_view value_view::of_anchor(const anchor_value &value) noexcept {
        value_view view = {};
        view.mKind = value_kind::ANCHOR;
        const std::array<f32, 3> offset = {value.offset.x, value.offset.y, value.offset.z};
        value_write_inline(view.mBytes, value.entity);
        std::memcpy(view.mBytes.data() + VALUE_ANCHOR_OFFSET, offset.data(), sizeof(offset));
        return view;
    }

    value_view value_view::of_bytes(value_kind kind, std::string_view encoded) noexcept {
        if (!views_bytes(kind)) {
            CONJURE_ASSERT(false, "value_view::of_bytes: a {} is an inline value", value_kind_name(kind));
            return zero_of(kind);
        }
        value_view view = {};
        view.mKind = kind;
        view.mText = encoded;
        return view;
    }

    value_view value_view::of_inline(value_kind kind, const inline_value &bytes) noexcept {
        if (views_bytes(kind)) {
            CONJURE_ASSERT(false, "value_view::of_inline: a {} views its bytes", value_kind_name(kind));
            return zero_of(kind);
        }
        if (kind == value_kind::BOOL) {
            return of_bool(bytes[0] != std::byte{0});       // true is one value however its writer spelled it
        }
        value_view view = {};
        view.mKind = kind;
        view.mBytes = bytes;
        return view;
    }

    value_view value_view::zero_of(value_kind kind) noexcept {
        value_view view = {};
        view.mKind = kind;
        if (kind == value_kind::LOCALISED_TEXT) {
            view.mText = VALUE_EMPTY_TEXT;
        } else if (kind == value_kind::LIST) {
            view.mText = VALUE_EMPTY_LIST;
        }
        return view;
    }

    bool value_view::as_bool() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::BOOL, "value_view: read as BOOL, holds {}", value_kind_name(mKind));
        return mKind == value_kind::BOOL && mBytes[0] != std::byte{0};
    }

    i32 value_view::as_int() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::INT, "value_view: read as INT, holds {}", value_kind_name(mKind));
        return mKind == value_kind::INT ? value_read_inline<i32>(mBytes) : 0;
    }

    f32 value_view::as_float() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::FLOAT, "value_view: read as FLOAT, holds {}", value_kind_name(mKind));
        return mKind == value_kind::FLOAT ? value_read_inline<f32>(mBytes) : 0.0f;
    }

    math::vec4 value_view::as_colour() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::COLOUR, "value_view: read as COLOUR, holds {}", value_kind_name(mKind));
        if (mKind != value_kind::COLOUR) {
            return math::vec4(0.0f);
        }
        const std::array<f32, 4> channels = value_read_inline<std::array<f32, 4>>(mBytes);
        return math::vec4(channels[0], channels[1], channels[2], channels[3]);
    }

    std::string_view value_view::as_string() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::STRING, "value_view: read as STRING, holds {}", value_kind_name(mKind));
        return mKind == value_kind::STRING ? mText : std::string_view{};
    }

    assets::asset_id value_view::as_asset() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::ASSET, "value_view: read as ASSET, holds {}", value_kind_name(mKind));
        return mKind == value_kind::ASSET ? value_read_inline<assets::asset_id>(mBytes) : assets::asset_id{};
    }

    u32 value_view::as_enum() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::ENUM, "value_view: read as ENUM, holds {}", value_kind_name(mKind));
        return mKind == value_kind::ENUM ? value_read_inline<u32>(mBytes) : 0u;
    }

    u64 value_view::as_id() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::ID, "value_view: read as ID, holds {}", value_kind_name(mKind));
        return mKind == value_kind::ID ? value_read_inline<u64>(mBytes) : 0u;
    }

    i64 value_view::as_datetime() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::DATETIME, "value_view: read as DATETIME, holds {}", value_kind_name(mKind));
        return mKind == value_kind::DATETIME ? value_read_inline<i64>(mBytes) : 0;
    }

    i64 value_view::as_duration() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::DURATION, "value_view: read as DURATION, holds {}", value_kind_name(mKind));
        return mKind == value_kind::DURATION ? value_read_inline<i64>(mBytes) : 0;
    }

    anchor_value value_view::as_anchor() const noexcept {
        CONJURE_ASSERT(mKind == value_kind::ANCHOR, "value_view: read as ANCHOR, holds {}", value_kind_name(mKind));
        if (mKind != value_kind::ANCHOR) {
            return {};
        }
        std::array<f32, 3> offset = {};
        std::memcpy(offset.data(), mBytes.data() + VALUE_ANCHOR_OFFSET, sizeof(offset));
        return {.entity = value_read_inline<u64>(mBytes), .offset = math::vec3(offset[0], offset[1], offset[2])};
    }

    bool values_equal(const value_view &left, const value_view &right) noexcept {
        if (left.kind() != right.kind()) {
            return false;
        }
        switch (left.kind()) {
            case value_kind::BOOL:
            case value_kind::INT:
            case value_kind::ENUM:
            case value_kind::ASSET:
            case value_kind::ID:
            case value_kind::DATETIME:
            case value_kind::DURATION:
                return left.inline_bytes() == right.inline_bytes();
            case value_kind::FLOAT:
                return value_canonical_float_bits(left.as_float()) == value_canonical_float_bits(right.as_float());
            case value_kind::COLOUR: {
                const math::vec4 leftColour = left.as_colour();
                const math::vec4 rightColour = right.as_colour();
                for (math::vec4::length_type channel = 0; channel < 4; ++channel) {
                    if (value_canonical_float_bits(leftColour[channel]) !=
                        value_canonical_float_bits(rightColour[channel])) {
                        return false;
                    }
                }
                return true;
            }
            case value_kind::ANCHOR: {
                const anchor_value leftAnchor = left.as_anchor();
                const anchor_value rightAnchor = right.as_anchor();
                bool equal = leftAnchor.entity == rightAnchor.entity;
                for (math::vec3::length_type axis = 0; axis < 3; ++axis) {
                    equal = equal && value_canonical_float_bits(leftAnchor.offset[axis]) ==
                      value_canonical_float_bits(rightAnchor.offset[axis]);
                }
                return equal;
            }
            case value_kind::STRING:
                return left.bytes() == right.bytes();
            case value_kind::LOCALISED_TEXT:
            case value_kind::RECORD:
                return value_fields_equal(left.bytes(), right.bytes());
            case value_kind::LIST:
                return value_rows_equal(left.bytes(), right.bytes());
        }
        return false;
    }
}
