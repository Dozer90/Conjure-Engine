#pragma once

#include "conjure/ui/value.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The bytes a LOCALISED_TEXT, a RECORD and a LIST value view (docs/design/19_ui_system.md 5.1, 7.2): how Game code and
// the documents write them, how the frontend reads them, and the check that one fits its member's type. Native byte
// order, nothing aligned:
//
//   field             u8 value_kind, then an inline kind's inline_size bytes, or u32 byte count and the bytes
//   LOCALISED_TEXT    a STRING field, the string table's key; then per argument a STRING field, its name, and its value
//   RECORD            a field per field of the record, in declaration order
//   LIST              u32 row count, per row u32 where it ends, counted from the first row, then the rows (RECORDs)
//
//   std::string row = {};
//   ui::append_field(row, ui::value_view::of_string("sword"));
//   ui::append_field(row, ui::value_view::of_int(3));
//   ui::list_writer items = {};
//   items.add_row(row);
//   CONJURE_TRY(runtime.set_value(inventory, HASH, ITEMS, items.finish()));

namespace conjure::ui {

    /// <summary>
    /// The most bytes a LOCALISED_TEXT, a RECORD or a LIST value takes, 64 MiB.
    /// </summary>
    inline constexpr usize MAX_ENCODED_BYTES = 64u * 1024u * 1024u;

    /// <summary>
    /// The most rows a LIST holds in every configuration (19 5.1).
    /// </summary>
    inline constexpr u32 MAX_LIST_ROWS = 65536;

    /// <summary>
    /// The type of one field of a record.
    /// </summary>
    struct field_type {
        value_kind kind = value_kind::BOOL;
        u32 enumValues = 0;                         // ENUM: how many values its enum has
    };

    /// <summary>
    /// The type of a RECORD member and of a LIST's rows: its fields in declaration order.
    /// </summary>
    struct record_type {
        std::vector<field_type> fields = {};
    };

    /// <summary>
    /// Appends a value as a field to a text or a record. An ANCHOR, a RECORD or a LIST is no field: it asserts and
    /// appends nothing.
    /// </summary>
    CONJURE_API void append_field(std::string &out, const value_view &value);

    /// <summary>
    /// Reads the fields of a text or a record one after another.
    /// </summary>
    class CONJURE_API field_reader {
        private:
            std::string_view mRest = {};

        public:
            explicit field_reader(std::string_view encoded) noexcept :
                mRest(encoded) {}

        public:
            /// <summary>
            /// The next field, or nothing at the end and at bytes that are no field; at_end() tells the two apart.
            /// </summary>
            [[nodiscard]] std::optional<value_view> next() noexcept;

            /// <summary>
            /// True once every byte was read.
            /// </summary>
            [[nodiscard]] bool at_end() const noexcept {
                return mRest.empty();
            }
    };

    /// <summary>
    /// The rows of a LIST value.
    /// </summary>
    class CONJURE_API list_view {
        private:
            std::string_view mEnds = {};
            std::string_view mRows = {};
            u32 mCount = 0;

        public:
            /// <summary>
            /// The rows of 'encoded'; none for bytes that do not hold the row table they say.
            /// </summary>
            explicit list_view(std::string_view encoded) noexcept;

        public:
            [[nodiscard]] u32 size() const noexcept {
                return mCount;
            }

            /// <summary>
            /// The fields of a row, for a field_reader; empty past the last row and where the table is not in order.
            /// </summary>
            [[nodiscard]] std::string_view row(u32 index) const noexcept;
    };

    /// <summary>
    /// Writes a LIST value row by row. It keeps its room, so a list written every frame allocates nothing once warm.
    /// </summary>
    class CONJURE_API list_writer {
        private:
            std::vector<u32> mEnds = {};
            std::string mRows = {};
            std::string mEncoded = {};

        public:
            list_writer();
            ~list_writer();

        public:
            /// <summary>
            /// Adds a row, a RECORD's bytes. A row that would take the list past MAX_ENCODED_BYTES is one too many: the
            /// list then fails check_value.
            /// </summary>
            void add_row(std::string_view record);

            /// <summary>
            /// The LIST of the rows added, which lives until the writer changes.
            /// </summary>
            [[nodiscard]] value_view finish();

            /// <summary>
            /// Starts over with no rows.
            /// </summary>
            void clear() noexcept;
    };

    /// <summary>
    /// Whether a value fits its type beyond its kind: a STRING its limit, an ENUM 'enumValues', a DATETIME the years
    /// 0001 to 9999, a DURATION what a C# TimeSpan holds, a LOCALISED_TEXT its key and its arguments (at most four,
    /// each named once, INT, FLOAT, STRING, DATETIME or DURATION), and a RECORD or each row of a LIST the fields of
    /// 'record' (nullptr is a record with no fields). Fails with INVALID_ARGUMENT saying what is wrong.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> check_value(
      const value_view &value,
      u32 enumValues,
      const record_type *record
    );
}
