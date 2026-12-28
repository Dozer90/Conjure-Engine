#include "conjure/testing/doctest.h"

#include "../ui_test_support.h"
#include "ui/model/document.h"
#include "ui/model/literal.h"
#include "ui/model/program.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"
#include "conjure/ui/value_data.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The value kinds of a contract (docs/design/19_ui_system.md 7.2, 18.8): each kind's literal, the enums and records
// they name, what the contract hash covers, the cooked form, and the refusal of a kind the store does not hold.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::detail;
using namespace conjure::ui::testing;

namespace {

    constexpr std::string_view LITERAL_TEST_TYPES = R"("enums": [{"name": "Difficulty", "values": ["EASY", "HARD"]}],
"records": [{"name": "Item", "key": "Key", "fields": [
  {"id": 1, "name": "Key", "kind": "STRING"},
  {"id": 2, "name": "Count", "kind": "INT", "default": 1},
  {"id": 3, "name": "Icon", "kind": "ASSET", "assetType": "image", "default": "assets://ui/bar.png"},
  {"id": 4, "name": "Level", "kind": "ENUM", "enum": "Difficulty", "default": "HARD"},
  {"id": 5, "name": "Label", "kind": "LOCALISED_TEXT"},
  {"id": 6, "name": "Added", "kind": "DATETIME"}]},
 {"name": "Pair", "fields": [{"id": 1, "name": "Left", "kind": "INT"}, {"id": 2, "name": "Right", "kind": "INT"}]}])";

    // A document whose contract has 'types' (its enums and records, "" for none) and 'properties'.
    [[nodiscard]] std::string kinds_document(std::string_view types, std::string_view properties) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 2,
"nextMemberId": 100, "contract": {"name": "Kinds", )";
        text += types;
        text += types.empty() ? "" : ",\n";
        text += "\"properties\": [";
        text += properties;
        text += R"(]}, "root": {"id": 1, "type": "panel"}})";
        return text;
    }

    [[nodiscard]] core::result<parsed_document> parse_kinds(
      std::string_view types,
      std::string_view properties,
      std::vector<ui_diagnostic> &diagnostics
    ) {
        return parse_document(kinds_document(types, properties), "kinds.ui.json", diagnostics);
    }

    // The contract of a document the reader takes.
    [[nodiscard]] program_contract kinds_contract(std::string_view types, std::string_view properties) {
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<parsed_document> parsed = parse_kinds(types, properties, diagnostics);
        REQUIRE_MESSAGE(parsed.has_value(), (diagnostics.empty() ? "" : diagnostics[0].message));
        return std::move(parsed).value().program.contract;
    }

    // The one problem the reader finds.
    [[nodiscard]] ui_diagnostic kinds_problem(std::string_view types, std::string_view properties) {
        std::vector<ui_diagnostic> diagnostics = {};
        CONJURE_CHECK_ERROR(parse_kinds(types, properties, diagnostics), ui_error::DOCUMENT_INVALID);
        REQUIRE_MESSAGE(diagnostics.size() == 1, "diagnostics: " << diagnostics.size());
        return diagnostics[0];
    }

    // A property "Value" of 'kind' (its name in quotes, and the member that names its type) with a default.
    [[nodiscard]] std::string value_property(std::string_view kind, std::string_view defaultValue) {
        std::string text = R"({"id": 1, "name": "Value", "kind": )";
        text += kind;
        text += ", \"default\": ";
        text += defaultValue;
        text += "}";
        return text;
    }

    [[nodiscard]] program_value value_of(std::string_view kind, std::string_view literal) {
        const program_contract contract = kinds_contract(LITERAL_TEST_TYPES, value_property(kind, literal));
        REQUIRE(contract.properties.size() == 1);
        return contract.properties[0].defaultValue;
    }

    [[nodiscard]] ui_diagnostic problem_of(std::string_view kind, std::string_view literal) {
        return kinds_problem(LITERAL_TEST_TYPES, value_property(kind, literal));
    }

    [[nodiscard]] u64 hash_of(std::string_view types, std::string_view properties) {
        return kinds_contract(types, properties).hash;
    }
}

TEST_CASE("literal - ENUM is a name of its enum and keeps its place") {
    const program_value value = value_of(R"("ENUM", "enum": "Difficulty")", R"("HARD")");
    CHECK(value.kind == program_kind::ENUM);
    CHECK(value.integer == 1);
    const ui_diagnostic unknown = problem_of(R"("ENUM", "enum": "Difficulty")", R"("hard")");
    CHECK(unknown.code == "UI_SCHEMA");
    CHECK(unknown.pointer == "/contract/properties/0/default");
    CHECK(unknown.message == "'hard' is not a value of 'Difficulty'");
    CHECK(problem_of(R"("ENUM", "enum": "Difficulty")", "1").code == "UI_SCHEMA");
    CHECK(problem_of(R"("ENUM", "enum": "Item")", R"("EASY")").pointer == "/contract/properties/0/enum");
    CHECK(problem_of(R"("ENUM")", R"("EASY")").pointer == "/contract/properties/0/enum");
}

