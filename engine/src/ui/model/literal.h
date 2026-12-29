#pragma once

#include "json_reader.h"
#include "program.h"

#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The value literals of a UI document (docs/design/19_ui_system.md 7.2): the JSON form of each value kind, read into a
// program_value. Defaults, a converter's results and a node's typed members all read their values here.

namespace conjure::ui::detail {

    /// <summary>
    /// Four linear RGBA channels. The caller supplies the diagnostic for the property that takes the colour.
    /// </summary>
    [[nodiscard]] std::optional<std::array<f32, 4>> read_colour_literal(yyjson_val *value) noexcept;

    /// <summary>
    /// An ASSET literal of the document: its path and its place in the text, for resolution and its diagnostic.
    /// </summary>
    struct asset_site {
        std::string path = {};
        std::string pointer = {};
        u32 line = 0;
        std::string file = {};              // of a derived document: the one of its chain that names the asset
        bool required = false;              // a stored widget path cannot be empty
    };

    /// <summary>
    /// The longest DURATION either way: what a C# TimeSpan holds, in whole milliseconds.
    /// </summary>
    inline constexpr i64 LITERAL_MAX_DURATION = 922'337'203'685'477;

    /// <summary>
    /// The first and the last DATETIME: 0001-01-01T00:00:00Z and 9999-12-31T23:59:59.999Z, in milliseconds since
    /// 1970-01-01T00:00:00Z.
    /// </summary>
    inline constexpr i64 LITERAL_FIRST_DATETIME = -62'135'596'800'000;
    inline constexpr i64 LITERAL_LAST_DATETIME = 253'402'300'799'999;

    /// <summary>
    /// The most the field defaults may take that the RECORD and LIST literals of one document fill in, so that a short
    /// text cannot ask for gigabytes: each value counts LITERAL_EXPANDED_VALUE_BYTES, and a text its bytes as well.
    /// </summary>
    inline constexpr u64 LITERAL_EXPANDED_MAX_BYTES = 16u * 1024u * 1024u;
    inline constexpr u64 LITERAL_EXPANDED_VALUE_BYTES = 32;

    /// <summary>
    /// The type a literal is read as: its kind, an ENUM's enum or a RECORD's or LIST's record as an index into the
    /// contract, and the most bytes a STRING may hold.
    /// </summary>
    struct literal_type {
        program_kind kind = program_kind::BOOL;
        u16 type = PROGRAM_NONE;
        u32 maxBytes = PROGRAM_STRING_MAX_BYTES;
    };

    /// <summary>
    /// Reads a literal of 'type' in 7.2's JSON form of its kind; reports and returns nothing for a value of another
    /// form. A STRING above its bytes, a LIST above PROGRAM_LIST_MAX_ROWS and two rows with one key are UI_SCHEMA; a
    /// DATETIME with no zone, or that is no date and time, is UI_DATETIME_FORMAT. An ASSET path is recorded in
    /// 'assets'. A field a record's literal leaves out takes the field's default; 'expanded' is the document's total of
    /// what such defaults take, and a RECORD or LIST that would bring it above LITERAL_EXPANDED_MAX_BYTES is UI_SCHEMA.
    /// An ANCHOR has no literal but null.
    /// </summary>
    [[nodiscard]] std::optional<program_value> read_literal(
      json_reader &reader,
      const program_contract &contract,
      yyjson_val *value,
      const literal_type &type,
      const std::string &pointer,
      u32 line,
      std::vector<asset_site> &assets,
      u64 &expanded
    );

    /// <summary>
    /// read_literal of a kind that fills in no defaults: any but RECORD and LIST.
    /// </summary>
    [[nodiscard]] std::optional<program_value> read_literal(
      json_reader &reader,
      const program_contract &contract,
      yyjson_val *value,
      const literal_type &type,
      const std::string &pointer,
      u32 line,
      std::vector<asset_site> &assets
    );

    /// <summary>
    /// Whether a message can use the name for an argument ("count" in "{count}"): letters, digits and '_', not starting
    /// with a digit, at most 64 characters.
    /// </summary>
    [[nodiscard]] bool is_argument_name(std::string_view name) noexcept;

    /// <summary>
    /// The value of a member with no literal: false, 0, an enum's first value, transparent black, the empty text, no
    /// asset, 1970-01-01T00:00:00Z, no rows, and for a record its fields' defaults.
    /// </summary>
    [[nodiscard]] program_value zero_literal(const program_contract &contract, program_kind kind, u16 type);

    /// <summary>
    /// The milliseconds since 1970-01-01T00:00:00Z of an ISO 8601 date and time in the extended form with a zone
    /// ("2026-12-08T20:30:00.250+11:00"): 'Z' or an offset, one to three digits of a fraction, the years 0001 to 9999
    /// both as written and in UTC (proleptic Gregorian, no leap second). Nothing for any other text.
    /// </summary>
    [[nodiscard]] std::optional<i64> parse_datetime(std::string_view text) noexcept;

    /// <summary>
    /// The kind's name as documents write it ("BOOL").
    /// </summary>
    [[nodiscard]] std::string_view program_kind_name(program_kind kind) noexcept;
}
