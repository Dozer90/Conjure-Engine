#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"

#include "conjure/core/error.h"
#include "conjure/ui/value_data.h"

#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::ui;

namespace {

    [[nodiscard]] std::string value_data_fields(std::initializer_list<value_view> values) {
        std::string fields = {};
        for (const value_view &value : values) {
            append_field(fields, value);
        }
        return fields;
    }

    // Whether the check refuses the bytes as a value of 'kind'.
    [[nodiscard]] bool value_data_refused(
      value_kind kind,
      std::string_view bytes,
      const record_type *record = nullptr
    ) {
        const core::result<void> checked = check_value(value_view::of_bytes(kind, bytes), 0, record);
        CHECK((checked.has_value() || checked.get_error().is(core::error_code::INVALID_ARGUMENT)));
        return !checked.has_value();
    }
}

TEST_SUITE("ui/value_data") {

    TEST_CASE("field_reader - gives back the fields of a record in order") {
        const std::string name = value_data_fields({value_view::of_string("hud.count"), value_view::of_string("n"),
                                                    value_view::of_int(3)});
        const std::initializer_list<value_view> values = {
          value_view::of_bool(true), value_view::of_int(-2), value_view::of_float(1.5f), value_view::of_enum(1),
          value_view::of_colour(math::vec4(0.0f, 0.25f, 0.5f, 1.0f)), value_view::of_string("sword"),
          value_view::of_bytes(value_kind::LOCALISED_TEXT, name), value_view::of_asset(assets::asset_id(8, 9)),
          value_view::of_id(77), value_view::of_datetime(1), value_view::of_duration(-1), value_view::of_string("")
        };
        const std::string record = value_data_fields(values);
        field_reader reader(record);
        for (const value_view &value : values) {
            CAPTURE(value_kind_name(value.kind()));
            CHECK_FALSE(reader.at_end());
            const std::optional<value_view> field = reader.next();
            REQUIRE(field.has_value());
            CHECK(values_equal(*field, value));
        }
        CHECK(reader.at_end());
        CHECK_FALSE(reader.next().has_value());
    }

    TEST_CASE("field_reader - stops where the bytes are no field") {
        const std::string whole = value_data_fields({value_view::of_string("sword"), value_view::of_id(4)});
        for (usize size = 1; size < whole.size(); ++size) {
            CAPTURE(size);
            field_reader reader(std::string_view(whole).substr(0, size));
            usize read = 0;
            while (reader.next()) {
                ++read;
            }
            CHECK(read == (size >= 10 ? 1 : 0));        // the text takes 1 + 4 + 5 bytes
            CHECK(reader.at_end() == (size == 10));
        }
        for (const char kind : {static_cast<char>(value_kind::ANCHOR), static_cast<char>(value_kind::RECORD),
                                static_cast<char>(value_kind::LIST), char{99}}) {
            const std::string bytes = std::string(1, kind) + std::string(24, '\0');
            CHECK_FALSE(field_reader(bytes).next().has_value());
        }
    }

    TEST_CASE("append_field - an ANCHOR, a RECORD or a LIST is no field") {
        std::string record = {};
        conjure::testing::expect_assert guard = {};
        append_field(record, value_view::of_anchor({}));
        append_field(record, value_view::zero_of(value_kind::RECORD));
        append_field(record, value_view::zero_of(value_kind::LIST));
        CHECK(guard.count() == conjure::testing::expected_asserts(3));
        CHECK(record.empty());
    }

    TEST_CASE("list_writer - a list has the rows added, and a warm writer allocates nothing") {
        const std::string sword = value_data_fields({value_view::of_string("sword"), value_view::of_int(1)});
        const std::string bow = value_data_fields({value_view::of_string("bow"), value_view::of_int(2)});
        list_writer writer = {};
        CHECK(list_view(writer.finish().bytes()).size() == 0);
        writer.add_row(sword);
        writer.add_row({});
        writer.add_row(bow);
        const value_view list = writer.finish();
        CHECK(list.kind() == value_kind::LIST);
        const list_view rows(list.bytes());
        REQUIRE(rows.size() == 3);
        CHECK(rows.row(0) == sword);
        CHECK(rows.row(1).empty());
        CHECK(rows.row(2) == bow);
        CHECK(rows.row(3).empty());

        usize size = 0;
        CONJURE_CHECK_NO_ALLOCATIONS({
            writer.clear();
            writer.add_row(bow);
            writer.add_row(sword);
            size = writer.finish().bytes().size();
        });
        CHECK(size == 12 + bow.size() + sword.size());
    }

    TEST_CASE("list_view - bytes that do not hold the rows they say have none") {
        CHECK(list_view("").size() == 0);
        CHECK(list_view("abc").size() == 0);
        CHECK(list_view(std::string_view("\x02\0\0\0\0\0\0\0", 8)).size() == 0);
        CHECK(list_view("\xFF\xFF\xFF\xFF").size() == 0);
        // A row that ends before it starts, or past the last byte, reads as empty.
        const std::string_view crossed = std::string_view("\x02\0\0\0\x02\0\0\0\x01\0\0\0ab", 14);
        CHECK(list_view(crossed).row(0) == "ab");
        CHECK(list_view(crossed).row(1).empty());
        CHECK(list_view(std::string_view("\x01\0\0\0\x09\0\0\0ab", 10)).row(0).empty());
    }

    TEST_CASE("check_value - a value outside what its type holds is refused") {
        CONJURE_CHECK_OK(check_value(value_view::of_enum(1), 2, nullptr));
        CONJURE_CHECK_ERROR(check_value(value_view::of_enum(2), 2, nullptr), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(check_value(value_view::of_enum(0), 0, nullptr), core::error_code::INVALID_ARGUMENT);
        // 0001-01-01T00:00:00Z and 9999-12-31T23:59:59.999Z.
        for (const i64 last : {-62'135'596'800'000ll, 253'402'300'799'999ll}) {
            const i64 past = last < 0 ? last - 1 : last + 1;
            CONJURE_CHECK_OK(check_value(value_view::of_datetime(last), 0, nullptr));
            CONJURE_CHECK_ERROR(check_value(value_view::of_datetime(past), 0, nullptr),
              core::error_code::INVALID_ARGUMENT);
        }
        CONJURE_CHECK_OK(check_value(value_view::of_duration(-922'337'203'685'477), 0, nullptr));
        CONJURE_CHECK_ERROR(check_value(value_view::of_duration(std::numeric_limits<i64>::min()), 0, nullptr),
          core::error_code::INVALID_ARGUMENT);
        const std::string longest(MAX_STRING_BYTES, 'x');
        CHECK_FALSE(value_data_refused(value_kind::STRING, longest));
        CHECK(value_data_refused(value_kind::STRING, longest + "x"));
    }

    TEST_CASE("check_value - a text has a key and at most four arguments, each named once") {
        const auto refused = [](std::initializer_list<value_view> fields) {
            return value_data_refused(value_kind::LOCALISED_TEXT, value_data_fields(fields));
        };
        const value_view key = value_view::of_string("hud.objective");
        const value_view one = value_view::of_int(1);
        const auto name = [](std::string_view text) { return value_view::of_string(text); };
        CHECK_FALSE(refused({key}));
        CHECK_FALSE(refused({name("")}));
        CHECK_FALSE(refused({key, name("count"), one, name("who"), name("Ada"), name("at"), value_view::of_datetime(5),
                             name("left"), value_view::of_duration(5)}));
        CHECK(refused({}));
        CHECK(refused({one}));
        CHECK(refused({name(std::string(1025, 'k'))}));
        CHECK(refused({key, name("count")}));
        CHECK(refused({key, name("1st"), one}));
        CHECK(refused({key, one, one}));
        CHECK(refused({key, name("a"), one, name("a"), one}));
        CHECK(refused({key, name("a"), value_view::of_bool(true)}));
        CHECK(refused({key, name("a"), one, name("b"), one, name("c"), one, name("d"), one, name("e"), one}));
        CHECK(value_data_refused(value_kind::LOCALISED_TEXT, value_data_fields({key}) + "x"));
    }

    TEST_CASE("check_value - a record has its type's fields, and a list only such rows") {
        const record_type item = {
          .fields = {{.kind = value_kind::STRING}, {.kind = value_kind::ENUM, .enumValues = 2}}
        };
        const std::string sword = value_data_fields({value_view::of_string("sword"), value_view::of_enum(1)});
        CHECK_FALSE(value_data_refused(value_kind::RECORD, sword, &item));
        CHECK(value_data_refused(value_kind::RECORD, sword));
        CHECK(value_data_refused(value_kind::RECORD, "", &item));
        CHECK(value_data_refused(value_kind::RECORD, value_data_fields({value_view::of_string("sword")}), &item));
        CHECK(value_data_refused(value_kind::RECORD, sword + value_data_fields({value_view::of_int(1)}), &item));
        CHECK(value_data_refused(
          value_kind::RECORD,
          value_data_fields({value_view::of_string("sword"), value_view::of_enum(2)}),
          &item
        ));
        CHECK(value_data_refused(
          value_kind::RECORD,
          value_data_fields({value_view::of_enum(1), value_view::of_string("sword")}),
          &item
        ));

        list_writer writer = {};
        writer.add_row(sword);
        writer.add_row(sword);
        const std::string rows(writer.finish().bytes());
        CHECK_FALSE(value_data_refused(value_kind::LIST, rows, &item));
        CHECK_FALSE(value_data_refused(value_kind::LIST, list_writer().finish().bytes(), &item));
        CHECK(value_data_refused(value_kind::LIST, "", &item));
        CHECK(value_data_refused(value_kind::LIST, rows + "x", &item));
        CHECK(value_data_refused(value_kind::LIST, std::string_view(rows).substr(0, rows.size() - 1), &item));
        writer.add_row(value_data_fields({value_view::of_int(1)}));
        CHECK(value_data_refused(value_kind::LIST, writer.finish().bytes(), &item));
    }

    TEST_CASE("check_value - a list holds 65,536 rows and refuses one more") {
        list_writer writer = {};
        for (u32 row = 0; row < MAX_LIST_ROWS; ++row) {
            writer.add_row({});
        }
        CHECK_FALSE(value_data_refused(value_kind::LIST, writer.finish().bytes()));
        writer.add_row({});
        CHECK(value_data_refused(value_kind::LIST, writer.finish().bytes()));
    }
}