TEST_CASE("literal - LOCALISED_TEXT is a key and up to four typed arguments") {
    const program_value plain = value_of(R"("LOCALISED_TEXT")", R"({"key": "hud.score"})");
    CHECK(plain.kind == program_kind::LOCALISED_TEXT);
    CHECK(plain.text == "hud.score");
    CHECK(plain.items.empty());
    CHECK(value_of(R"("LOCALISED_TEXT")", R"({"key": ""})").text.empty());
    const auto long_key = [](usize size) { return R"({"key": ")" + std::string(size, 'k') + "\"}"; };
    CHECK(value_of(R"("LOCALISED_TEXT")", long_key(PROGRAM_TEXT_KEY_MAX_BYTES)).text.size() ==
          PROGRAM_TEXT_KEY_MAX_BYTES);
    CHECK(problem_of(R"("LOCALISED_TEXT")", long_key(PROGRAM_TEXT_KEY_MAX_BYTES + 1)).pointer ==
          "/contract/properties/0/default/key");

    const program_value filled = value_of(
      R"("LOCALISED_TEXT")",
      R"({"key": "hud.score", "args": {"count": 3, "share": 0.5, "whole": 2.0, "in": "Ada"}})"
    );
    CHECK(filled.names == std::vector<std::string>{"count", "share", "whole", "in"});
    REQUIRE(filled.items.size() == 4);
    CHECK(filled.items[0].kind == program_kind::INT);
    CHECK(filled.items[0].integer == 3);
    CHECK(filled.items[1].kind == program_kind::FLOAT);
    CHECK(filled.items[1].numbers[0] == 0.5f);
    CHECK(filled.items[2].kind == program_kind::FLOAT);
    CHECK(filled.items[3].kind == program_kind::STRING);
    CHECK(filled.items[3].text == "Ada");

    // A date and a duration say what they are; a date in a string alone is a STRING.
    const program_value typed = value_of(
      R"("LOCALISED_TEXT")",
      R"({"key": "hud.saved", "args": {"at": {"kind": "DATETIME", "value": "1970-01-01T00:00:01Z"},
"for": {"kind": "DURATION", "value": 1500}, "text": "1970-01-01T00:00:01Z"}})"
    );
    REQUIRE(typed.items.size() == 3);
    CHECK(typed.items[0].kind == program_kind::DATETIME);
    CHECK(program_milliseconds(typed.items[0]) == 1000);
    CHECK(typed.items[1].kind == program_kind::DURATION);
    CHECK(program_milliseconds(typed.items[1]) == 1500);
    CHECK(typed.items[2].kind == program_kind::STRING);
    const auto argument_problem = [](std::string_view argument) {
        return problem_of(R"("LOCALISED_TEXT")", R"({"key": "a", "args": {"at": )" + std::string(argument) + "}}");
    };
    CHECK(argument_problem(R"({"kind": "DATETIME", "value": "1970-01-01"})").code == "UI_DATETIME_FORMAT");
    CHECK(argument_problem(R"({"kind": "INT", "value": 1})").code == "UI_SCHEMA");
    CHECK(argument_problem(R"({"kind": "DATETIME"})").pointer == "/contract/properties/0/default/args/at");

    CHECK(problem_of(R"("LOCALISED_TEXT")", R"("hud.score")").code == "UI_SCHEMA");
    CHECK(problem_of(R"("LOCALISED_TEXT")", R"({"args": {}})").pointer == "/contract/properties/0/default/key");
    CHECK(problem_of(R"("LOCALISED_TEXT")", R"({"key": "a", "text": "b"})").code == "UI_SCHEMA");
    const std::string_view five = R"({"key": "a", "args": {"a": 1, "b": 1, "c": 1, "d": 1, "e": 1}})";
    CHECK(problem_of(R"("LOCALISED_TEXT")", five).pointer == "/contract/properties/0/default/args");
    CHECK(problem_of(R"("LOCALISED_TEXT")", R"({"key": "a", "args": {"1st": 1}})").code == "UI_NAME_INVALID");
    CHECK(problem_of(R"("LOCALISED_TEXT")", R"({"key": "a", "args": {"a": 1, "a": 2}})").code == "UI_SCHEMA");
    CHECK(problem_of(R"("LOCALISED_TEXT")", R"({"key": "a", "args": {"a": true}})").pointer ==
          "/contract/properties/0/default/args/a");
}

TEST_CASE("literal - ID is a hexadecimal string of 64 bits") {
    CHECK(value_of(R"("ID")", R"("0x1f")").wide == 0x1Fu);
    CHECK(value_of(R"("ID")", R"("0xFFFFFFFFFFFFFFFF")").wide == 0xFFFFFFFFFFFFFFFFull);
    for (const std::string_view bad :
         {R"("1f")", R"("0x")", R"("0x1g")", R"("0x-1")", R"("0x10000000000000000")", "31"}) {
        CAPTURE(bad);
        CHECK(problem_of(R"("ID")", bad).code == "UI_SCHEMA");
    }
}

