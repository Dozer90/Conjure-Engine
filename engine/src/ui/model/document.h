#pragma once

#include "json_reader.h"
#include "program.h"

#include "conjure/ui/ui_registry.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The UI document reader (docs/design/19_ui_system.md 18.1, 18.8): `.ui.json` text to a ui_program, with every
// problem as a ui_diagnostic. The binding compiler (binding_compiler.h) is its part for `bindings`.

namespace conjure::ui::detail {

    /// <summary>
    /// The "format" value of a UI document.
    /// </summary>
    inline constexpr std::string_view DOCUMENT_FORMAT = "conjure.ui";

    /// <summary>
    /// The schema version this build reads.
    /// </summary>
    inline constexpr u32 DOCUMENT_VERSION = 1;

    /// <summary>
    /// Ids are allocated below this (18.2).
    /// </summary>
    inline constexpr u32 DOCUMENT_ID_LIMIT = 1u << 24;

    /// <summary>
    /// An ASSET literal of the document: its path and its place in the text, for resolution and its diagnostic.
    /// </summary>
    struct asset_site {
        std::string path = {};
        std::string pointer = {};
        u32 line = 0;
    };

    /// <summary>
    /// A read document: the program with every ASSET value's id still null, and the ASSET literals to resolve.
    /// </summary>
    struct parsed_document {
        ui_program program = {};
        std::vector<asset_site> assets = {};
    };

    /// <summary>
    /// Finds an asset by path; nothing when no record has that path.
    /// </summary>
    using asset_resolver = std::function<std::optional<core::uuid>(std::string_view path)>;

    /// <summary>
    /// Reads a UI document strictly. 'diagnostics' is cleared, then gets every problem, each naming 'file'; any
    /// problem fails with DOCUMENT_INVALID (json_reader.h's document_error). A bad "format" or "version" stops the
    /// read there.
    /// </summary>
    [[nodiscard]] core::result<parsed_document> parse_document(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    );

    /// <summary>
    /// Resolves every ASSET literal of 'document' through 'resolver' and fills the program's dependency list; a path
    /// no asset has is UI_ASSET_NOT_FOUND. 'diagnostics' gets the problems, each naming 'file'; any problem fails with
    /// DOCUMENT_INVALID.
    /// </summary>
    [[nodiscard]] core::result<ui_program> resolve_document(
      parsed_document document,
      const asset_resolver &resolver,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    );

    /// <summary>
    /// Reads a literal of 'kind' (7.2's JSON forms of the stored kinds); reports and returns nothing for a value of
    /// another form. A STRING longer than 'maxBytes' is UI_SCHEMA; an ASSET path is recorded in 'assets'.
    /// </summary>
    [[nodiscard]] std::optional<program_value> read_literal(
      json_reader &reader,
      yyjson_val *value,
      program_kind kind,
      u32 maxBytes,
      const std::string &pointer,
      u32 line,
      std::vector<asset_site> &assets
    );

    /// <summary>
    /// The kind's name as documents write it ("BOOL").
    /// </summary>
    [[nodiscard]] std::string_view program_kind_name(program_kind kind) noexcept;
}
