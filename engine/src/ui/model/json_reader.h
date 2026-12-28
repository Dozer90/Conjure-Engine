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
// the line of its member's key. A derived document is read as one tree put together from its chain's (inheritance.h);
// the reader knows of every value which document it is from. Model code: it includes only core, yyjson and core-only UI
// headers.

namespace conjure::ui::detail {

    /// <summary>
    /// The longest registration or document name in bytes (is_registration_name, defined in json_reader.cpp).
    /// </summary>
    inline constexpr usize REGISTRATION_NAME_MAX_BYTES = 64;

    /// <summary>
    /// Ids are allocated below this (18.2); the bits above it say at which level of a chain (18.9).
    /// </summary>
    inline constexpr u32 DOCUMENT_ID_LIMIT = 1u << 24;

    /// <summary>
    /// One member of a JSON object: its name, its key (for the line) and its value.
    /// </summary>
    struct json_member {
        std::string_view name = {};
        yyjson_val *key = nullptr;
        yyjson_val *value = nullptr;
    };

    /// <summary>
    /// The tree of a derived document, its values laid out as an immutable yyjson document's. The strings stay in the
    /// texts they were read from. From 'first' on a segment's values are of the document 'source', and what stands at
    /// the pointer 'merged' stands at 'origin' in its own document, from 'line' on (0: not known).
    /// </summary>
    struct merged_document {
        struct segment {
            usize first = 0;
            usize source = 0;
        };
        struct graft {
            std::string merged = {};
            std::string origin = {};
            u32 line = 0;
        };

        std::vector<yyjson_val> values = {};
        std::vector<segment> segments = {};
        std::vector<graft> grafts = {};
    };

    /// <summary>
    /// A parsed JSON text and the diagnostics of its reading, with the texts of its bases for a derived document. Not
    /// copyable: yyjson's values point into the buffers. A line is counted through all texts, the document's own first,
    /// until settle() turns it into a file and its line.
    /// </summary>
    class json_reader {
        private:
            struct document_deleter {
                void operator()(yyjson_doc *document) const noexcept {
                    yyjson_doc_free(document);
                }
            };

            // One text. Strings point into the in-situ copy at their offsets; unescaping rewrites a string's own bytes,
            // so the lines are counted before it.
            struct source {
                std::vector<char> buffer = {};
                std::unique_ptr<yyjson_doc, document_deleter> document = nullptr;
                std::vector<usize> newlines = {};   // the offset of each, so that a line is found by bisection
                usize size = 0;
                std::string file = {};
                u32 firstLine = 0;                  // the lines of the texts before it
            };

            std::vector<source> mSources = {};      // the document's own text, then its bases', the nearest first
            merged_document mMerged = {};           // of a derived document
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
            /// Adds the text of the next base. Returns its root, or nullptr when it is no JSON object.
            /// </summary>
            [[nodiscard]] yyjson_val *add_source(std::string text, std::string file);

            /// <summary>
            /// Makes the tree put together from the texts the root.
            /// </summary>
            void set_merged(merged_document merged);

            /// <summary>
            /// The place among the texts, 0 for the document's own, of the one a value was read from.
            /// </summary>
            [[nodiscard]] usize source_of(const yyjson_val *value) const noexcept;

            /// <summary>
            /// The asset path of the document a value was read from.
            /// </summary>
            [[nodiscard]] std::string_view file_of(const yyjson_val *value) const noexcept {
                return mSources[source_of(value)].file;
            }

            /// <summary>
            /// The id a value holds: a number below DOCUMENT_ID_LIMIT, one of the document it is written in, or "^12",
            /// id 12 of the document one level up, "^^3" two levels up. Its level stands above the id's bits, the
            /// chain's root at level 0. Nothing for another value and for a level that is not there.
            /// </summary>
            [[nodiscard]] std::optional<u32> read_id_value(const yyjson_val *value) const noexcept;

            /// <summary>
            /// Whether a qualified id is one of the document itself, not of a base.
            /// </summary>
            [[nodiscard]] bool is_own_id(u32 id) const noexcept {
                return id / DOCUMENT_ID_LIMIT + 1 == mSources.size();
            }

            /// <summary>
            /// The level of the document that 'text', a string of the tree or a part of one, is written in: the bits
            /// above its ids (read_id_value). The document's own level for text from elsewhere.
            /// </summary>
            [[nodiscard]] u32 level_of(std::string_view text) const noexcept;

            /// <summary>
            /// The asset path of the document at a level.
            /// </summary>
            [[nodiscard]] std::string_view file_at(u32 level) const noexcept;

            /// <summary>
            /// The asset path of the document itself, "" when unknown.
            /// </summary>
            [[nodiscard]] std::string_view file() const noexcept {
                return mSources.front().file;
            }

            /// <summary>
            /// How many problems were reported.
            /// </summary>
            [[nodiscard]] usize problem_count() const noexcept {
                return mDiagnostics.size();
            }

            /// <summary>
            /// Turns the lines of 'diagnostics' into lines of the text they stand in and names its file, and with
            /// 'merged' the pointers into the merged tree into those of that document. A problem told at the line of
            /// what holds an entry, in a base or before the entry, is told at the entry's. No effect on a document with
            /// no base.
            /// </summary>
            void settle(std::vector<ui_diagnostic> &diagnostics, bool merged) const;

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
            /// that is not a string; each is reported and left out. 'namesAreData' says that the names are the
            /// document's own, an enum's values: `notes` is one like any other then.
            /// </summary>
            [[nodiscard]] std::vector<json_member> members(
              yyjson_val *object,
              std::string_view pointer,
              std::span<const std::string_view> known,
              std::span<const std::string_view> later,
              std::string_view where,
              bool namesAreData = false
            );

            /// <summary>
            /// A string member's text, or nothing after reporting a value of another type.
            /// </summary>
            [[nodiscard]] std::optional<std::string_view> read_string(
              const json_member &member,
              const std::string &pointer
            );

            /// <summary>
            /// A member's number, true or false, or place among 'choices' ("'x' must be A, B or C"); nothing after
            /// reporting another value.
            /// </summary>
            [[nodiscard]] std::optional<f32> read_number(const json_member &member, const std::string &pointer);
            [[nodiscard]] std::optional<bool> read_bool(const json_member &member, const std::string &pointer);
            [[nodiscard]] std::optional<u8> read_choice(
              const json_member &member,
              const std::string &pointer,
              std::span<const std::string_view> choices
            );

        private:
            // The text a line counted through all of them is in.
            [[nodiscard]] const source &source_at(u32 line) const noexcept;
            [[nodiscard]] static u32 line_at(const source &text, usize position) noexcept;

            // Copies and parses 'text' as the next source; the parser's error where it is not JSON.
            [[nodiscard]] yyjson_read_err read_source(std::string_view text, std::string file);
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