TEST_CASE("literal - DATETIME is an instant in UTC milliseconds") {
    CHECK(program_milliseconds(value_of(R"("DATETIME")", R"("1970-01-01T00:00:00Z")")) == 0);
    CHECK(parse_datetime("2026-12-08T09:30:00Z") == std::optional<i64>(1'796'722'200'000));
    // The same instant written in another zone, and a fraction of one to three digits.
    CHECK(parse_datetime("2026-12-08T20:30:00+11:00") == parse_datetime("2026-12-08T09:30:00Z"));
    CHECK(parse_datetime("2026-12-08T04:00:00-05:30") == parse_datetime("2026-12-08T09:30:00Z"));
    CHECK(parse_datetime("1970-01-01T00:00:00.250Z") == std::optional<i64>(250));
    CHECK(parse_datetime("1970-01-01T00:00:00.5Z") == std::optional<i64>(500));
    CHECK(parse_datetime("1970-01-01T00:00:00.05Z") == std::optional<i64>(50));
    CHECK(parse_datetime("1969-12-31T23:59:59.999Z") == std::optional<i64>(-1));
    // Leap years: every fourth, not every hundredth, but every four hundredth.
    CHECK(parse_datetime("2000-02-29T00:00:00Z") == std::optional<i64>(951'782'400'000));
    CHECK(parse_datetime("2024-02-29T00:00:00Z").has_value());
    CHECK_FALSE(parse_datetime("1900-02-29T00:00:00Z").has_value());
    CHECK_FALSE(parse_datetime("2026-02-29T00:00:00Z").has_value());
    // The first and the last instant, and an offset that leaves the years 0001 to 9999.
    CHECK(parse_datetime("0001-01-01T00:00:00Z") == std::optional<i64>(-62'135'596'800'000));
    CHECK(parse_datetime("9999-12-31T23:59:59.999Z") == std::optional<i64>(253'402'300'799'999));
    CHECK_FALSE(parse_datetime("0001-01-01T00:00:00+00:01").has_value());
    CHECK_FALSE(parse_datetime("9999-12-31T23:59:59-00:01").has_value());

    for (const std::string_view bad : {
           "2026-12-08T09:30:00",          // no zone: local wall time is ambiguous
           "2026-12-08", "", "Z", "2026-12-08 09:30:00Z", "2026-12-08t09:30:00z", "2026-12-08T09:30Z",
           "2026-13-08T09:30:00Z", "2026-00-08T09:30:00Z", "2026-04-31T09:30:00Z", "2026-12-00T09:30:00Z",
           "2026-12-08T24:00:00Z", "2026-12-08T09:60:00Z", "2026-12-08T09:30:60Z", "0000-12-08T09:30:00Z",
           "2026-12-08T09:30:00.Z", "2026-12-08T09:30:00.1234Z", "2026-12-08T09:30:00+1100",
           "2026-12-08T09:30:00+11", "2026-12-08T09:30:00+24:00", "2026-12-08T09:30:00+11:60",
           "2026-12-08T09:30:00Z ", "+026-12-08T09:30:00Z", "2026/12/08T09:30:00Z"
         }) {
        CAPTURE(bad);
        CHECK_FALSE(parse_datetime(bad).has_value());
    }
    const ui_diagnostic local = problem_of(R"("DATETIME")", R"("2026-12-08T09:30:00")");
    CHECK(local.code == "UI_DATETIME_FORMAT");
    CHECK(local.pointer == "/contract/properties/0/default");
    CHECK(problem_of(R"("DATETIME")", "0").code == "UI_DATETIME_FORMAT");
}

TEST_CASE("literal - DURATION is a signed whole number of milliseconds") {
    CHECK(program_milliseconds(value_of(R"("DURATION")", "1500")) == 1500);
    CHECK(program_milliseconds(value_of(R"("DURATION")", "-1500")) == -1500);
    CHECK(program_milliseconds(value_of(R"("DURATION")", "922337203685477")) == LITERAL_MAX_DURATION);
    CHECK(program_milliseconds(value_of(R"("DURATION")", "-922337203685477")) == -LITERAL_MAX_DURATION);
    for (const std::string_view bad : {"1.5", "1500.0", R"("1500")", "922337203685478", "-922337203685478",
                                       "18446744073709551615", "null"}) {
        CAPTURE(bad);
        const ui_diagnostic problem = problem_of(R"("DURATION")", bad);
        CHECK(problem.code == "UI_SCHEMA");
        CHECK(problem.message == "a value of kind DURATION is a whole number of milliseconds");
    }
}

TEST_CASE("literal - ANCHOR has no default but null") {
    const program_contract contract = kinds_contract("", R"({"id": 1, "name": "Target", "kind": "ANCHOR"})");
    REQUIRE(contract.properties.size() == 1);
    CHECK(contract.properties[0].defaultValue.kind == program_kind::ANCHOR);
    CHECK(value_of(R"("ANCHOR")", "null").kind == program_kind::ANCHOR);
    CHECK(problem_of(R"("ANCHOR")", "[0, 0, 0]").code == "UI_SCHEMA");
    CHECK(kinds_problem("", R"({"id": 1, "name": "Score", "kind": "INT"})").pointer ==
          "/contract/properties/0/default");
}

TEST_CASE("literal - RECORD gives its fields by name and takes the defaults of the others") {
    const program_value value = value_of(
      R"("RECORD", "record": "Item")",
      R"({"Label": {"key": "item.sword"}, "Key": "sword", "Added": "1970-01-01T00:00:01Z"})"
    );
    CHECK(value.kind == program_kind::RECORD);
    REQUIRE(value.items.size() == 6);
    CHECK(value.items[0].text == "sword");
    CHECK(value.items[1].integer == 1);
    CHECK(value.items[2].text == "assets://ui/bar.png");
    CHECK(value.items[3].integer == 1);
    CHECK(value.items[4].text == "item.sword");
    CHECK(program_milliseconds(value.items[5]) == 1000);

    CHECK(problem_of(R"("RECORD", "record": "Item")", "[]").code == "UI_SCHEMA");
    CHECK(problem_of(R"("RECORD", "record": "Item")", R"({"Kay": "a"})").pointer ==
          "/contract/properties/0/default/Kay");
    CHECK(problem_of(R"("RECORD", "record": "Item")", R"({"Count": 1.5})").pointer ==
          "/contract/properties/0/default/Count");
    CHECK(problem_of(R"("RECORD", "record": "Item")", R"({"Count": 1, "Count": 2})").code == "UI_SCHEMA");
    CHECK(problem_of(R"("RECORD", "record": "Difficulty")", "{}").pointer == "/contract/properties/0/record");
}

TEST_CASE("literal - LIST holds rows of a record with a key, each key once") {
    const program_value rows = value_of(R"("LIST", "row": "Item")", R"([{"Key": "a"}, {"Key": "b", "Count": 5}])");
    CHECK(rows.kind == program_kind::LIST);
    REQUIRE(rows.items.size() == 2);
    CHECK(rows.items[0].kind == program_kind::RECORD);
    CHECK(rows.items[1].items[0].text == "b");
    CHECK(rows.items[1].items[1].integer == 5);

    const program_contract contract = kinds_contract(
      LITERAL_TEST_TYPES,
      value_property(R"("LIST", "row": "Item")", "[]")
    );
    CHECK(contract.properties[0].maxRows == PROGRAM_LIST_CAPACITY);
    const program_contract sized = kinds_contract(
      LITERAL_TEST_TYPES,
      value_property(R"("LIST", "row": "Item", "maxRows": 2)", "[]")
    );
    CHECK(sized.properties[0].maxRows == 2);

    CHECK(problem_of(R"("LIST", "row": "Item")", "{}").code == "UI_SCHEMA");
    CHECK(problem_of(R"("LIST", "row": "Item")", R"([{"Count": 1}])").message == "a row needs its key 'Key'");
    const ui_diagnostic twice = problem_of(R"("LIST", "row": "Item")", R"([{"Key": "a"}, {"Key": "b"}, {"Key": "a"}])");
    CHECK(twice.pointer == "/contract/properties/0/default/2");
    CHECK(twice.message == "two rows have the key 'a'");
    // maxRows is where the store starts, not a limit.
    CHECK(value_of(R"("LIST", "row": "Item", "maxRows": 1)", R"([{"Key": "a"}, {"Key": "b"}])").items.size() == 2);
    CHECK(problem_of(R"("LIST", "row": "Item", "maxRows": 65537)", "[]").pointer == "/contract/properties/0/maxRows");
    CHECK(problem_of(R"("INT", "maxRows": 4)", "1").pointer == "/contract/properties/0/maxRows");
    // A record without a key makes no rows.
    const ui_diagnostic keyless = problem_of(R"("LIST", "row": "Pair")", "[]");
    CHECK(keyless.code == "UI_SCHEMA");
    CHECK(keyless.pointer == "/contract/properties/0/row");
}

TEST_CASE("literal - a kind takes only the member that names its type") {
    CHECK(problem_of(R"("INT", "enum": "Difficulty")", "1").pointer == "/contract/properties/0/enum");
    CHECK(problem_of(R"("RECORD", "row": "Item")", "{}").code == "UI_SCHEMA");
    CHECK(problem_of(R"("DURATIONS")", "1").message == "'DURATIONS' is not a value kind");
    const program_contract contract = kinds_contract(
      "",
      R"({"id": 1, "name": "Tune", "kind": "ASSET", "assetType": "audio", "default": ""},)"
      R"({"id": 2, "name": "Any", "kind": "ASSET", "default": ""})"
    );
    CHECK(contract.properties[0].assetType == program_asset_type::AUDIO);
    CHECK(contract.properties[1].assetType == program_asset_type::ANY);
    // Nothing checks an asset's type yet, so a property that names one is refused, not ignored.
    std::vector<ui_diagnostic> diagnostics = {};
    CONJURE_CHECK_ERROR(
      parse_ui_contract(
        kinds_document("", value_property(R"("ASSET", "assetType": "audio")", R"("")")),
        "assets://ui/kinds.ui.json",
        diagnostics
      ),
      ui_error::DOCUMENT_INVALID
    );
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics[0].code == "UI_NOT_YET_SUPPORTED");
    CHECK(diagnostics[0].pointer == "/contract/properties/0/assetType");
    CHECK(diagnostics[0].file == "assets://ui/kinds.ui.json");
    CHECK(kinds_problem("", value_property(R"("ASSET", "assetType": "mesh")", R"("")")).pointer ==
          "/contract/properties/0/assetType");
}

TEST_CASE("contract types - enums and records are declared well") {
    const auto problem = [](std::string_view types) { return kinds_problem(types, ""); };
    CHECK(problem(R"("enums": [{"name": "Level", "values": []}])").pointer == "/contract/enums/0/values");
    CHECK(problem(R"("enums": [{"values": ["A"]}])").pointer == "/contract/enums/0/name");
    CHECK(problem(R"("enums": [{"name": "Level", "values": ["A", "A"]}])").code == "UI_DUPLICATE_NAME");
    CHECK(problem(R"("enums": [{"name": "Level", "values": ["A", "B C"]}])").pointer == "/contract/enums/0/values/1");
    CHECK(problem(R"("enums": [{"name": "Kinds", "values": ["A"]}])").code == "UI_MEMBER_RESERVED_NAME");
    CHECK(problem(R"("enums": [{"name": "Level", "values": ["A"]}, {"name": "Level", "values": ["A"]}])").code ==
          "UI_DUPLICATE_NAME");
    CHECK(problem(R"("records": [{"name": "Row", "fields": []}])").pointer == "/contract/records/0/fields");

    const auto field_problem = [&problem](std::string_view fields, std::string_view key = "") {
        std::string types = R"("records": [{"name": "Row", )";
        types += key;
        types += "\"fields\": [";
        types += fields;
        types += "]}]";
        return problem(types);
    };
    constexpr std::string_view NAME_FIELD = R"({"id": 1, "name": "Name", "kind": "STRING"})";
    CHECK(field_problem(R"({"name": "Name", "kind": "STRING"})").pointer == "/contract/records/0/fields/0/id");
    CHECK(field_problem(std::string(NAME_FIELD) + R"(, {"id": 1, "name": "Other", "kind": "INT"})").code ==
          "UI_DUPLICATE_ID");
    CHECK(field_problem(std::string(NAME_FIELD) + R"(, {"id": 2, "name": "Name", "kind": "INT"})").code ==
          "UI_DUPLICATE_NAME");
    CHECK(field_problem(R"({"id": 1, "name": "Row", "kind": "INT"})").code == "UI_MEMBER_RESERVED_NAME");
    CHECK(field_problem(R"({"id": 1, "name": "Where", "kind": "ANCHOR"})").message ==
          "a record's field cannot be of kind ANCHOR");
    CHECK(field_problem(R"({"id": 1, "name": "Rows", "kind": "LIST"})").code == "UI_SCHEMA");
    CHECK(field_problem(R"({"id": 1, "name": "Size", "kind": "INT", "default": "big"})").pointer ==
          "/contract/records/0/fields/0/default");
    CHECK(field_problem(NAME_FIELD, R"("key": "Nome", )").pointer == "/contract/records/0/key");
    CHECK(field_problem(R"({"id": 1, "name": "On", "kind": "BOOL"})", R"("key": "On", )").code == "UI_SCHEMA");

    // A type shares its name with no member: the generated C# nests both in the contract's type.
    CHECK(kinds_problem(
      R"("enums": [{"name": "Level", "values": ["A"]}])",
      R"({"id": 1, "name": "Level", "kind": "ENUM", "enum": "Level", "default": "A"})"
    ).code == "UI_DUPLICATE_NAME");
}

TEST_CASE("contract types - the hash of each kind of type is pinned, as the generated C# keeps it") {
    constexpr std::string_view TYPES = R"("enums": [{"name": "Kind", "values": ["A", "B"]}],
"records": [{"name": "Row", "key": "Key", "fields": [{"id": 1, "name": "Key", "kind": "INT"},
{"id": 2, "name": "Level", "kind": "ENUM", "enum": "Kind"},
{"id": 3, "name": "Icon", "kind": "ASSET", "assetType": "image"}]}])";
    // The bytes are contract.cpp's; the numbers were computed apart from it.
    CHECK(hash_of(TYPES, R"({"id": 1, "name": "Level", "kind": "ENUM", "enum": "Kind", "default": "A"})") ==
          0x4421EE94AC1F9B15ull);
    CHECK(hash_of(TYPES, R"({"id": 1, "name": "Best", "kind": "RECORD", "record": "Row", "default": {}})") ==
          0xD006E819A11FCC0Eull);
    CHECK(hash_of(TYPES, R"({"id": 1, "name": "Rows", "kind": "LIST", "row": "Row", "default": []})") ==
          0x347D5C791BA79DBEull);
    CHECK(hash_of("", R"({"id": 1, "name": "Tune", "kind": "ASSET", "assetType": "audio", "default": ""})") ==
          0xC4BA93C356C34920ull);
    CHECK(hash_of("", R"({"id": 1, "name": "Tune", "kind": "ASSET", "default": ""})") == 0xBDEF68DF7CB22DE3ull);
}

