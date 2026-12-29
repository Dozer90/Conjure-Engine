#include "literal.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <system_error>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        constexpr i64 LITERAL_DAY_MILLISECONDS = 86'400'000;
        constexpr std::array<std::string_view, 2> LITERAL_TEXT_MEMBERS = {"key", "args"};
        constexpr std::array<std::string_view, 2> LITERAL_ARGUMENT_MEMBERS = {"kind", "value"};

        /// <summary>
        /// What the literals of one read_literal call are read with.
        /// </summary>
        struct literal_source {
            json_reader &reader;
            const program_contract &contract;
            std::vector<asset_site> &assets;
            u64 &expanded;
        };

        [[nodiscard]] std::optional<program_value> literal_read(
          const literal_source &source,
          yyjson_val *value,
          const literal_type &type,
          const std::string &pointer,
          u32 line
        );

        [[nodiscard]] std::string_view literal_string(yyjson_val *value) noexcept {
            return {yyjson_get_str(value), yyjson_get_len(value)};
        }

        /*---------------------------------------------------------------------------*/
        // Dates and ids

        // The digits text[from, from + count) as a number, or nothing.
        [[nodiscard]] std::optional<i64> literal_digits(std::string_view text, usize from, usize count) noexcept {
            if (text.size() < from + count) {
                return std::nullopt;
            }
            i64 number = 0;
            for (const char digit : text.substr(from, count)) {
                if (digit < '0' || digit > '9') {
                    return std::nullopt;
                }
                number = number * 10 + (digit - '0');
            }
            return number;
        }

        [[nodiscard]] constexpr bool literal_is_leap(i64 year) noexcept {
            return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
        }

        // The days from 0001-01-01 to the first of January of 'year'.
        [[nodiscard]] constexpr i64 literal_days_before_year(i64 year) noexcept {
            const i64 past = year - 1;
            return past * 365 + past / 4 - past / 100 + past / 400;
        }

        // The days from 1970-01-01 to a date, or nothing for a date no calendar has.
        [[nodiscard]] std::optional<i64> literal_days(i64 year, i64 month, i64 day) noexcept {
            constexpr std::array<i64, 12> monthDays = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            if (year < 1 || month < 1 || month > 12 || day < 1) {
                return std::nullopt;
            }
            const auto length_of = [&monthDays, year](i64 number) {
                const i64 leapDay = number == 2 && literal_is_leap(year) ? 1 : 0;
                return monthDays[static_cast<usize>(number - 1)] + leapDay;
            };
            if (day > length_of(month)) {
                return std::nullopt;
            }
            i64 days = literal_days_before_year(year) - literal_days_before_year(1970) + day - 1;
            for (i64 past = 1; past < month; ++past) {
                days += length_of(past);
            }
            return days;
        }

        // An ID as documents write it: "0x" and one to sixteen hexadecimal digits.
        [[nodiscard]] std::optional<u64> literal_id(std::string_view text) noexcept {
            if (!text.starts_with("0x") || text.size() < 3 || text.size() > 18) {
                return std::nullopt;
            }
            u64 id = 0;
            const char *end = text.data() + text.size();
            const std::from_chars_result read = std::from_chars(text.data() + 2, end, id, 16);
            return read.ec == std::errc() && read.ptr == end ? std::optional(id) : std::nullopt;
        }

        /*---------------------------------------------------------------------------*/
        // Texts, records and lists

        // What one value of the record takes with every field's default (LITERAL_EXPANDED_MAX_BYTES).
        [[nodiscard]] u64 literal_defaults_bytes(const program_record &record) noexcept {
            u64 bytes = LITERAL_EXPANDED_VALUE_BYTES;
            for (const program_field &field : record.fields) {
                bytes += LITERAL_EXPANDED_VALUE_BYTES + field.defaultValue.text.size();
                for (const program_value &argument : field.defaultValue.items) {
                    bytes += LITERAL_EXPANDED_VALUE_BYTES + argument.text.size();
                }
            }
            return bytes;
        }

        // Adds 'rows' values of the record to what the document's literals fill in, or reports that it is too much.
        [[nodiscard]] bool literal_expand(
          const literal_source &source,
          const program_record &record,
          usize rows,
          const std::string &pointer,
          u32 line
        ) {
            const u64 room = LITERAL_EXPANDED_MAX_BYTES - source.expanded;
            const u64 each = literal_defaults_bytes(record);
            if (rows != 0 && each > room / rows) {
                source.reader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format(
                    "the document's RECORD and LIST defaults grow above {} MiB with the field defaults of '{}'",
                    LITERAL_EXPANDED_MAX_BYTES / (1024u * 1024u),
                    record.name
                  )
                );
                return false;
            }
            source.expanded += each * rows;
            return true;
        }

        // One argument of a text: a whole number is an INT, any other number a FLOAT, a string a STRING. A kind that
        // JSON has no value for is named: {"kind": "DATETIME", "value": "2026-12-08T09:30:00Z"}, and so a DURATION.
        [[nodiscard]] std::optional<program_value> literal_read_argument(
          const literal_source &source,
          yyjson_val *value,
          const std::string &pointer,
          u32 line
        ) {
            literal_type type = {};
            if (yyjson_is_int(value)) {
                type.kind = program_kind::INT;
            } else if (yyjson_is_real(value)) {
                type.kind = program_kind::FLOAT;
            } else if (yyjson_is_str(value)) {
                type.kind = program_kind::STRING;
            } else if (yyjson_is_obj(value)) {
                const std::vector<json_member> members =
                  source.reader.members(value, pointer, LITERAL_ARGUMENT_MEMBERS, {}, "an argument");
                const json_member *kind = find_member(members, "kind");
                const json_member *given = find_member(members, "value");
                const std::string_view name =
                  kind != nullptr && yyjson_is_str(kind->value) ? literal_string(kind->value) : std::string_view();
                if (given == nullptr || (name != "DATETIME" && name != "DURATION")) {
                    source.reader.fail(
                      "UI_SCHEMA",
                      pointer,
                      line,
                      "an argument written as an object has a \"kind\", DATETIME or DURATION, and a \"value\""
                    );
                    return std::nullopt;
                }
                type.kind = name == "DATETIME" ? program_kind::DATETIME : program_kind::DURATION;
                const u32 valueLine = source.reader.line_of(given->key, line);
                return literal_read(source, given->value, type, pointer + "/value", valueLine);
            } else {
                source.reader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  "an argument is a number, a string, or an object of a \"kind\" and a \"value\""
                );
                return std::nullopt;
            }
            return literal_read(source, value, type, pointer, line);
        }

        [[nodiscard]] std::optional<program_value> literal_read_text(
          const literal_source &source,
          yyjson_val *value,
          const std::string &pointer,
          u32 line
        ) {
            json_reader &reader = source.reader;
            const std::vector<json_member> members = reader.members(
              value,
              pointer,
              LITERAL_TEXT_MEMBERS,
              {},
              "a LOCALISED_TEXT value"
            );
            const json_member *key = find_member(members, "key");
            if (key == nullptr) {
                reader.fail("UI_SCHEMA", pointer + "/key", line, "a LOCALISED_TEXT value needs a \"key\"");
                return std::nullopt;
            }
            const std::optional<std::string_view> keyText = reader.read_string(*key, pointer + "/key");
            if (!keyText) {
                return std::nullopt;
            }
            if (keyText->size() > PROGRAM_TEXT_KEY_MAX_BYTES) {
                reader.fail(
                  "UI_SCHEMA",
                  pointer + "/key",
                  reader.line_of(key->key, line),
                  std::format("a \"key\" is at most {} bytes, not {}", PROGRAM_TEXT_KEY_MAX_BYTES, keyText->size())
                );
                return std::nullopt;
            }
            program_value text = {};
            text.kind = program_kind::LOCALISED_TEXT;
            text.text = std::string(*keyText);
            const json_member *arguments = find_member(members, "args");
            if (arguments == nullptr) {
                return text;
            }
            const std::string argumentsPointer = pointer + "/args";
            const u32 argumentsLine = reader.line_of(arguments->key, line);
            if (!yyjson_is_obj(arguments->value) || yyjson_obj_size(arguments->value) > PROGRAM_TEXT_MAX_ARGUMENTS) {
                reader.fail(
                  "UI_SCHEMA",
                  argumentsPointer,
                  argumentsLine,
                  std::format("\"args\" must be an object of at most {} arguments", PROGRAM_TEXT_MAX_ARGUMENTS)
                );
                return std::nullopt;
            }
            bool valid = true;
            yyjson_obj_iter iterator = yyjson_obj_iter_with(arguments->value);
            yyjson_val *nameValue = nullptr;
            while ((nameValue = yyjson_obj_iter_next(&iterator)) != nullptr) {
                const std::string_view name = literal_string(nameValue);
                const std::string argumentPointer = std::format("{}/{}", argumentsPointer, pointer_token(name));
                const u32 argumentLine = reader.line_of(nameValue, argumentsLine);
                if (!is_argument_name(name)) {
                    reader.fail(
                      "UI_NAME_INVALID",
                      argumentPointer,
                      argumentLine,
                      std::format(
                        "'{}' cannot name an argument: start with a letter or '_', then use letters, digits and "
                        "'_', at most 64 characters",
                        name
                      )
                    );
                    valid = false;
                    continue;
                }
                if (std::find(text.names.begin(), text.names.end(), name) != text.names.end()) {
                    reader.fail("UI_SCHEMA", argumentPointer, argumentLine, std::format("'{}' appears twice", name));
                    valid = false;
                    continue;
                }
                std::optional<program_value> argument = literal_read_argument(
                  source,
                  yyjson_obj_iter_get_val(nameValue),
                  argumentPointer,
                  argumentLine
                );
                if (!argument) {
                    valid = false;
                    continue;
                }
                text.names.emplace_back(name);
                text.items.push_back(std::move(*argument));
            }
            return valid ? std::optional(std::move(text)) : std::nullopt;
        }

        // A record's value; 'outGiven' gets, per field, whether the literal names it.
        [[nodiscard]] std::optional<program_value> literal_read_record(
          const literal_source &source,
          yyjson_val *value,
          u16 type,
          const std::string &pointer,
          u32 line,
          std::vector<bool> &outGiven
        ) {
            json_reader &reader = source.reader;
            const program_record &record = source.contract.records[type];
            outGiven.assign(record.fields.size(), false);
            if (!yyjson_is_obj(value)) {
                reader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format("a value of '{}' is a JSON object of its fields", record.name)
                );
                return std::nullopt;
            }
            program_value row = zero_literal(source.contract, program_kind::RECORD, type);
            bool valid = true;
            yyjson_obj_iter iterator = yyjson_obj_iter_with(value);
            yyjson_val *nameValue = nullptr;
            while ((nameValue = yyjson_obj_iter_next(&iterator)) != nullptr) {
                const std::string_view name = literal_string(nameValue);
                const std::string fieldPointer = std::format("{}/{}", pointer, pointer_token(name));
                const u32 fieldLine = reader.line_of(nameValue, line);
                const auto named = [name](const program_field &field) { return field.name == name; };
                const auto field = std::find_if(record.fields.begin(), record.fields.end(), named);
                if (field == record.fields.end()) {
                    reader.fail(
                      "UI_SCHEMA",
                      fieldPointer,
                      fieldLine,
                      std::format("'{}' is not a field of '{}'", name, record.name)
                    );
                    valid = false;
                    continue;
                }
                const usize index = static_cast<usize>(field - record.fields.begin());
                if (outGiven[index]) {
                    reader.fail("UI_SCHEMA", fieldPointer, fieldLine, std::format("'{}' appears twice", name));
                    valid = false;
                    continue;
                }
                outGiven[index] = true;
                std::optional<program_value> given = literal_read(
                  source,
                  yyjson_obj_iter_get_val(nameValue),
                  literal_type{.kind = field->kind, .type = field->type},
                  fieldPointer,
                  fieldLine
                );
                if (given) {
                    row.items[index] = std::move(*given);
                } else {
                    valid = false;
                }
            }
            return valid ? std::optional(std::move(row)) : std::nullopt;
        }

        // A row's key as text, to find two rows with one key: an ID, an INT or a STRING.
        [[nodiscard]] std::string literal_key_text(const program_value &key) {
            if (key.kind == program_kind::STRING) {
                return key.text;
            }
            return key.kind == program_kind::ID ? std::format("{:#x}", key.wide) : std::format("{}", key.integer);
        }

        [[nodiscard]] std::optional<program_value> literal_read_list(
          const literal_source &source,
          yyjson_val *value,
          const literal_type &type,
          const std::string &pointer,
          u32 line
        ) {
            json_reader &reader = source.reader;
            const program_record &record = source.contract.records[type.type];
            if (!yyjson_is_arr(value) || yyjson_arr_size(value) > PROGRAM_LIST_MAX_ROWS) {
                reader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format("a LIST is an array of at most {} rows of '{}'", PROGRAM_LIST_MAX_ROWS, record.name)
                );
                return std::nullopt;
            }
            if (!literal_expand(source, record, yyjson_arr_size(value), pointer, line)) {
                return std::nullopt;
            }
            program_value list = {};
            list.kind = program_kind::LIST;
            list.items.reserve(yyjson_arr_size(value));
            std::vector<std::pair<std::string, usize>> keys = {};
            bool valid = true;
            usize nextRow = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const usize rowIndex = nextRow++;
                const std::string rowPointer = std::format("{}/{}", pointer, rowIndex);
                std::vector<bool> given = {};
                std::optional<program_value> row = literal_read_record(
                  source,
                  item,
                  type.type,
                  rowPointer,
                  line,
                  given
                );
                if (!row) {
                    valid = false;
                    continue;
                }
                if (record.key < given.size()) {
                    if (!given[record.key]) {
                        reader.fail(
                          "UI_SCHEMA",
                          rowPointer,
                          line,
                          std::format("a row needs its key '{}'", record.fields[record.key].name)
                        );
                        valid = false;
                        continue;
                    }
                    keys.emplace_back(literal_key_text(row->items[record.key]), rowIndex);
                }
                list.items.push_back(std::move(*row));
            }
            std::sort(keys.begin(), keys.end());
            for (usize entry = 1; entry < keys.size(); ++entry) {
                if (keys[entry].first == keys[entry - 1].first) {
                    reader.fail(
                      "UI_SCHEMA",
                      std::format("{}/{}", pointer, keys[entry].second),
                      line,
                      std::format("two rows have the key '{}'", keys[entry].first)
                    );
                    valid = false;
                }
            }
            return valid ? std::optional(std::move(list)) : std::nullopt;
        }

        /*---------------------------------------------------------------------------*/
        // One literal

        [[nodiscard]] bool literal_is_float(yyjson_val *number) noexcept {
            return yyjson_is_num(number) &&
              std::fabs(yyjson_get_num(number)) <= static_cast<f64>(std::numeric_limits<f32>::max());
        }

        std::optional<program_value> literal_read(
          const literal_source &source,
          yyjson_val *value,
          const literal_type &type,
          const std::string &pointer,
          u32 line
        ) {
            json_reader &reader = source.reader;
            program_value literal = {};
            literal.kind = type.kind;
            const auto wrong = [&](std::string_view form) {
                reader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format("a value of kind {} is {}", program_kind_name(type.kind), form)
                );
                return std::nullopt;
            };
            // A whole number from -limit - extra to limit.
            const auto in_range = [value](i64 limit, i64 extra) {
                return yyjson_is_uint(value) ? yyjson_get_uint(value) <= static_cast<u64>(limit)
                                             : yyjson_is_sint(value) && yyjson_get_sint(value) >= -limit - extra;
            };
            switch (type.kind) {
                case program_kind::BOOL:
                    if (!yyjson_is_bool(value)) {
                        return wrong("true or false");
                    }
                    literal.integer = yyjson_get_bool(value) ? 1 : 0;
                    return literal;
                case program_kind::INT:
                    if (!in_range(std::numeric_limits<i32>::max(), 1)) {
                        return wrong("a whole number of 32 bits");
                    }
                    literal.integer = static_cast<i32>(yyjson_get_sint(value));
                    return literal;
                case program_kind::FLOAT:
                    if (!literal_is_float(value)) {
                        return wrong("a number");
                    }
                    literal.numbers[0] = static_cast<f32>(yyjson_get_num(value));
                    return literal;
                case program_kind::ENUM: {
                    const program_enum &declared = source.contract.enums[type.type];
                    if (!yyjson_is_str(value)) {
                        return wrong(std::format("the name of a value of '{}'", declared.name));
                    }
                    const auto found = std::find(declared.values.begin(), declared.values.end(), literal_string(value));
                    if (found == declared.values.end()) {
                        reader.fail(
                          "UI_SCHEMA",
                          pointer,
                          line,
                          std::format("'{}' is not a value of '{}'", literal_string(value), declared.name)
                        );
                        return std::nullopt;
                    }
                    literal.integer = static_cast<i32>(found - declared.values.begin());
                    return literal;
                }
                case program_kind::COLOUR: {
                    const auto colour = read_colour_literal(value);
                    if (!colour) {
                        return wrong("[r, g, b, a], linear");
                    }
                    literal.numbers = *colour;
                    return literal;
                }
                case program_kind::STRING:
                    if (!yyjson_is_str(value)) {
                        return wrong("a string");
                    }
                    if (yyjson_get_len(value) > type.maxBytes) {
                        reader.fail(
                          "UI_SCHEMA",
                          pointer,
                          line,
                          std::format("the text is {} bytes, above its {} bytes", yyjson_get_len(value), type.maxBytes)
                        );
                        return std::nullopt;
                    }
                    literal.text = std::string(literal_string(value));
                    return literal;
                case program_kind::LOCALISED_TEXT:
                    if (!yyjson_is_obj(value)) {
                        return wrong("an object with a \"key\" and, for its arguments, \"args\"");
                    }
                    return literal_read_text(source, value, pointer, line);
                case program_kind::ASSET:
                    if (!yyjson_is_str(value)) {
                        return wrong("an asset path or \"\" for none");
                    }
                    literal.text = std::string(literal_string(value));
                    if (literal.text.empty()) {
                        return literal;
                    }
                    if (!is_asset_path(literal.text)) {
                        reader.fail(
                          "UI_ASSET_PATH_INVALID",
                          pointer,
                          line,
                          std::format("'{}' is not an asset path such as \"assets://ui/icon.png\"", literal.text)
                        );
                        return std::nullopt;
                    }
                    source.assets.push_back(asset_site{.path = literal.text, .pointer = pointer, .line = line});
                    return literal;
                case program_kind::ID: {
                    const std::optional<u64> id = yyjson_is_str(value) ? literal_id(literal_string(value))
                                                                       : std::nullopt;
                    if (!id) {
                        return wrong("a string of \"0x\" and 1 to 16 hexadecimal digits, such as \"0x1f\"");
                    }
                    literal.wide = *id;
                    return literal;
                }
                case program_kind::DATETIME: {
                    const std::optional<i64> instant = yyjson_is_str(value) ? parse_datetime(literal_string(value))
                                                                            : std::nullopt;
                    if (!instant) {
                        reader.fail(
                          "UI_DATETIME_FORMAT",
                          pointer,
                          line,
                          "a DATETIME is a date and time with its zone, such as \"2026-12-08T09:30:00Z\" or "
                          "\"2026-12-08T20:30:00.250+11:00\""
                        );
                        return std::nullopt;
                    }
                    literal.wide = static_cast<u64>(*instant);
                    return literal;
                }
                case program_kind::ANCHOR:
                    if (!yyjson_is_null(value)) {
                        return wrong("null in a document: only Game code gives it an entity");
                    }
                    return literal;
                case program_kind::RECORD: {
                    if (!literal_expand(source, source.contract.records[type.type], 1, pointer, line)) {
                        return std::nullopt;
                    }
                    std::vector<bool> given = {};
                    return literal_read_record(source, value, type.type, pointer, line, given);
                }
                case program_kind::LIST:
                    return literal_read_list(source, value, type, pointer, line);
                case program_kind::DURATION:
                    if (!in_range(LITERAL_MAX_DURATION, 0)) {
                        return wrong("a whole number of milliseconds");
                    }
                    literal.wide = static_cast<u64>(yyjson_get_sint(value));
                    return literal;
            }
            return std::nullopt;
        }
    }

    std::optional<std::array<f32, 4>> read_colour_literal(yyjson_val *value) noexcept {
        std::array<f32, 4> rgba = {};
        if (!yyjson_is_arr(value) || yyjson_arr_size(value) != rgba.size()) {
            return std::nullopt;
        }
        for (usize channel = 0; channel < rgba.size(); ++channel) {
            yyjson_val *item = yyjson_arr_get(value, channel);
            if (!literal_is_float(item)) {
                return std::nullopt;
            }
            rgba[channel] = static_cast<f32>(yyjson_get_num(item));
        }
        return rgba;
    }

    std::string_view program_kind_name(program_kind kind) noexcept {
        switch (kind) {
            case program_kind::BOOL:
                return "BOOL";
            case program_kind::INT:
                return "INT";
            case program_kind::FLOAT:
                return "FLOAT";
            case program_kind::ENUM:
                return "ENUM";
            case program_kind::COLOUR:
                return "COLOUR";
            case program_kind::STRING:
                return "STRING";
            case program_kind::LOCALISED_TEXT:
                return "LOCALISED_TEXT";
            case program_kind::ASSET:
                return "ASSET";
            case program_kind::ID:
                return "ID";
            case program_kind::DATETIME:
                return "DATETIME";
            case program_kind::ANCHOR:
                return "ANCHOR";
            case program_kind::RECORD:
                return "RECORD";
            case program_kind::LIST:
                return "LIST";
            case program_kind::DURATION:
                return "DURATION";
        }
        return "";
    }

    std::optional<i64> parse_datetime(std::string_view text) noexcept {
        // "YYYY-MM-DDThh:mm:ss", then an optional fraction, then the zone.
        constexpr usize SECONDS_END = 19;
        const std::optional<i64> year = literal_digits(text, 0, 4);
        const std::optional<i64> month = literal_digits(text, 5, 2);
        const std::optional<i64> day = literal_digits(text, 8, 2);
        const std::optional<i64> hour = literal_digits(text, 11, 2);
        const std::optional<i64> minute = literal_digits(text, 14, 2);
        const std::optional<i64> second = literal_digits(text, 17, 2);
        if (!year || !month || !day || !hour || !minute || !second) {
            return std::nullopt;
        }
        const bool separated = text[4] == '-' && text[7] == '-' && text[10] == 'T' && text[13] == ':' &&
          text[16] == ':';
        const std::optional<i64> days = literal_days(*year, *month, *day);
        if (!separated || !days || *hour > 23 || *minute > 59 || *second > 59) {
            return std::nullopt;
        }

        std::string_view zone = text.substr(SECONDS_END);
        i64 fraction = 0;
        if (zone.starts_with('.')) {
            zone.remove_prefix(1);
            i64 unit = 100;
            usize count = 0;
            while (count < zone.size() && zone[count] >= '0' && zone[count] <= '9') {
                fraction += (zone[count] - '0') * unit;
                unit /= 10;
                ++count;
            }
            if (count == 0 || count > 3) {
                return std::nullopt;
            }
            zone.remove_prefix(count);
        }
        i64 offset = 0;
        if (zone != "Z") {
            const std::optional<i64> offsetHour = literal_digits(zone, 1, 2);
            const std::optional<i64> offsetMinute = literal_digits(zone, 4, 2);
            if (zone.size() != 6 || (zone[0] != '+' && zone[0] != '-') || zone[3] != ':' || !offsetHour ||
                !offsetMinute || *offsetHour > 23 || *offsetMinute > 59) {
                return std::nullopt;
            }
            offset = (*offsetHour * 60 + *offsetMinute) * (zone[0] == '-' ? -1 : 1);
        }

        static_assert(LITERAL_FIRST_DATETIME == -literal_days_before_year(1970) * LITERAL_DAY_MILLISECONDS);
        static_assert(
          LITERAL_LAST_DATETIME ==
          LITERAL_FIRST_DATETIME + literal_days_before_year(10'000) * LITERAL_DAY_MILLISECONDS - 1
        );
        const i64 minutes = *hour * 60 + *minute - offset;
        const i64 instant = *days * LITERAL_DAY_MILLISECONDS + minutes * 60'000 + *second * 1000 + fraction;
        // An offset can move the first or the last day out of the years 0001 to 9999.
        const bool inYears = instant >= LITERAL_FIRST_DATETIME && instant <= LITERAL_LAST_DATETIME;
        return inYears ? std::optional(instant) : std::nullopt;
    }

    program_value zero_literal(const program_contract &contract, program_kind kind, u16 type) {
        program_value value = {};
        value.kind = kind;
        if (kind == program_kind::RECORD && type < contract.records.size()) {
            const std::vector<program_field> &fields = contract.records[type].fields;
            value.items.reserve(fields.size());
            for (const program_field &field : fields) {
                value.items.push_back(field.defaultValue);
            }
        }
        return value;
    }

    std::optional<program_value> read_literal(
      json_reader &reader,
      const program_contract &contract,
      yyjson_val *value,
      const literal_type &type,
      const std::string &pointer,
      u32 line,
      std::vector<asset_site> &assets,
      u64 &expanded
    ) {
        return literal_read(
          literal_source{.reader = reader, .contract = contract, .assets = assets, .expanded = expanded},
          value,
          type,
          pointer,
          line
        );
    }

    std::optional<program_value> read_literal(
      json_reader &reader,
      const program_contract &contract,
      yyjson_val *value,
      const literal_type &type,
      const std::string &pointer,
      u32 line,
      std::vector<asset_site> &assets
    ) {
        CONJURE_ASSERT(
          type.kind != program_kind::RECORD && type.kind != program_kind::LIST,
          "read_literal: a RECORD or a LIST counts what it fills in"
        );
        u64 expanded = 0;
        return read_literal(reader, contract, value, type, pointer, line, assets, expanded);
    }

    bool is_argument_name(std::string_view name) noexcept {
        const auto is_letter = [](char character) {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
              character == '_';
        };
        return !name.empty() && name.size() <= REGISTRATION_NAME_MAX_BYTES && is_letter(name[0]) &&
          std::all_of(name.begin(), name.end(), [is_letter](char character) {
              return is_letter(character) || (character >= '0' && character <= '9');
          });
    }
}
