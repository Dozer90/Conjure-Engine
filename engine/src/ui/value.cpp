#include "conjure/ui/value.h"

#include "conjure/core/assert.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace conjure::ui {

    namespace {

        static_assert(sizeof(math::vec4) == 16, "a COLOUR value is four f32 in the inline bytes");
        static_assert(std::is_trivially_copyable_v<assets::asset_id>, "an ASSET value is copied as bytes");
        static_assert(sizeof(assets::asset_id) == 16, "an ASSET value fills the inline bytes");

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
        ValueType value_read_inline(const std::array<std::byte, 16> &bytes) noexcept {
            static_assert(sizeof(ValueType) <= 16, "inline values fit 16 bytes");
            ValueType value = {};
            std::memcpy(&value, bytes.data(), sizeof(ValueType));
            return value;
        }

        template <typename ValueType>
        void value_write_inline(std::array<std::byte, 16> &bytes, const ValueType &value) noexcept {
            static_assert(sizeof(ValueType) <= 16, "inline values fit 16 bytes");
            std::memcpy(bytes.data(), &value, sizeof(ValueType));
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
        }
        return "";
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

    value_view value_view::zero_of(value_kind kind) noexcept {
        switch (kind) {
            case value_kind::INT:
                return of_int(0);
            case value_kind::FLOAT:
                return of_float(0.0f);
            case value_kind::COLOUR:
                return of_colour(math::vec4(0.0f));
            case value_kind::STRING:
                return of_string({});
            case value_kind::ASSET:
                return of_asset({});
            default:
                return of_bool(false);
        }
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

    bool values_equal(const value_view &left, const value_view &right) noexcept {
        if (left.kind() != right.kind()) {
            return false;
        }
        switch (left.kind()) {
            case value_kind::BOOL:
                return left.as_bool() == right.as_bool();
            case value_kind::INT:
                return left.as_int() == right.as_int();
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
            case value_kind::STRING:
                return left.as_string() == right.as_string();
            case value_kind::ASSET:
                return left.as_asset() == right.as_asset();
            default:
                // Kinds the store does not hold never reach a view; two such views are BOOL false and equal above.
                return false;
        }
    }
}