TEST_CASE("contract types - the hash covers a type's name, an enum's values and a record's fields, and no default") {
    const std::string enumMember =
      R"({"id": 1, "name": "Level", "kind": "ENUM", "enum": "Kind", "default": "A"})";
    const auto enum_hash = [&enumMember](std::string_view values) {
        const std::string types =
          std::string(R"("enums": [{"name": "Kind", "values": [)") + std::string(values) + "]}]";
        return hash_of(types, enumMember);
    };
    const u64 letters = enum_hash(R"("A", "B")");
    CHECK(enum_hash(R"("B", "A")") != letters);
    CHECK(enum_hash(R"("A", "C")") != letters);
    CHECK(enum_hash(R"("A", "X", "B")") != letters);
    CHECK(enum_hash(R"("A", "B")") == letters);
    // The generated C# names a type by its name.
    CHECK(hash_of(
      R"("enums": [{"name": "Sort", "values": ["A", "B"]}])",
      R"({"id": 1, "name": "Level", "kind": "ENUM", "enum": "Sort", "default": "A"})"
    ) != letters);
    const auto record_hash = [](std::string_view name, std::string_view icon) {
        return hash_of(
          std::format(
            R"("records": [{{"name": "{}", "fields": [{{"id": 1, "name": "Icon", "kind": "ASSET"{}}}]}}])",
            name,
            icon
          ),
          std::format(R"({{"id": 1, "name": "Best", "kind": "RECORD", "record": "{}", "default": {{}}}})", name)
        );
    };
    const u64 plain = record_hash("Row", "");
    CHECK(record_hash("Slot", "") != plain);
    CHECK(record_hash("Row", R"(, "assetType": "image")") != plain);
    CHECK(record_hash("Row", R"(, "assetType": "image")") != record_hash("Row", R"(, "assetType": "audio")"));

    const std::string listMember = R"({"id": 1, "name": "Rows", "kind": "LIST", "row": "Row", "default": []})";
    const auto list_hash = [&listMember](std::string_view fields, std::string_view values = R"("A", "B")") {
        const std::string types = std::string(R"("enums": [{"name": "Kind", "values": [)") + std::string(values) +
          R"(]}], "records": [{"name": "Row", "key": "Key", "fields": [)" + std::string(fields) + "]}]";
        return hash_of(types, listMember);
    };
    constexpr std::string_view KEY_FIELD = R"({"id": 1, "name": "Key", "kind": "INT"})";
    const std::string both = std::string(KEY_FIELD) + R"(, {"id": 2, "name": "Count", "kind": "INT"})";
    const u64 row = list_hash(both);
    CHECK(list_hash(KEY_FIELD) != row);
    CHECK(list_hash(std::string(KEY_FIELD) + R"(, {"id": 2, "name": "Total", "kind": "INT"})") != row);
    CHECK(list_hash(std::string(KEY_FIELD) + R"(, {"id": 3, "name": "Count", "kind": "INT"})") != row);
    CHECK(list_hash(std::string(KEY_FIELD) + R"(, {"id": 2, "name": "Count", "kind": "FLOAT"})") != row);
    CHECK(list_hash(std::string(R"({"id": 2, "name": "Count", "kind": "INT"}, )") + std::string(KEY_FIELD)) != row);
    CHECK(list_hash(std::string(KEY_FIELD) + R"(, {"id": 2, "name": "Count", "kind": "INT", "default": 7})") == row);
    // An ENUM field's values reach the hash through the record.
    const std::string level =
      std::string(KEY_FIELD) + R"(, {"id": 2, "name": "Level", "kind": "ENUM", "enum": "Kind"})";
    CHECK(list_hash(level, R"("A", "B")") != list_hash(level, R"("B", "A")"));
    // A type no member names is no part of the contract.
    CHECK(list_hash(both, R"("B", "A")") == row);
}

