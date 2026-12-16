#pragma once

#include "conjure/ui/ui_registry.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <yyjson.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The strict JSON reading the UI documents share (the registry and the UI document, docs/design/19_ui_system.md 18.5,
// 24.1): yyjson reads a padded copy in situ, so every string keeps its offset in the source and each diagnostic names
// the line of its member's key. Model code: it includes only core, yyjson and core-only UI headers.

namespace conjure::ui::detail {

    /// <summary>
    /// The longest registration or document name in bytes (is_registration_name, defined in json_reader.cpp).
    /// </summary>
    inline constexpr usize REGISTRATION_NAME_MAX_BYTES = 64;

    /// <summary>
    /// One member of a JSON object: its name, its key (for the line) and its value.
    /// </summary>
    struct json_member {
        std::string_view name = {};
        yyjson_val *key = nullptr;
        yyjson_val *value = nullptr;
    };

    /// <summary>
    /// A parsed JSON text and the diagnostics of its reading. Not copyable: yyjson's values point into the buffer.
    /// </summary>
    class json_reader {
        private:
            struct document_deleter {
                void operator()(yyjson_doc *document) const noexcept {
                    yyjson_doc_free(document);
                }
            };

            // The in-situ copy: strings point into it at their offsets in mText. Unescaping rewrites a string's own
            // bytes, so lines are counted in mText.
            std::vector<char> mBuffer = {};
            std::unique_ptr<yyjson_doc, document_deleter> mDocument = nullptr;
            std::string_view mText = {};
            std::string mFile = {};
            std::vector<ui_diagnostic> &mDiagnostics;

        public:
            /// <summary>
            /// Parses 'text'; text that is not JSON gives one UI_JSON_INVALID with the parser's line. 'file' names the
            /// document in every diagnostic ("" when unknown).
            /// </summary>
            json_reader(std::string_view text, std::string_view file, std::vector<ui_diagnostic> &diagnostics);
            ~json_reader();

            json_reader(const json_reader &) = delete;
            json_reader &operator=(const json_reader &) = delete;

        public:
            /// <summary>
            /// The root value, or nullptr when the text is not JSON.
            /// </summary>
            [[nodiscard]] yyjson_val *root() const noexcept;

            /// <summary>
            /// The 1-based line of a string key or value; 'fallback' for any other value.
            /// </summary>
            [[nodiscard]] u32 line_of(yyjson_val *value, u32 fallback) const noexcept;

            /// <summary>
            /// Records one problem.
            /// </summary>
            void fail(std::string_view code, std::string pointer, u32 line, std::string message);

            /// <summary>
            /// The members of an object in text order. A member 'later' lists is UI_NOT_YET_SUPPORTED, one neither
            /// list holds is UI_SCHEMA ("'x' is not a member of <where>"), and so are a repeated one and a `notes`
            /// that is not a string; each is reported and left out.
            /// </summary>
            [[nodiscard]] std::vector<json_member> members(
              yyjson_val *object,
              std::string_view pointer,
              std::span<const std::string_view> known,
              std::span<const std::string_view> later,
              std::string_view where
            );

            /// <summary>
            /// A string member's text, or nothing after reporting a value of another type.
            /// </summary>
            [[nodiscard]] std::optional<std::string_view> read_string(
              const json_member &member,
              const std::string &pointer
            );

        private:
            [[nodiscard]] u32 line_at(usize position) const noexcept;
    };

    /// <summary>
    /// The member of that name, or nullptr.
    /// </summary>
    [[nodiscard]] const json_member *find_member(std::span<const json_member> members, std::string_view name) noexcept;

    /// <summary>
    /// A member name as a JSON pointer token ('~' as "~0", '/' as "~1", RFC 6901).
    /// </summary>
    [[nodiscard]] std::string pointer_token(std::string_view name);

    /// <summary>
    /// True for "&lt;mount&gt;://&lt;path&gt;": a lower-case mount, then '/'-separated segments that are neither
    /// empty, "." nor "..", with no backslash and no control character.
    /// </summary>
    [[nodiscard]] bool is_asset_path(std::string_view path) noexcept;

    /// <summary>
    /// Sorts the diagnostics by line (stable) and returns DOCUMENT_INVALID naming the first, with one line per
    /// diagnostic ("&lt;file&gt;:&lt;line&gt;: &lt;code&gt; at '&lt;pointer&gt;': &lt;message&gt;"). 'diagnostics' must
    /// not be empty.
    /// </summary>
    [[nodiscard]] core::error document_error(std::vector<ui_diagnostic> &diagnostics);
}
