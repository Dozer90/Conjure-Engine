#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"

#include "conjure/core/uuid.h"
#include "conjure/ui/value.h"
#include "conjure/ui/value_data.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::ui;

namespace {

    f32 value_test_nan_with_payload(u32 payload) {
        return std::bit_cast<f32>(0x7FC00000u | payload);
    }
}

TEST_SUITE("ui/value") {

    TEST_CASE("value_view - each factory holds its kind and reads back") {
        const assets::asset_id asset(1, 2);
        CHECK(value_view::of_bool(true).as_bool());
        CHECK(value_view::of_int(-12).as_int() == -12);
        CHECK(value_view::of_float(2.5f).as_float() == 2.5f);
        CHECK(value_view::of_colour(math::vec4(0.1f, 0.2f, 0.3f, 0.4f)).as_colour() ==
              math::vec4(0.1f, 0.2f, 0.3f, 0.4f));
        CHECK(value_view::of_string("Score").as_string() == "Score");
        CHECK(value_view::of_asset(asset).as_asset() == asset);
        CHECK(value_view::of_enum(3).as_enum() == 3);
        CHECK(value_view::of_id(0xFEDCBA9876543210ull).as_id() == 0xFEDCBA9876543210ull);
        CHECK(value_view::of_datetime(-1500).as_datetime() == -1500);
        CHECK(value_view::of_duration(-7).as_duration() == -7);
        const anchor_value anchor = value_view::of_anchor({.entity = 9, .offset = {1.0f, -2.0f, 3.5f}}).as_anchor();
        CHECK(anchor.entity == 9);
        CHECK(anchor.offset == math::vec3(1.0f, -2.0f, 3.5f));
        CHECK(value_view::of_bytes(value_kind::RECORD, "abc").bytes() == "abc");
        CHECK(value_view::of_string("x").kind() == value_kind::STRING);
        CHECK(value_view{}.kind() == value_kind::BOOL);
        CHECK_FALSE(value_view{}.as_bool());
    }

    TEST_CASE("value_view - zero_of gives each stored kind's zero") {
        CHECK(values_equal(value_view::zero_of(value_kind::INT), value_view::of_int(0)));
        CHECK(values_equal(value_view::zero_of(value_kind::FLOAT), value_view::of_float(0.0f)));
        CHECK(values_equal(value_view::zero_of(value_kind::COLOUR), value_view::of_colour(math::vec4(0.0f))));
        CHECK(values_equal(value_view::zero_of(value_kind::STRING), value_view::of_string("")));
        CHECK(values_equal(value_view::zero_of(value_kind::ASSET), value_view::of_asset({})));
        CHECK(values_equal(value_view::zero_of(value_kind::BOOL), value_view::of_bool(false)));
        CHECK(values_equal(value_view::zero_of(value_kind::ENUM), value_view::of_enum(0)));
        CHECK(values_equal(value_view::zero_of(value_kind::ID), value_view::of_id(0)));
        CHECK(values_equal(value_view::zero_of(value_kind::DATETIME), value_view::of_datetime(0)));
        CHECK(values_equal(value_view::zero_of(value_kind::DURATION), value_view::of_duration(0)));
        CHECK(values_equal(value_view::zero_of(value_kind::ANCHOR), value_view::of_anchor({})));
        CHECK(values_equal(value_view::zero_of(value_kind::RECORD), value_view::of_bytes(value_kind::RECORD, "")));
        std::string text = {};
        append_field(text, value_view::of_string(""));
        CHECK(value_view::zero_of(value_kind::LOCALISED_TEXT).bytes() == text);
        CHECK(value_view::zero_of(value_kind::LIST).bytes() == list_writer().finish().bytes());
    }

    TEST_CASE("value_view - an inline value's storage gives the value back, and a kind that views bytes has none") {
        const std::initializer_list<value_view> values = {
          value_view::of_bool(true), value_view::of_int(-5), value_view::of_float(0.5f), value_view::of_enum(2),
          value_view::of_colour(math::vec4(0.1f, 0.2f, 0.3f, 1.0f)), value_view::of_asset(assets::asset_id(3, 4)),
          value_view::of_id(1ull << 40), value_view::of_datetime(-1), value_view::of_duration(1ll << 40),
          value_view::of_anchor({.entity = 1ull << 40, .offset = math::vec3(1.0f)})
        };
        for (const value_view &value : values) {
            CAPTURE(value_kind_name(value.kind()));
            CHECK_FALSE(views_bytes(value.kind()));
            CHECK(inline_size(value.kind()) <= sizeof(inline_value));
            CHECK(values_equal(value_view::of_inline(value.kind(), value.inline_bytes()), value));
            CHECK(value.bytes().empty());
        }
        CHECK(inline_size(value_kind::ANCHOR) == 20);
        for (const value_kind kind :
             {value_kind::STRING, value_kind::LOCALISED_TEXT, value_kind::RECORD, value_kind::LIST}) {
            CHECK(views_bytes(kind));
            CHECK(inline_size(kind) == 0);
        }
        value_view refused = value_view::of_int(1);
        {
            conjure::testing::expect_assert guard = {};
            refused = value_view::of_bytes(value_kind::ID, "12345678");
            CHECK(guard.count() == conjure::testing::expected_asserts(1));
        }
        CHECK(refused.as_id() == 0);
        // True is one value, whatever its byte.
        inline_value two = {};
        two[0] = std::byte{2};
        CHECK(values_equal(value_view::of_inline(value_kind::BOOL, two), value_view::of_bool(true)));
    }

    TEST_CASE("value_view - a read of the wrong kind asserts and returns zero") {
        const value_view number = value_view::of_int(4);
        f32 read = 1.0f;
        {
            conjure::testing::expect_assert guard = {};
            read = number.as_float();
            CHECK(guard.count() == conjure::testing::expected_asserts(1));
        }
        CHECK(read == 0.0f);
        std::string_view text = "unchanged";
        {
            conjure::testing::expect_assert guard = {};
            text = number.as_string();
            CHECK(guard.count() == conjure::testing::expected_asserts(1));
        }
        CHECK(text.empty());
    }

    TEST_CASE("values_equal - FLOAT treats every NaN as one value and -0 as +0") {
        const f32 quiet = std::numeric_limits<f32>::quiet_NaN();
        CHECK(values_equal(value_view::of_float(quiet), value_view::of_float(quiet)));
        CHECK(values_equal(value_view::of_float(value_test_nan_with_payload(1)),
          value_view::of_float(value_test_nan_with_payload(0x1234))));
        CHECK(values_equal(value_view::of_float(-quiet), value_view::of_float(quiet)));
        const f32 signalling = std::bit_cast<f32>(0x7F800001u);
        const f32 negativePayload = std::bit_cast<f32>(0xFFC00001u);
        CHECK(values_equal(value_view::of_float(signalling), value_view::of_float(quiet)));
        CHECK(values_equal(value_view::of_float(negativePayload), value_view::of_float(signalling)));
        CHECK(values_equal(value_view::of_float(-0.0f), value_view::of_float(0.0f)));
        CHECK_FALSE(values_equal(value_view::of_float(quiet), value_view::of_float(0.0f)));
        CHECK_FALSE(values_equal(value_view::of_float(1.0f), value_view::of_float(std::nextafter(1.0f, 2.0f))));
        CHECK(values_equal(value_view::of_float(std::numeric_limits<f32>::infinity()),
          value_view::of_float(std::numeric_limits<f32>::infinity())));
        CHECK_FALSE(values_equal(value_view::of_float(std::numeric_limits<f32>::infinity()),
          value_view::of_float(-std::numeric_limits<f32>::infinity())));
    }

    TEST_CASE("values_equal - COLOUR compares channel by channel with the FLOAT rules") {
        const f32 quiet = std::numeric_limits<f32>::quiet_NaN();
        CHECK(values_equal(value_view::of_colour(math::vec4(-0.0f, 0.5f, quiet, 1.0f)),
          value_view::of_colour(math::vec4(0.0f, 0.5f, value_test_nan_with_payload(7), 1.0f))));
        CHECK_FALSE(values_equal(value_view::of_colour(math::vec4(0.0f, 0.5f, 0.5f, 1.0f)),
          value_view::of_colour(math::vec4(0.0f, 0.5f, 0.5f, 0.999f))));
    }

    TEST_CASE("values_equal - STRING compares bytes") {
        CHECK(values_equal(value_view::of_string("abc"), value_view::of_string(std::string("abc"))));
        CHECK_FALSE(values_equal(value_view::of_string("abc"), value_view::of_string("ABC")));
        CHECK_FALSE(values_equal(value_view::of_string("abc"), value_view::of_string("abc ")));
        CHECK_FALSE(values_equal(value_view::of_string(std::string_view("a\0b", 3)), value_view::of_string("a")));
        // Precomposed and decomposed e-acute are different bytes, so different values (no normalisation).
        CHECK_FALSE(values_equal(value_view::of_string("\xC3\xA9"), value_view::of_string("e\xCC\x81")));
        CHECK(values_equal(value_view::of_string(""), value_view::of_string({})));
    }

    TEST_CASE("values_equal - BOOL, INT and ASSET compare their values") {
        CHECK(values_equal(value_view::of_bool(true), value_view::of_bool(true)));
        CHECK_FALSE(values_equal(value_view::of_bool(true), value_view::of_bool(false)));
        CHECK(values_equal(value_view::of_int(-1), value_view::of_int(-1)));
        CHECK_FALSE(values_equal(value_view::of_int(5), value_view::of_int(7)));
        CHECK(values_equal(value_view::of_asset(assets::asset_id(3, 4)), value_view::of_asset(assets::asset_id(3, 4))));
        CHECK_FALSE(values_equal(value_view::of_asset(assets::asset_id(3, 4)),
          value_view::of_asset(assets::asset_id(3, 5))));
    }

    TEST_CASE("values_equal - ENUM, ID, DATETIME and DURATION compare their values, ANCHOR its offset as FLOAT") {
        CHECK_FALSE(values_equal(value_view::of_enum(1), value_view::of_enum(2)));
        CHECK_FALSE(values_equal(value_view::of_id(1), value_view::of_id(1ull << 32)));
        CHECK(values_equal(value_view::of_datetime(-5), value_view::of_datetime(-5)));
        CHECK_FALSE(values_equal(value_view::of_duration(5), value_view::of_duration(-5)));
        CHECK_FALSE(values_equal(value_view::of_duration(5), value_view::of_datetime(5)));
        const anchor_value anchor = {.entity = 4, .offset = {0.0f, 1.0f, 2.0f}};
        CHECK(values_equal(value_view::of_anchor(anchor),
          value_view::of_anchor({.entity = 4, .offset = {-0.0f, 1.0f, 2.0f}})));
        CHECK_FALSE(values_equal(value_view::of_anchor(anchor),
          value_view::of_anchor({.entity = 4, .offset = {0.0f, 1.0f, 2.5f}})));
        CHECK_FALSE(values_equal(value_view::of_anchor(anchor),
          value_view::of_anchor({.entity = 5, .offset = {0.0f, 1.0f, 2.0f}})));
    }

    TEST_CASE("values_equal - a text, a record and a list compare field by field under each kind's rule") {
        const auto record = [](f32 number, std::string_view name) {
            std::string fields = {};
            append_field(fields, value_view::of_string(name));
            append_field(fields, value_view::of_float(number));
            return fields;
        };
        const std::string zero = record(0.0f, "a");
        const std::string minusZero = record(-0.0f, "a");
        const std::string one = record(1.0f, "a");
        REQUIRE(zero != minusZero);
        for (const value_kind kind : {value_kind::RECORD, value_kind::LOCALISED_TEXT}) {
            CAPTURE(value_kind_name(kind));
            CHECK(values_equal(value_view::of_bytes(kind, zero), value_view::of_bytes(kind, minusZero)));
            CHECK_FALSE(values_equal(value_view::of_bytes(kind, zero), value_view::of_bytes(kind, one)));
            CHECK_FALSE(values_equal(value_view::of_bytes(kind, zero), value_view::of_bytes(kind, zero + zero)));
            CHECK_FALSE(values_equal(value_view::of_bytes(kind, zero), value_view::of_bytes(kind, "")));
        }
        const auto list = [](std::initializer_list<std::string_view> rows) {
            list_writer writer = {};
            for (const std::string_view row : rows) {
                writer.add_row(row);
            }
            return std::string(writer.finish().bytes());
        };
        const std::string rows = list({zero, one});
        const auto equal = [&rows](const std::string &other) {
            return values_equal(value_view::of_bytes(value_kind::LIST, rows),
              value_view::of_bytes(value_kind::LIST, other));
        };
        CHECK(equal(list({minusZero, one})));
        CHECK_FALSE(equal(list({one, zero})));      // the order of the rows is part of the value
        CHECK_FALSE(equal(list({zero})));
        CHECK_FALSE(equal(list({zero, one, one})));
    }

    TEST_CASE("values_equal - values of different kinds are never equal") {
        CHECK_FALSE(values_equal(value_view::of_int(0), value_view::of_float(0.0f)));
        CHECK_FALSE(values_equal(value_view::of_bool(false), value_view::of_int(0)));
        CHECK_FALSE(values_equal(value_view::of_string(""), value_view::of_bool(false)));
    }

    TEST_CASE("value_kind - every kind has a name and keeps its number") {
        CHECK(value_kind_name(value_kind::COLOUR) == "COLOUR");
        CHECK(value_kind_name(value_kind::LIST) == "LIST");
        CHECK(value_kind_name(value_kind::DURATION) == "DURATION");
        // Contract hashes and generated code name kinds by their values: a new kind goes after the last one.
        CHECK(static_cast<u8>(value_kind::LIST) == 12);
        CHECK(static_cast<u8>(value_kind::DURATION) == 13);
    }

    TEST_CASE("change_origin - each origin maps to its method") {
        CHECK(method_of(change_origin::BACKEND) == change_method::SCRIPT);
        CHECK(method_of(change_origin::USER) == change_method::DIRECT);
        CHECK(method_of(change_origin::EDITOR) == change_method::TOOL);
        CHECK(method_of(change_origin::AGENT) == change_method::TOOL);
        CHECK(method_of(change_origin::PREVIEW) == change_method::TOOL);
        CHECK(method_of(change_origin::APPLY_STATE) == change_method::TOOL);
        CHECK(method_of(change_origin::RELOAD) == change_method::TOOL);
        CHECK(method_of(change_origin::RESET) == change_method::RESET);
        CHECK(method_of(change_origin::FRONTEND) == change_method::INDIRECT);
        CHECK(method_of(change_origin::DEFAULT) == change_method::INDIRECT);
    }

    TEST_CASE("change_cause - is 8 bytes and defaults to no place") {
        const change_cause cause = {};
        CHECK(sizeof(change_cause) == 8);
        CHECK(cause.placeInstance == INVALID_INSTANCE_SLOT);
        CHECK(cause.placeNode == NO_NODE);
        CHECK(cause.method == change_method::INDIRECT);
        CHECK(cause.flags == change_cause_flags::NONE);
        CHECK(cause == change_cause{});
    }

    TEST_CASE("value - the STRING cap is 64 KiB") {
        CHECK(MAX_STRING_BYTES == 65536u);
        CHECK(DEFAULT_STRING_CAPACITY == 256u);
    }
}