TEST_CASE("contract types - assets in records, rows and field defaults are resolved") {
    std::vector<ui_diagnostic> diagnostics = {};
    core::result<parsed_document> parsed = parse_kinds(
      LITERAL_TEST_TYPES,
      value_property(R"("LIST", "row": "Item")", R"([{"Key": "a", "Icon": "assets://ui/portrait.png"}, {"Key": "b"}])"),
      diagnostics
    );
    REQUIRE(parsed.has_value());
    const asset_resolver resolver = [](std::string_view path) -> std::optional<core::uuid> {
        return path == "assets://ui/portrait.png" ? PORTRAIT_ID : BAR_ID;
    };
    const core::result<ui_program> resolved = resolve_document(std::move(parsed).value(), resolver, "", diagnostics);
    REQUIRE(resolved.has_value());
    const program_contract &contract = resolved.value().contract;
    CHECK(contract.records[0].fields[2].defaultValue.asset == BAR_ID);
    const program_value &rows = contract.properties[0].defaultValue;
    CHECK(rows.items[0].items[2].asset == PORTRAIT_ID);
    CHECK(rows.items[1].items[2].asset == BAR_ID);
    CHECK(resolved.value().dependencies == std::vector<core::uuid>{BAR_ID, PORTRAIT_ID});
}

namespace {

    // A program with a member of every kind the reader adds to the six stored ones.
    [[nodiscard]] ui_program every_kind_program() {
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<parsed_document> parsed = parse_kinds(
          LITERAL_TEST_TYPES,
          R"({"id": 1, "name": "Level", "kind": "ENUM", "enum": "Difficulty", "default": "HARD"},)"
          R"({"id": 2, "name": "Title", "kind": "LOCALISED_TEXT", "default": {"key": "t", "args": {"count": 3}}},)"
          R"({"id": 3, "name": "Stack", "kind": "ID", "default": "0x1f"},)"
          R"({"id": 4, "name": "Saved", "kind": "DATETIME", "default": "1969-12-31T23:59:59Z"},)"
          R"({"id": 5, "name": "Target", "kind": "ANCHOR"},)"
          R"({"id": 6, "name": "Best", "kind": "RECORD", "record": "Item", "default": {"Key": "x"}},)"
          R"({"id": 7, "name": "Items", "kind": "LIST", "row": "Item", "maxRows": 8, "default": [{"Key": "a"}]},)"
          R"({"id": 8, "name": "Left", "kind": "DURATION", "default": -1500})",
          diagnostics
        );
        REQUIRE_MESSAGE(parsed.has_value(), (diagnostics.empty() ? "" : diagnostics[0].message));
        return std::move(parsed).value().program;
    }
}

TEST_CASE("contract types - every kind survives encoding unchanged") {
    const ui_program program = every_kind_program();
    REQUIRE(program.contract.properties.size() == 8);
    const std::vector<std::byte> bytes = encode_program(program);
    const core::result<ui_program> decoded = decode_program(bytes);
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == program);
    CHECK(encode_program(decoded.value()) == bytes);
    for (usize size = 0; size < bytes.size(); size += 11) {
        CAPTURE(size);
        CONJURE_CHECK_ERROR(decode_program(std::span<const std::byte>(bytes).first(size)), ui_error::DOCUMENT_INVALID);
    }
}

TEST_CASE("contract types - a cooked value that breaks its type fails to decode") {
    const ui_program program = every_kind_program();
    const auto refused = [&program](auto damage) {
        ui_program broken = program;
        damage(broken.contract);
        CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    };
    refused([](program_contract &contract) { contract.properties[0].type = 5; });
    refused([](program_contract &contract) { contract.properties[0].defaultValue.integer = 2; });
    refused([](program_contract &contract) { contract.properties[0].defaultValue.integer = -1; });
    refused([](program_contract &contract) { contract.properties[1].defaultValue.names.clear(); });
    refused([](program_contract &contract) { contract.properties[5].defaultValue.items.pop_back(); });
    refused([](program_contract &contract) { contract.properties[5].type = PROGRAM_NONE; });
    refused([](program_contract &contract) { contract.properties[6].type = 1; });
    refused([](program_contract &contract) { contract.records[0].key = 9; });
    // The rows of a list have a key, one that tells them apart.
    refused([](program_contract &contract) { contract.records[0].key = PROGRAM_NONE; });
    refused([](program_contract &contract) { contract.records[0].key = 3; });
    for (const u32 rows : {0u, PROGRAM_LIST_MAX_ROWS + 1}) {
        refused([rows](program_contract &contract) { contract.properties[6].maxRows = rows; });
    }
    // A field holds no record, even with a value that is one: the record here is the one no member uses.
    refused([](program_contract &contract) {
        program_field &field = contract.records[1].fields[0];
        field.type = 1;
        field.kind = program_kind::RECORD;
        field.defaultValue = zero_literal(contract, program_kind::RECORD, 1);
    });
    // An enum no member uses has values too.
    refused([](program_contract &contract) { contract.enums.push_back(program_enum{.name = "Empty"}); });
    refused([](program_contract &contract) {
        program_value &text = contract.properties[1].defaultValue;
        text.items[0].kind = program_kind::BOOL;
    });
    for (const std::string_view name : {"", "1st", "a b"}) {
        CAPTURE(name);
        refused([name](program_contract &contract) { contract.properties[1].defaultValue.names[0] = name; });
    }
    refused([](program_contract &contract) {
        program_value &text = contract.properties[1].defaultValue;
        text.names.push_back(text.names[0]);
        text.items.push_back(text.items[0]);
    });
    refused([](program_contract &contract) {
        contract.properties[1].defaultValue.text = std::string(PROGRAM_TEXT_KEY_MAX_BYTES + 1, 'k');
    });
    for (const i64 instant : {LITERAL_FIRST_DATETIME - 1, LITERAL_LAST_DATETIME + 1}) {
        refused([instant](program_contract &contract) {
            contract.properties[3].defaultValue.wide = static_cast<u64>(instant);
        });
    }
    for (const i64 length : {-LITERAL_MAX_DURATION - 1, LITERAL_MAX_DURATION + 1}) {
        refused([length](program_contract &contract) {
            contract.properties[7].defaultValue.wide = static_cast<u64>(length);
        });
    }
    refused([](program_contract &contract) { contract.properties[2].assetType = static_cast<program_asset_type>(5); });
    // The version before this one.
    std::vector<std::byte> old = encode_program(program);
    old[4] = std::byte{1};
    const core::result<ui_program> outdated = decode_program(old);
    REQUIRE_FALSE(outdated.has_value());
    CHECK(outdated.get_error().message().find("version 1") != std::string::npos);
    // Values nested deeper than any type goes, in the one value whose items nothing else looks at.
    refused([](program_contract &contract) {
        program_value nested = {};
        for (u32 level = 0; level < 8; ++level) {
            program_value outer = {};
            outer.kind = program_kind::LIST;
            outer.items.push_back(std::move(nested));
            nested = std::move(outer);
        }
        contract.properties[4].defaultValue.items.push_back(std::move(nested));
    });
}

