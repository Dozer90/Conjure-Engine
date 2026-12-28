#include "conjure/ui/value_data.h"

#include "ui/model/literal.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"

#include <array>
#include <cstring>
#include <limits>

namespace conjure::ui {

    namespace {

        constexpr usize VALUE_DATA_COUNT_BYTES = sizeof(u32);

        [[nodiscard]] u32 value_data_read_u32(std::string_view bytes, usize offset) noexcept {
            u32 number = 0;
            std::memcpy(&number, bytes.data() + offset, sizeof(number));
            return number;
        }

        void value_data_append(std::string &out, u32 number) {
            std::array<char, sizeof(number)> bytes = {};
            std::memcpy(bytes.data(), &number, sizeof(number));
            out.append(bytes.data(), bytes.size());
        }

        [[nodiscard]] core::error value_data_refused(std::string_view what) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "{}", what);
        }

        [[nodiscard]] core::result<void> value_data_check_text(std::string_view encoded) {
            field_reader fields(encoded);
            const std::optional<value_view> key = fields.next();
            if (!key || key->kind() != value_kind::STRING ||
                key->bytes().size() > detail::PROGRAM_TEXT_KEY_MAX_BYTES) {
                return value_data_refused("a LOCALISED_TEXT starts with its key, at most 1024 bytes");
            }
            std::array<std::string_view, detail::PROGRAM_TEXT_MAX_ARGUMENTS> names = {};
            usize count = 0;
            while (!fields.at_end()) {
                if (count == names.size()) {
                    return value_data_refused("a LOCALISED_TEXT takes at most four arguments");
                }
                const std::optional<value_view> name = fields.next();
                const std::optional<value_view> value = fields.next();
                if (!name || !value || name->kind() != value_kind::STRING || !detail::is_argument_name(name->bytes())) {
                    return value_data_refused("an argument of a LOCALISED_TEXT is a name and a value");
                }
                for (usize earlier = 0; earlier < count; ++earlier) {
                    if (names[earlier] == name->bytes()) {
                        return value_data_refused("a LOCALISED_TEXT names an argument twice");
                    }
                }
                names[count++] = name->bytes();
                switch (value->kind()) {
                    case value_kind::INT:
                    case value_kind::FLOAT:
                    case value_kind::STRING:
                    case value_kind::DATETIME:
                    case value_kind::DURATION:
                        CONJURE_TRY(check_value(*value, 0, nullptr));
                        break;
                    default:
                        return value_data_refused(
                          "an argument of a LOCALISED_TEXT is an INT, a FLOAT, a STRING, a DATETIME or a DURATION"
                        );
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> value_data_check_record(std::string_view encoded, const record_type *record) {
            field_reader fields(encoded);
            for (usize index = 0; record != nullptr && index < record->fields.size(); ++index) {
                const field_type &type = record->fields[index];
                const std::optional<value_view> field = fields.next();
                if (!field || field->kind() != type.kind) {
                    return core::make_error(
                      core::error_code::INVALID_ARGUMENT,
                      "field {} of a record is {}, not {}",
                      index,
                      value_kind_name(type.kind),
                      field ? value_kind_name(field->kind()) : "missing"
                    );
                }
                CONJURE_TRY(check_value(*field, type.enumValues, nullptr));
            }
            return fields.at_end() ? core::status::success()
                                   : core::result<void>(value_data_refused("a record holds more than its fields"));
        }

        [[nodiscard]] core::result<void> value_data_check_list(std::string_view encoded, const record_type *record) {
            const list_view rows(encoded);
            const u32 count = encoded.size() >= VALUE_DATA_COUNT_BYTES ? value_data_read_u32(encoded, 0) : 1;
            if (count > MAX_LIST_ROWS) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "a LIST of {} rows is over the limit of {}",
                  count,
                  MAX_LIST_ROWS
                );
            }
            if (rows.size() != count) {
                return value_data_refused("a LIST is not the rows it says");
            }
            // Rows that follow one another without a gap to the last byte are the whole of it.
            usize taken = (static_cast<usize>(count) + 1) * VALUE_DATA_COUNT_BYTES;
            for (u32 row = 0; row < count; ++row) {
                const std::string_view fields = rows.row(row);
                CONJURE_TRY(value_data_check_record(fields, record));
                taken += fields.size();
            }
            return taken == encoded.size() ? core::status::success()
                                           : core::result<void>(value_data_refused("a LIST is not the rows it says"));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Fields

    void append_field(std::string &out, const value_view &value) {
        const value_kind kind = value.kind();
        if (kind == value_kind::ANCHOR || kind == value_kind::RECORD || kind == value_kind::LIST) {
            CONJURE_ASSERT(false, "append_field: a {} is no field of a text or a record", value_kind_name(kind));
            return;
        }
        out.push_back(static_cast<char>(kind));
        if (views_bytes(kind)) {
            value_data_append(out, static_cast<u32>(value.bytes().size()));
            out.append(value.bytes());
            return;
        }
        std::array<char, sizeof(inline_value)> bytes = {};
        std::memcpy(bytes.data(), value.inline_bytes().data(), bytes.size());
        out.append(bytes.data(), inline_size(kind));
    }

    std::optional<value_view> field_reader::next() noexcept {
        if (mRest.empty()) {
            return std::nullopt;
        }
        const value_kind kind = static_cast<value_kind>(mRest.front());
        const std::string_view body = mRest.substr(1);
        if (kind == value_kind::STRING || kind == value_kind::LOCALISED_TEXT) {
            if (body.size() < VALUE_DATA_COUNT_BYTES ||
                value_data_read_u32(body, 0) > body.size() - VALUE_DATA_COUNT_BYTES) {
                return std::nullopt;
            }
            const std::string_view bytes = body.substr(VALUE_DATA_COUNT_BYTES, value_data_read_u32(body, 0));
            mRest = body.substr(VALUE_DATA_COUNT_BYTES + bytes.size());
            return value_view::of_bytes(kind, bytes);
        }
        const usize size = inline_size(kind);
        if (size == 0 || kind == value_kind::ANCHOR || size > body.size()) {
            return std::nullopt;
        }
        inline_value bytes = {};
        std::memcpy(bytes.data(), body.data(), size);
        mRest = body.substr(size);
        return value_view::of_inline(kind, bytes);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Lists

    list_view::list_view(std::string_view encoded) noexcept {
        if (encoded.size() < VALUE_DATA_COUNT_BYTES) {
            return;
        }
        const u32 count = value_data_read_u32(encoded, 0);
        const std::string_view rest = encoded.substr(VALUE_DATA_COUNT_BYTES);
        if (count > rest.size() / VALUE_DATA_COUNT_BYTES) {
            return;
        }
        mCount = count;
        mEnds = rest.substr(0, count * VALUE_DATA_COUNT_BYTES);
        mRows = rest.substr(mEnds.size());
    }

    std::string_view list_view::row(u32 index) const noexcept {
        if (index >= mCount) {
            return {};
        }
        const u32 start = index != 0 ? value_data_read_u32(mEnds, (index - 1u) * VALUE_DATA_COUNT_BYTES) : 0;
        const u32 end = value_data_read_u32(mEnds, index * VALUE_DATA_COUNT_BYTES);
        return start <= end && end <= mRows.size() ? mRows.substr(start, end - start) : std::string_view();
    }

    list_writer::list_writer() = default;

    list_writer::~list_writer() = default;

    void list_writer::add_row(std::string_view record) {
        if (mRows.size() + record.size() <= std::numeric_limits<u32>::max()) {
            mRows.append(record);
        }
        mEnds.push_back(static_cast<u32>(mRows.size()));
    }

    value_view list_writer::finish() {
        mEncoded.clear();
        mEncoded.reserve((mEnds.size() + 1) * VALUE_DATA_COUNT_BYTES + mRows.size());
        value_data_append(mEncoded, static_cast<u32>(mEnds.size()));
        for (const u32 end : mEnds) {
            value_data_append(mEncoded, end);
        }
        mEncoded.append(mRows);
        return value_view::of_bytes(value_kind::LIST, mEncoded);
    }

    void list_writer::clear() noexcept {
        mEnds.clear();
        mRows.clear();
        mEncoded.clear();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The check

    core::result<void> check_value(const value_view &value, u32 enumValues, const record_type *record) {
        const usize most = value.kind() == value_kind::STRING ? MAX_STRING_BYTES : MAX_ENCODED_BYTES;
        if (value.bytes().size() > most) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "a {} of {} bytes is over the {}-byte limit",
              value_kind_name(value.kind()),
              value.bytes().size(),
              most
            );
        }
        switch (value.kind()) {
            case value_kind::ENUM:
                if (value.as_enum() >= enumValues) {
                    return core::make_error(
                      core::error_code::INVALID_ARGUMENT,
                      "an ENUM of {} values has no value {}",
                      enumValues,
                      value.as_enum()
                    );
                }
                break;
            case value_kind::DATETIME:
                if (value.as_datetime() < detail::LITERAL_FIRST_DATETIME ||
                    value.as_datetime() > detail::LITERAL_LAST_DATETIME) {
                    return value_data_refused("a DATETIME is outside the years 0001 to 9999");
                }
                break;
            case value_kind::DURATION:
                if (value.as_duration() < -detail::LITERAL_MAX_DURATION ||
                    value.as_duration() > detail::LITERAL_MAX_DURATION) {
                    return value_data_refused("a DURATION is longer than a TimeSpan holds");
                }
                break;
            case value_kind::LOCALISED_TEXT:
                return value_data_check_text(value.bytes());
            case value_kind::RECORD:
                return value_data_check_record(value.bytes(), record);
            case value_kind::LIST:
                return value_data_check_list(value.bytes(), record);
            case value_kind::BOOL:
            case value_kind::INT:
            case value_kind::FLOAT:
            case value_kind::COLOUR:
            case value_kind::STRING:
            case value_kind::ASSET:
            case value_kind::ID:
            case value_kind::ANCHOR:
                break;
        }
        return core::status::success();
    }
}