TEST_CASE("contract types - a binding from each kind is held to what its node takes") {
    const auto bound = [](std::string_view kind, std::string_view convert) {
        std::string text = kinds_document(
          LITERAL_TEST_TYPES,
          std::string(R"({"id": 1, "name": "Value", "kind": )") + std::string(kind) + "}"
        );
        const std::string_view root = R"({"id": 1, "type": "panel"}})";
        text.replace(text.find(root), root.size(), R"({"id": 1, "type": "label"}, "bindings": [
{"node": 1, "prop": "text", "source": "Value")" + std::string(convert) + "}]}");
        return text;
    };
    // The problem, or the form set aside for a later version; "" for neither.
    const auto code = [&bound](std::string_view kind, std::string_view convert) {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<parsed_document> parsed = parse_document(bound(kind, convert), "", diagnostics);
        if (parsed.has_value()) {
            for (const ui_diagnostic &form : parsed.value().later) {
                if (form.pointer.starts_with("/bindings")) {
                    diagnostics.push_back(form);
                }
            }
        }
        REQUIRE(diagnostics.size() <= 1);
        return diagnostics.empty() ? std::string() : diagnostics[0].code + " " + diagnostics[0].pointer;
    };
    const std::string select = "/bindings/0/convert/0/select";
    constexpr std::string_view LEVEL = R"("ENUM", "enum": "Difficulty", "default": "EASY")";
    constexpr std::string_view NAMES = R"(, "convert": [{"select": {"HARD": "h", "EASY": "e"}}])";
    for (const std::string_view kind : {
           LEVEL, std::string_view(R"("ID", "default": "0x1")"),
           std::string_view(R"("DATETIME", "default": "1970-01-01T00:00:00Z")"), std::string_view(R"("ANCHOR")"),
           std::string_view(R"("RECORD", "record": "Item", "default": {})"),
           std::string_view(R"("LIST", "row": "Item", "default": [])"), std::string_view(R"("DURATION", "default": 1)")
         }) {
        CAPTURE(kind);
        CHECK(code(kind, "") == "UI_KIND_MISMATCH /bindings/0");
        CHECK(code(kind, R"(, "convert": [{"fmt": "{0}"}])") == "UI_KIND_MISMATCH /bindings/0/convert/0/fmt");
        CHECK(code(kind, NAMES) == (kind == LEVEL ? std::string() : "UI_KIND_MISMATCH " + select));
    }
    // The words of a LOCALISED_TEXT come from string tables, which this version does not have.
    constexpr std::string_view TITLE = R"("LOCALISED_TEXT", "default": {"key": "a"})";
    CHECK(code(TITLE, "") == "UI_NOT_YET_SUPPORTED /bindings/0/source");
    CHECK(code(TITLE, R"(, "convert": [{"fmt": "{0}"}])") == "UI_KIND_MISMATCH /bindings/0/convert/0/fmt");

    // A select over an enum has a value of the target's kind for each of the enum's, and no other.
    CHECK(code(LEVEL, R"(, "convert": [{"select": {"EASY": "e"}}])") == "UI_SCHEMA " + select + "/HARD");
    CHECK(code(LEVEL, R"(, "convert": [{"select": {"EASY": "e", "HARD": "h", "MAD": "m"}}])") ==
          "UI_SCHEMA " + select + "/MAD");
    CHECK(code(LEVEL, R"(, "convert": [{"select": {"EASY": "e", "HARD": 1}}])").ends_with(select + "/HARD"));

    std::vector<ui_diagnostic> diagnostics = {};
    const core::result<parsed_document> parsed = parse_document(bound(LEVEL, NAMES), "", diagnostics);
    REQUIRE(parsed.has_value());
    const ui_program &program = parsed.value().program;
    REQUIRE(program.bindings.size() == 1);
    const std::vector<program_value> &cases = program.bindings[0].converters[0].cases;
    REQUIRE(cases.size() == 2);
    CHECK(cases[0].text == "e");        // in the order the enum declares them
    CHECK(cases[1].text == "h");
    const core::result<ui_program> decoded = decode_program(encode_program(program));
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == program);
    const auto refused = [&program](auto damage) {
        ui_program broken = program;
        damage(broken.bindings[0].converters[0]);
        CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    };
    refused([](program_converter &converter) { converter.cases.pop_back(); });
    refused([](program_converter &converter) { converter.cases[1].kind = program_kind::INT; });

    // The names are the enum's: one called "notes" is no comment.
    std::string tabs = kinds_document(
      R"("enums": [{"name": "Tab", "values": ["map", "notes"]}])",
      R"({"id": 1, "name": "Current", "kind": "ENUM", "enum": "Tab", "default": "map"})"
    );
    tabs.insert(tabs.rfind('}'), R"(, "bindings": [{"node": 1, "prop": "visible", "source": "Current",
"convert": [{"select": {"map": true, "notes": false}}]}])");
    const core::result<parsed_document> shown = parse_document(tabs, "", diagnostics);
    REQUIRE_MESSAGE(shown.has_value(), (diagnostics.empty() ? "" : diagnostics[0].message));
    CHECK(shown.value().program.bindings[0].converters[0].cases[1].integer == 0);
}

TEST_CASE("contract types - a type's hash tells two enums, two records and two asset types apart") {
    const program_contract contract = kinds_contract(
      R"("enums": [{"name": "Level", "values": ["LOW", "HIGH"]}, {"name": "Speed", "values": ["LOW", "HIGH"]}],
"records": [{"name": "Item", "key": "Key", "fields": [{"id": 1, "name": "Key", "kind": "INT"},
{"id": 2, "name": "Level", "kind": "ENUM", "enum": "Level"}]},
{"name": "Place", "key": "Key", "fields": [{"id": 1, "name": "Key", "kind": "INT"},
{"id": 2, "name": "Level", "kind": "ENUM", "enum": "Speed"}]}])",
      R"({"id": 1, "name": "A", "kind": "ENUM", "enum": "Level", "default": "LOW"},
{"id": 2, "name": "B", "kind": "ENUM", "enum": "Speed", "default": "LOW"},
{"id": 3, "name": "C", "kind": "RECORD", "record": "Item", "default": {}},
{"id": 4, "name": "D", "kind": "LIST", "row": "Item", "default": []},
{"id": 5, "name": "E", "kind": "LIST", "row": "Place", "default": []},
{"id": 6, "name": "F", "kind": "ASSET", "assetType": "audio", "default": ""},
{"id": 7, "name": "G", "kind": "INT", "default": 0})"
    );
    const auto hash = [&contract](usize index) { return property_type_hash(contract, contract.properties[index]); };
    CHECK(hash(0) != hash(1));
    CHECK(hash(2) == hash(3));      // a LIST's is its rows'
    CHECK(hash(3) != hash(4));
    CHECK(hash(5) == static_cast<u64>(program_asset_type::AUDIO));
    CHECK(hash(6) == 0);
    // The bytes are contract.cpp's and never change: the generated C# has the same number. Computed apart from it.
    CHECK(hash(0) == 0xB83CB2A68A47579Full);
    CHECK(hash(2) == 0x0FF5BA2DABFBEB9Full);
}

TEST_CASE("contract types - the counts of types, values and fields have limits, in the reader and the decoder") {
    const auto repeated = [](usize count, auto item) {
        std::string text = {};
        for (usize index = 0; index < count; ++index) {
            text += (index == 0 ? "" : ", ") + item(std::to_string(index));
        }
        return text;
    };
    const auto enums = [&repeated](usize count) {
        return R"("enums": [)" + repeated(count, [](const std::string &index) {
            return R"({"name": "E)" + index + R"(", "values": ["A"]})";
        }) + "]";
    };
    const auto records = [&repeated](usize count) {
        return R"("records": [)" + repeated(count, [](const std::string &index) {
            return R"({"name": "R)" + index + R"(", "fields": [{"id": 1, "name": "A", "kind": "INT"}]})";
        }) + "]";
    };
    const auto values = [&repeated](usize count) {
        return R"("enums": [{"name": "Kind", "values": [)" + repeated(count, [](const std::string &index) {
            return "\"V" + index + "\"";
        }) + "]}]";
    };
    const auto fields = [&repeated](usize count) {
        return R"("records": [{"name": "Row", "fields": [)" + repeated(count, [](const std::string &index) {
            return R"({"id": )" + std::to_string(std::stoul(index) + 1) + R"(, "name": "F)" + index +
              R"(", "kind": "INT"})";
        }) + "]}]";
    };
    CHECK(kinds_contract(enums(PROGRAM_MAX_ENUMS), "").enums.size() == PROGRAM_MAX_ENUMS);
    CHECK(kinds_contract(records(PROGRAM_MAX_RECORDS), "").records.size() == PROGRAM_MAX_RECORDS);
    CHECK(kinds_contract(values(PROGRAM_MAX_ENUM_VALUES), "").enums[0].values.size() == PROGRAM_MAX_ENUM_VALUES);
    CHECK(kinds_contract(fields(PROGRAM_MAX_RECORD_FIELDS), "").records[0].fields.size() == PROGRAM_MAX_RECORD_FIELDS);
    // One more, and a member that names a type is not reported for it too.
    const std::string member = R"({"id": 1, "name": "Value", "kind": "ENUM", "enum": "E3", "default": "A"})";
    CHECK(kinds_problem(enums(PROGRAM_MAX_ENUMS + 1), member).pointer == "/contract/enums");
    CHECK(kinds_problem(records(PROGRAM_MAX_RECORDS + 1), "").pointer == "/contract/records");
    CHECK(kinds_problem(values(PROGRAM_MAX_ENUM_VALUES + 1), "").pointer == "/contract/enums/0/values");
    CHECK(kinds_problem(fields(PROGRAM_MAX_RECORD_FIELDS + 1), "").pointer == "/contract/records/0/fields");

    std::vector<ui_diagnostic> diagnostics = {};
    core::result<parsed_document> parsed = parse_kinds(values(1) + ", " + records(1), "", diagnostics);
    REQUIRE(parsed.has_value());
    const ui_program program = std::move(parsed).value().program;
    CONJURE_CHECK_OK(decode_program(encode_program(program)));
    const auto refused = [&program](auto damage) {
        ui_program broken = program;
        damage(broken.contract);
        CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    };
    refused([](program_contract &contract) {
        contract.enums.resize(PROGRAM_MAX_ENUMS + 1, program_enum(contract.enums[0]));
    });
    refused([](program_contract &contract) {
        contract.records.resize(PROGRAM_MAX_RECORDS + 1, program_record(contract.records[0]));
    });
    refused([](program_contract &contract) { contract.enums[0].values.resize(PROGRAM_MAX_ENUM_VALUES + 1, "V"); });
    refused([](program_contract &contract) {
        std::vector<program_field> &list = contract.records[0].fields;
        list.resize(PROGRAM_MAX_RECORD_FIELDS + 1, program_field(list[0]));
    });
}

TEST_CASE("contract types - a member of a refused enum or record is not reported for it too") {
    const auto member = [](std::string_view type) {
        return R"({"id": 1, "name": "Value", "kind": )" + std::string(type) + "}";
    };
    CHECK(kinds_problem(
      R"("enums": [{"name": "Level", "values": ["A", "A"]}])",
      member(R"("ENUM", "enum": "Level", "default": "A")")
    ).code == "UI_DUPLICATE_NAME");
    CHECK(kinds_problem(
      R"("records": [{"name": "Row", "key": "Nome", "fields": [{"id": 1, "name": "Key", "kind": "INT"}]}])",
      member(R"("LIST", "row": "Row", "default": [])")
    ).pointer == "/contract/records/0/key");
    // An enum that a record's field names takes the record with it.
    CHECK(kinds_problem(
      R"("enums": [{"name": "Level", "values": []}], "records": [{"name": "Row", "fields": [
{"id": 1, "name": "Key", "kind": "ENUM", "enum": "Level"}]}])",
      member(R"("RECORD", "record": "Row", "default": {})")
    ).pointer == "/contract/enums/0/values");
    // A name nothing declares is still the member's problem.
    CHECK(kinds_problem("", member(R"("ENUM", "enum": "Level", "default": "A")")).pointer ==
          "/contract/properties/0/enum");
}

TEST_CASE("contract types - what the field defaults of all rows take is bounded for the whole document") {
    const std::string text(60'000, 'x');
    const std::string types = R"("records": [{"name": "Row", "key": "Key", "fields": [
{"id": 1, "name": "Key", "kind": "INT"}, {"id": 2, "name": "Text", "kind": "STRING", "default": ")" + text + "\"}]}]";
    const auto rows = [](u32 id, usize count) {
        std::string member = std::format(
          R"({{"id": {0}, "name": "Rows{0}", "kind": "LIST", "row": "Row", "default": [)",
          id
        );
        for (usize index = 0; index < count; ++index) {
            member += std::format("{}{{\"Key\": {}}}", index == 0 ? "" : ",", index);
        }
        return member + "]}";
    };
    // Each row takes about 60 KB, so 16 MiB hold about 279 of them, in one list or in several.
    const program_contract contract = kinds_contract(types, rows(1, 200));
    REQUIRE(contract.properties[0].defaultValue.items.size() == 200);
    CHECK(contract.properties[0].defaultValue.items[199].items[1].text == text);
    const ui_diagnostic one = kinds_problem(types, rows(1, 300));
    CHECK(one.code == "UI_SCHEMA");
    CHECK(one.pointer == "/contract/properties/0/default");
    CHECK(kinds_problem(types, rows(1, 200) + ", " + rows(2, 200)).pointer == "/contract/properties/1/default");
    // A RECORD member fills its defaults in as a row does.
    std::string members = rows(1, 279);
    for (u32 id = 2; id < 6; ++id) {
        members += std::format(
          R"(, {{"id": {0}, "name": "Row{0}", "kind": "RECORD", "record": "Row", "default": {{}}}})",
          id
        );
    }
    std::vector<ui_diagnostic> diagnostics = {};
    CHECK_FALSE(parse_kinds(types, members, diagnostics).has_value());
    REQUIRE_FALSE(diagnostics.empty());
    CHECK(diagnostics[0].message.find("above 16 MiB") != std::string::npos);
}

TEST_CASE("contract types - what the reader takes imports, or is refused as not yet supported") {
    // The stored corpus: forms the reader used to refuse. These it reads and the runtime does not run yet.
    // Each with how many diagnostics say so, one for a form.
    const std::vector<std::pair<std::string, usize>> later = {
      {"binding_dates.ui.json", 2}, {"columns_list.ui.json", 2}, {"columns_source.ui.json", 1},
      {"layout_aspect.ui.json", 1}, {"node_button.ui.json", 4}, {"node_drag_and_drop.ui.json", 2},
      {"node_drag_move.ui.json", 1}, {"node_drag_value.ui.json", 1}, {"node_hover.ui.json", 1},
      {"node_label_marquee.ui.json", 4}, {"node_popup.ui.json", 1}, {"node_raise.ui.json", 1},
      {"node_show_for_input.ui.json", 1}, {"node_toggle_group.ui.json", 1}, {"node_type_scale_box.ui.json", 1},
      {"node_type_switcher.ui.json", 1}, {"node_type_text_input.ui.json", 1},
      {"node_type_text_input_numeric.ui.json", 1}, {"node_use.ui.json", 1}, {"node_world_anchor.ui.json", 1},
      {"popup_layout.ui.json", 2}, {"repeat_row_bindings.ui.json", 4},
      {"repeat_tree.ui.json", 1}, {"repeat_virtual.ui.json", 1}, {"root_behaviour.ui.json", 2},
      {"root_members.ui.json", 2}, {"root_profiles.ui.json", 2}, {"root_reactions.ui.json", 3},
      {"root_world.ui.json", 1}, {"route_action.ui.json", 1}, {"route_list.ui.json", 4},
      {"route_managers.ui.json", 3}, {"route_prompt.ui.json", 3}, {"route_set.ui.json", 2},
      {"route_spawn.ui.json", 5}, {"scroll_view_fling.ui.json", 1}, {"scroll_view_paging.ui.json", 1},
      {"use_literals.ui.json", 1},
    };
    ui_import_fixture fixture;
    usize files = 0;
    for (const std::filesystem::directory_entry &entry :
         std::filesystem::directory_iterator(std::string(CONJURE_UI_TEST_DATA_DIR) + "/stored")) {
        const std::string name = entry.path().filename().string();
        CAPTURE(name);
        const std::string text = read_fixture("stored/" + name);
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<parsed_document> parsed = parse_document(text, "", diagnostics);
        CHECK(diagnostics.empty());
        REQUIRE(parsed.has_value());
        const core::result<ui_program> decoded = decode_program(encode_program(parsed.value().program));
        CONJURE_REQUIRE_OK(decoded);
        CHECK(decoded.value() == parsed.value().program);
        ++files;
        const auto refusals = std::find_if(later.begin(), later.end(), [&name](const auto &refusal) {
            return refusal.first == name;
        });
        if (refusals == later.end()) {
            CONJURE_CHECK_OK(parse_ui_contract(text, "", diagnostics));
            fixture.write("ui/stored.ui.json", text);
            CONJURE_CHECK_OK(fixture.import("ui/stored.ui.json"));
            continue;
        }

        const core::result<contract> read = parse_ui_contract(text, "assets://ui/stored.ui.json", diagnostics);
        CONJURE_CHECK_ERROR(read, ui_error::DOCUMENT_INVALID);
        CHECK(diagnostics.size() == refusals->second);
        for (const ui_diagnostic &diagnostic : diagnostics) {
            CHECK(diagnostic.code == "UI_NOT_YET_SUPPORTED");
            CHECK(diagnostic.file == "assets://ui/stored.ui.json");
            CHECK(diagnostic.message.find("not supported in this version of the engine") != std::string::npos);
            CHECK(diagnostic.line > 0);
        }

        fixture.write("ui/stored.ui.json", text);
        const core::result<assets::import_output> imported = fixture.import("ui/stored.ui.json");
        CONJURE_CHECK_ERROR(imported, ui_error::DOCUMENT_INVALID);
        CHECK(imported.get_error().message().find("UI_NOT_YET_SUPPORTED") != std::string::npos);
    }
    CHECK(files >= 52);

    // A malformed member is named for what is wrong with it.
    std::vector<ui_diagnostic> diagnostics = {};
    const std::string malformed = kinds_document("", R"({"id": 1, "name": "Stack", "kind": "ID", "default": 1})");
    CONJURE_CHECK_ERROR(parse_ui_contract(malformed, "", diagnostics), ui_error::DOCUMENT_INVALID);
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics[0].code == "UI_SCHEMA");
}

TEST_CASE("contract types - a loaded document gives the store every kind's default and type") {
    const core::result<ui_document> loaded = ui_document::from_payload(HUD_ID, encode_program(every_kind_program()));
    CONJURE_REQUIRE_OK(loaded);
    const ui_document copy = loaded.value();        // the defaults' bytes are shared
    const std::span<const member_layout> members = copy.members();
    REQUIRE(members.size() == 8);
    CHECK(members[0].defaultValue.as_enum() == 1);
    CHECK(members[0].enumValues == 2);
    CHECK(members[2].defaultValue.as_id() == 0x1F);
    CHECK(members[3].defaultValue.as_datetime() == -1000);
    CHECK(members[4].defaultValue.as_anchor().entity == 0);
    CHECK(members[7].defaultValue.as_duration() == -1500);

    std::string title = {};
    append_field(title, value_view::of_string("t"));
    append_field(title, value_view::of_string("count"));
    append_field(title, value_view::of_int(3));
    CHECK(values_equal(members[1].defaultValue, value_view::of_bytes(value_kind::LOCALISED_TEXT, title)));

    const auto item = [](std::string_view key) {
        std::string row = {};
        append_field(row, value_view::of_string(key));
        append_field(row, value_view::of_int(1));
        append_field(row, value_view::of_asset({}));
        append_field(row, value_view::of_enum(1));
        append_field(row, value_view::zero_of(value_kind::LOCALISED_TEXT));
        append_field(row, value_view::of_datetime(0));
        return row;
    };
    CHECK(values_equal(members[5].defaultValue, value_view::of_bytes(value_kind::RECORD, item("x"))));
    const list_view rows(members[6].defaultValue.bytes());
    REQUIRE(rows.size() == 1);
    CHECK(rows.row(0) == item("a"));
    REQUIRE(members[6].record != nullptr);
    CHECK(members[6].record == members[5].record);
    CHECK(members[6].record->fields.size() == 6);
    CHECK(members[6].record->fields[3].enumValues == 2);
    CHECK(members[6].capacity >= 8 * item("a").size());

    // The store holds them to those types.
    for (const member_layout &member : members) {
        CONJURE_CHECK_OK(check_value(member.defaultValue, member.enumValues, member.record.get()));
    }
}
