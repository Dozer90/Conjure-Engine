#include "conjure/text/font_document.h"

#include "conjure/core/string_utils.h"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>

// The font document's parser and canonical writer, and the glyph list's parser (font_document.h). A parser reads a
// padded copy of the text with yyjson in situ, so every string, key included, points into that copy, and its line is
// counted at the same offset in the caller's text: the line of a member is the line of its key (core::json keeps no
// positions, which is why conjure_text reads yyjson itself). The checks run over every member, so one parse reports
// every failure of a well-formed text, up to MAX_FONT_DIAGNOSTICS. Counting a line reads the text from its start, so a
// line is counted for a message only: a list of any length is read in one pass.

namespace conjure::text {

    namespace {

        /*-------------------------------------------------------------------*/
        // Names

        constexpr std::array<std::string_view, static_cast<usize>(font_error::COUNT)> FONT_DOCUMENT_ERROR_NAMES = {
            "NONE",
            "FONT_JSON_INVALID",
            "FONT_FORMAT_INVALID",
            "UNSUPPORTED_VERSION",
            "FONT_MEMBER_UNKNOWN",
            "FONT_MEMBER_DUPLICATE",
            "FONT_MEMBER_MISSING",
            "FONT_VALUE_INVALID",
            "FONT_PATH_INVALID",
            "FONT_MODE_NOT_SUPPORTED",
            "FONT_FACE_MISSING",
            "FONT_FACE_INVALID",
            "FONT_LICENCE_INVALID",
            "FONT_RASTERISER_MISMATCH",
            "FONT_RASTERISER_MISSING",
            "FONT_BAKE_FAILED",
        };

        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_MODE_NAMES = {"DYNAMIC", "RASTER", "SDF"};
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_HINTING_NAMES = {"LIGHT", "NONE"};
        constexpr std::array<std::string_view, 1> FONT_DOCUMENT_PREWARM_NAMES = {"CLOSURE"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_ORIGIN_NAMES = {"PROJECT", "LIBRARY", "ENGINE"};

        constexpr std::array<std::string_view, static_cast<usize>(font_face_style::COUNT)> FONT_DOCUMENT_FACE_NAMES = {
            "regular",
            "bold",
            "italic",
            "boldItalic",
        };

        // The asset paths a fallback list may name start with one of these mounts.
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_MOUNTS = {"assets://", "engine://"};
        constexpr usize FONT_DOCUMENT_SHA256_DIGITS = 64;

        constexpr std::array<std::string_view, static_cast<usize>(font_glyph_set::COUNT)> FONT_DOCUMENT_SET_NAMES = {
            "BASIC_LATIN",
            "LATIN_1",
            "LATIN_EXTENDED_A",
            "GREEK",
            "CYRILLIC",
            "GENERAL_PUNCTUATION",
            "CURRENCY",
            "CJK_SYMBOLS",
            "HIRAGANA",
            "KATAKANA",
            "CJK_UNIFIED",
            "HANGUL",
        };

        constexpr std::array<std::string_view, static_cast<usize>(font_licence_type::COUNT)>
          FONT_DOCUMENT_LICENCE_NAMES = {
              "UNDECLARED",
              "OFL-1.1",
              "Apache-2.0",
              "MIT",
              "Ubuntu-font-1.0",
              "CC0-1.0",
              "COMMERCIAL_EMBED",
              "COMMERCIAL_BAKED",
              "COMMERCIAL_DESKTOP",
          };

        constexpr std::array<std::string_view, static_cast<usize>(font_licence_type::COUNT)>
          FONT_DOCUMENT_LICENCE_DISPLAY_NAMES = {
              "Not declared",
              "SIL Open Font License 1.1",
              "Apache License 2.0",
              "MIT License",
              "Ubuntu Font Licence 1.0",
              "CC0 1.0 (public domain)",
              "Commercial: may embed the font",
              "Commercial: may ship baked glyphs only",
              "Commercial: desktop use only",
          };

        // The code points of each glyph set, in font_glyph_set order (doc 19 12.1.2).
        constexpr std::array<code_point_range, 13> FONT_DOCUMENT_SET_RANGES = {{
            {0x0020, 0x007E},   // BASIC_LATIN
            {0x0020, 0x007E},   // LATIN_1, first range
            {0x00A0, 0x00FF},   // LATIN_1, second range
            {0x0100, 0x017F},   // LATIN_EXTENDED_A
            {0x0370, 0x03FF},   // GREEK
            {0x0400, 0x04FF},   // CYRILLIC
            {0x2000, 0x206F},   // GENERAL_PUNCTUATION
            {0x20A0, 0x20CF},   // CURRENCY
            {0x3000, 0x303F},   // CJK_SYMBOLS
            {0x3040, 0x309F},   // HIRAGANA
            {0x30A0, 0x30FF},   // KATAKANA
            {0x4E00, 0x9FFF},   // CJK_UNIFIED
            {0xAC00, 0xD7AF},   // HANGUL
        }};

        // Where each set's ranges start in FONT_DOCUMENT_SET_RANGES, and how many it has.
        struct font_document_set_span {
            usize first = 0;
            usize count = 0;
        };

        constexpr std::array<font_document_set_span, static_cast<usize>(font_glyph_set::COUNT)>
          FONT_DOCUMENT_SET_SPANS = {{
            {0, 1},
            {1, 2},
            {3, 1},
            {4, 1},
            {5, 1},
            {6, 1},
            {7, 1},
            {8, 1},
            {9, 1},
            {10, 1},
            {11, 1},
            {12, 1},
        }};
        static_assert(
          FONT_DOCUMENT_SET_SPANS.back().first + FONT_DOCUMENT_SET_SPANS.back().count ==
            FONT_DOCUMENT_SET_RANGES.size(),
          "every glyph set's ranges must be listed, the last set's ending the table"
        );

        /// <summary>
        /// The index of 'name' in 'names', or names.size().
        /// </summary>
        template <usize Count>
        [[nodiscard]] usize font_document_find_name(
          const std::array<std::string_view, Count> &names,
          std::string_view name
        ) noexcept {
            for (usize index = 0; index < Count; ++index) {
                if (names[index] == name) {
                    return index;
                }
            }
            return Count;
        }

        /// <summary>
        /// "A", "A or B", "A, B or C": the names a value may take, for a diagnostic.
        /// </summary>
        template <usize Count>
        [[nodiscard]] std::string font_document_name_list(const std::array<std::string_view, Count> &names) {
            std::string list = {};
            for (usize index = 0; index < Count; ++index) {
                if (index != 0) {
                    list += index + 1 == Count ? " or " : ", ";
                }
                list += names[index];
            }
            return list;
        }

        /// <summary>
        /// A member name as a JSON pointer token ('~' as "~0", '/' as "~1", RFC 6901).
        /// </summary>
        [[nodiscard]] std::string font_document_pointer_token(std::string_view name) {
            std::string token = {};
            token.reserve(name.size());
            for (const char character : name) {
                if (character == '~') {
                    token += "~0";
                } else if (character == '/') {
                    token += "~1";
                } else {
                    token += character;
                }
            }
            return token;
        }

        /// <summary>
        /// True for a path inside a folder: '/'-separated names, none empty, "." or "..", no '\' or ':', no control
        /// character (NUL included) and no leading '/'.
        /// </summary>
        [[nodiscard]] bool font_document_is_inner_path(std::string_view path) noexcept {
            const bool characters = !path.empty() && path.find_first_of("\\:") == std::string_view::npos &&
              std::none_of(path.begin(), path.end(), [](char character) {
                  return static_cast<u8>(character) < 0x20u;
              });
            if (!characters) {
                return false;
            }
            usize start = 0;
            while (start <= path.size()) {
                const usize end = std::min(path.find('/', start), path.size());
                const std::string_view segment = path.substr(start, end - start);
                if (segment.empty() || segment == "." || segment == "..") {
                    return false;
                }
                start = end + 1;
            }
            return true;
        }

        /// <summary>
        /// True for the asset path of a font document: "assets://" or "engine://", an inner path and ".font.json".
        /// </summary>
        [[nodiscard]] bool font_document_is_document_path(std::string_view path) noexcept {
            for (const std::string_view mount : FONT_DOCUMENT_MOUNTS) {
                if (path.starts_with(mount)) {
                    const std::string_view inner = path.substr(mount.size());
                    const std::string_view name = inner.substr(inner.find_last_of('/') + 1);
                    return font_document_is_inner_path(inner) && name.size() > FONT_DOCUMENT_EXTENSION.size() &&
                      core::str::iends_with(name, FONT_DOCUMENT_EXTENSION);
                }
            }
            return false;
        }

        [[nodiscard]] bool font_document_is_sha256(std::string_view text) noexcept {
            return text.size() == FONT_DOCUMENT_SHA256_DIGITS &&
              std::all_of(text.begin(), text.end(), [](char character) {
                  return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
                    (character >= 'A' && character <= 'F');
              });
        }

        /*-------------------------------------------------------------------*/
        // Reading

        struct font_document_yyjson_deleter {
            void operator()(yyjson_doc *document) const noexcept {
                yyjson_doc_free(document);
            }
        };

        /// <summary>
        /// A member of an object: its name, key and value.
        /// </summary>
        struct font_document_member {
            std::string_view name = {};
            yyjson_val *key = nullptr;
            yyjson_val *value = nullptr;
        };

        /// <summary>
        /// The two kinds of file: what each one's header must say, and how a diagnostic names it.
        /// </summary>
        struct font_document_kind {
            std::string_view noun = {};
            std::string_view format = {};
            u32 version = 0;
        };

        constexpr font_document_kind FONT_DOCUMENT_KIND = {
            .noun = "a font document",
            .format = FONT_DOCUMENT_FORMAT,
            .version = FONT_DOCUMENT_VERSION
        };
        constexpr font_document_kind FONT_DOCUMENT_LIST_KIND = {
            .noun = "a glyph list",
            .format = FONT_GLYPH_LIST_FORMAT,
            .version = FONT_GLYPH_LIST_VERSION
        };

        constexpr std::array<std::string_view, 11> FONT_DOCUMENT_ROOT_MEMBERS = {
            "format", "version", "name", "faces", "licence", "origin", "render", "glyphs", "atlas", "fallback", "notes"
        };
        constexpr std::array<std::string_view, 5> FONT_DOCUMENT_LICENCE_MEMBERS = {
            "type", "file", "copyright", "notice", "noticeFile"
        };
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_ORIGIN_MEMBERS = {"from", "entry", "sha256"};
        constexpr std::array<std::string_view, 6> FONT_DOCUMENT_RENDER_MEMBERS = {
            "mode", "hinting", "subpixelBelowPx", "dynamic", "raster", "sdf"
        };
        constexpr std::array<std::string_view, 1> FONT_DOCUMENT_DYNAMIC_MEMBERS = {"prewarm"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_RASTER_MEMBERS = {"sizes", "scales", "antialias"};
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_SDF_MEMBERS = {"bakeEmPx", "spreadPx"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_GLYPHS_MEMBERS = {"sets", "ranges", "closure"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_ATLAS_MEMBERS = {"pageSize", "paddingPx", "maxPages"};
        constexpr std::array<std::string_view, 5> FONT_DOCUMENT_LIST_MEMBERS = {
            "format", "version", "characters", "sizesPx", "outlinesPx"
        };

        /// <summary>
        /// Reads one document: the text in situ, and the diagnostics it finds.
        /// </summary>
        class font_document_reader {
            private:
                // yyjson's in-situ copy: its strings point into it. Unescaping rewrites a string's own bytes
                // (an escaped "\n" becomes a line feed), so lines are counted in the caller's text instead, at the
                // same offsets.
                const char *mBase = nullptr;
                std::string_view mText = {};
                std::string_view mFile = {};
                std::string_view mNoun = {};
                // The caller's list; a reference because the reader only lives inside one parse call.
                std::vector<font_diagnostic> &mDiagnostics;
                usize mLeftOut = 0;     // failures found after the list was full

            public:
                font_document_reader(
                  const char *base,
                  std::string_view text,
                  std::string_view file,
                  std::string_view noun,
                  std::vector<font_diagnostic> &diagnostics
                ) :
                    mBase(base),
                    mText(text),
                    mFile(file),
                    mNoun(noun),
                    mDiagnostics(diagnostics) {}

            public:
                [[nodiscard]] bool failed() const noexcept {
                    return !mDiagnostics.empty();
                }

                /// <summary>
                /// How many failures were found after the MAX_FONT_DIAGNOSTICS that are reported.
                /// </summary>
                [[nodiscard]] usize left_out() const noexcept {
                    return mLeftOut;
                }

                [[nodiscard]] std::string_view file() const noexcept {
                    return mFile;
                }

                /// <summary>
                /// The 1-based line of a byte position in the text.
                /// </summary>
                [[nodiscard]] u32 line_at(usize position) const noexcept {
                    const std::string_view before = mText.substr(0, std::min(position, mText.size()));
                    return 1u + static_cast<u32>(std::count(before.begin(), before.end(), '\n'));
                }

                /// <summary>
                /// The line of a string value or key (read in situ, so it points into the text), for a message;
                /// 'fallback' for anything else, and once no further message is kept.
                /// </summary>
                [[nodiscard]] u32 line_of(yyjson_val *value, u32 fallback) const noexcept {
                    if (mDiagnostics.size() >= MAX_FONT_DIAGNOSTICS || value == nullptr || !yyjson_is_str(value)) {
                        return fallback;
                    }
                    const char *text = yyjson_get_str(value);
                    if (text < mBase || text > mBase + mText.size()) {
                        return fallback;
                    }
                    return line_at(static_cast<usize>(text - mBase));
                }

                void fail(font_error code, std::string pointer, u32 line, std::string message) {
                    if (mDiagnostics.size() >= MAX_FONT_DIAGNOSTICS) {
                        ++mLeftOut;
                        return;
                    }
                    mDiagnostics.push_back(font_diagnostic{
                      .code = code,
                      .file = std::string(mFile),
                      .pointer = std::move(pointer),
                      .line = line,
                      .message = std::move(message),
                    });
                }

                /// <summary>
                /// The members of an object: ones not among 'known' and duplicates are reported, the rest returned
                /// in text order.
                /// </summary>
                [[nodiscard]] std::vector<font_document_member> members(
                  yyjson_val *object,
                  std::string_view pointer,
                  std::span<const std::string_view> known
                ) {
                    std::vector<font_document_member> found = {};
                    yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
                    yyjson_val *key = nullptr;
                    while ((key = yyjson_obj_iter_next(&iterator)) != nullptr) {
                        yyjson_val *value = yyjson_obj_iter_get_val(key);
                        const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
                        const std::string memberPointer = std::format(
                          "{}/{}",
                          pointer,
                          font_document_pointer_token(name)
                        );
                        if (std::find(known.begin(), known.end(), name) == known.end()) {
                            fail(
                              font_error::FONT_MEMBER_UNKNOWN,
                              memberPointer,
                              line_of(key, 1),
                              std::format("'{}' is not a member of {} here", name, mNoun)
                            );
                            continue;
                        }
                        const auto same = [name](const font_document_member &member) {
                            return member.name == name;
                        };
                        if (std::find_if(found.begin(), found.end(), same) != found.end()) {
                            fail(
                              font_error::FONT_MEMBER_DUPLICATE,
                              memberPointer,
                              line_of(key, 1),
                              std::format("'{}' appears more than once", name)
                            );
                            continue;
                        }
                        found.push_back(font_document_member{.name = name, .key = key, .value = value});
                    }
                    return found;
                }

                /// <summary>
                /// True when the member is an object; reported otherwise.
                /// </summary>
                [[nodiscard]] bool expect_object(const font_document_member &member, const std::string &pointer) {
                    if (yyjson_is_obj(member.value)) {
                        return true;
                    }
                    fail(
                      font_error::FONT_VALUE_INVALID,
                      pointer,
                      line_of(member.key, 1),
                      std::format("'{}' must be an object", member.name)
                    );
                    return false;
                }

                [[nodiscard]] std::optional<std::string> read_string(
                  const font_document_member &member,
                  const std::string &pointer
                ) {
                    if (!yyjson_is_str(member.value)) {
                        fail(
                          font_error::FONT_VALUE_INVALID,
                          pointer,
                          line_of(member.key, 1),
                          std::format("'{}' must be a string", member.name)
                        );
                        return std::nullopt;
                    }
                    return std::string(yyjson_get_str(member.value), yyjson_get_len(member.value));
                }

                [[nodiscard]] std::optional<bool> read_bool(
                  const font_document_member &member,
                  const std::string &pointer
                ) {
                    if (!yyjson_is_bool(member.value)) {
                        fail(
                          font_error::FONT_VALUE_INVALID,
                          pointer,
                          line_of(member.key, 1),
                          std::format("'{}' must be true or false", member.name)
                        );
                        return std::nullopt;
                    }
                    return yyjson_get_bool(member.value);
                }

                /// <summary>
                /// A whole number from 'minimum' to 'maximum'.
                /// </summary>
                [[nodiscard]] std::optional<u32> read_integer(
                  const font_document_member &member,
                  const std::string &pointer,
                  u32 minimum,
                  u32 maximum
                ) {
                    const bool inRange = yyjson_is_uint(member.value) && yyjson_get_uint(member.value) >= minimum &&
                      yyjson_get_uint(member.value) <= maximum;
                    if (!inRange) {
                        fail(
                          font_error::FONT_VALUE_INVALID,
                          pointer,
                          line_of(member.key, 1),
                          std::format("'{}' must be a whole number from {} to {}", member.name, minimum, maximum)
                        );
                        return std::nullopt;
                    }
                    return static_cast<u32>(yyjson_get_uint(member.value));
                }

                /// <summary>
                /// An array of positive numbers, of one at least unless it 'mayBeEmpty', and of MAX_FONT_SIZE_COUNT at
                /// most.
                /// </summary>
                [[nodiscard]] std::optional<std::vector<f64>> read_positive_numbers(
                  const font_document_member &member,
                  const std::string &pointer,
                  bool mayBeEmpty
                ) {
                    std::vector<f64> numbers = {};
                    if (yyjson_arr_size(member.value) > MAX_FONT_SIZE_COUNT) {
                        fail(
                          font_error::FONT_VALUE_INVALID,
                          pointer,
                          line_of(member.key, 1),
                          std::format("'{}' holds more than {} numbers", member.name, MAX_FONT_SIZE_COUNT)
                        );
                        return std::nullopt;
                    }
                    bool valid = yyjson_is_arr(member.value) && (mayBeEmpty || yyjson_arr_size(member.value) != 0);
                    if (valid) {
                        yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
                        yyjson_val *item = nullptr;
                        while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                            if (!yyjson_is_num(item) || !(yyjson_get_num(item) > 0.0)) {
                                valid = false;
                                break;
                            }
                            numbers.push_back(yyjson_get_num(item));
                        }
                    }
                    if (!valid) {
                        fail(
                          font_error::FONT_VALUE_INVALID,
                          pointer,
                          line_of(member.key, 1),
                          std::format(
                            "'{}' must be a {}list of positive numbers",
                            member.name,
                            mayBeEmpty ? "" : "non-empty "
                          )
                        );
                        return std::nullopt;
                    }
                    return numbers;
                }

                /// <summary>
                /// A name from 'names', as its index.
                /// </summary>
                template <usize Count>
                [[nodiscard]] std::optional<usize> read_name(
                  const font_document_member &member,
                  const std::string &pointer,
                  const std::array<std::string_view, Count> &names
                ) {
                    usize index = Count;
                    if (yyjson_is_str(member.value)) {
                        index = font_document_find_name(
                          names,
                          std::string_view(yyjson_get_str(member.value), yyjson_get_len(member.value))
                        );
                    }
                    if (index == Count) {
                        fail(
                          font_error::FONT_VALUE_INVALID,
                          pointer,
                          line_of(member.key, 1),
                          std::format("'{}' must be {}", member.name, font_document_name_list(names))
                        );
                        return std::nullopt;
                    }
                    return index;
                }

                /// <summary>
                /// A file path relative to the document, inside its folder (font_document_is_inner_path).
                /// </summary>
                [[nodiscard]] std::optional<std::string> read_path(
                  const font_document_member &member,
                  const std::string &pointer
                ) {
                    std::optional<std::string> path = read_string(member, pointer);
                    if (path.has_value() && !check_path(*path, pointer, member.value)) {
                        return std::nullopt;
                    }
                    return path;
                }

                /// <summary>
                /// True when 'path' is inside the document's folder; reported at the line of 'text', the string that
                /// holds it, otherwise.
                /// </summary>
                [[nodiscard]] bool check_path(std::string_view path, const std::string &pointer, yyjson_val *text) {
                    if (font_document_is_inner_path(path)) {
                        return true;
                    }
                    fail(
                      font_error::FONT_PATH_INVALID,
                      pointer,
                      line_of(text, 1),
                      std::format(
                        "'{}' must name a file inside the document's folder: a relative path of '/'-separated "
                        "names, without '..', '.', '\\', ':' or control characters",
                        path
                      )
                    );
                    return false;
                }

                /// <summary>
                /// True when the member is an array; reported otherwise, 'expected' saying what it must be.
                /// </summary>
                [[nodiscard]] bool expect_array(
                  const font_document_member &member,
                  const std::string &pointer,
                  std::string_view expected
                ) {
                    if (yyjson_is_arr(member.value)) {
                        return true;
                    }
                    fail(
                      font_error::FONT_VALUE_INVALID,
                      pointer,
                      line_of(member.key, 1),
                      std::format("'{}' must be {}", member.name, expected)
                    );
                    return false;
                }
        };

        /// <summary>
        /// True for a whole number that is a code point. JSON's numbers are wider, so a value passes here before it is
        /// narrowed.
        /// </summary>
        [[nodiscard]] bool font_document_is_code_point(yyjson_val *value) noexcept {
            return value != nullptr && yyjson_is_uint(value) && yyjson_get_uint(value) <= MAX_FONT_CODE_POINT;
        }

        [[nodiscard]] const font_document_member *font_document_find(
          const std::vector<font_document_member> &members,
          std::string_view name
        ) noexcept {
            for (const font_document_member &member : members) {
                if (member.name == name) {
                    return &member;
                }
            }
            return nullptr;
        }

        [[nodiscard]] std::string font_document_child(std::string_view pointer, std::string_view name) {
            return std::format("{}/{}", pointer, name);
        }

        /*-------------------------------------------------------------------*/
        // The members

        [[nodiscard]] std::optional<font_faces> font_document_read_faces(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/faces";
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_faces faces = {};
            bool named = false;
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_FACE_NAMES)) {
                std::optional<std::string> path = reader.read_path(child, font_document_child(pointer, child.name));
                if (child.name == to_string(font_face_style::REGULAR)) {
                    named = true;
                    faces.regular = std::move(path).value_or(std::string());
                } else if (child.name == to_string(font_face_style::BOLD)) {
                    faces.bold = std::move(path);
                } else if (child.name == to_string(font_face_style::ITALIC)) {
                    faces.italic = std::move(path);
                } else {
                    faces.boldItalic = std::move(path);
                }
            }
            if (!named) {
                reader.fail(
                  font_error::FONT_MEMBER_MISSING,
                  font_document_child(pointer, "regular"),
                  reader.line_of(member.key, 1),
                  "'faces' must name the 'regular' face"
                );
            }
            return faces;
        }

        [[nodiscard]] std::optional<font_licence> font_document_read_licence(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/licence";
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_licence licence = {};
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_LICENCE_MEMBERS)) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "type") {
                    const std::optional<usize> type =
                      reader.read_name(child, childPointer, FONT_DOCUMENT_LICENCE_NAMES);
                    if (type.has_value()) {
                        licence.type = static_cast<font_licence_type>(*type);
                    }
                } else if (child.name == "file") {
                    licence.file = reader.read_path(child, childPointer);
                } else if (child.name == "copyright") {
                    licence.copyright = reader.read_string(child, childPointer);
                    const bool lineBreak = licence.copyright.has_value() &&
                      licence.copyright->find_first_of("\r\n") != std::string::npos;
                    if (lineBreak) {
                        reader.fail(
                          font_error::FONT_VALUE_INVALID,
                          childPointer,
                          reader.line_of(child.key, 1),
                          "'copyright' must be one line"
                        );
                    }
                } else if (child.name == "notice") {
                    licence.notice = reader.read_string(child, childPointer);
                } else {
                    licence.noticeFile = reader.read_path(child, childPointer);
                }
            }
            return licence;
        }

        /// <summary>
        /// `origin.sha256`: an object whose members are the files' paths, each with its SHA-256.
        /// </summary>
        [[nodiscard]] std::vector<font_origin_file> font_document_read_origin_files(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            std::vector<font_origin_file> files = {};
            std::set<std::string_view> paths = {};
            yyjson_obj_iter iterator = yyjson_obj_iter_with(member.value);
            yyjson_val *key = nullptr;
            while ((key = yyjson_obj_iter_next(&iterator)) != nullptr) {
                const std::string_view path(yyjson_get_str(key), yyjson_get_len(key));
                const std::string filePointer = font_document_child(pointer, font_document_pointer_token(path));
                if (!reader.check_path(path, filePointer, key)) {
                    continue;
                }
                if (!paths.insert(path).second) {
                    reader.fail(
                      font_error::FONT_MEMBER_DUPLICATE,
                      filePointer,
                      reader.line_of(key, 1),
                      std::format("'{}' appears more than once", path)
                    );
                    continue;
                }
                const std::optional<std::string> digest = reader.read_string(
                  font_document_member{.name = path, .key = key, .value = yyjson_obj_iter_get_val(key)},
                  filePointer
                );
                if (digest.has_value() && !font_document_is_sha256(*digest)) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      filePointer,
                      reader.line_of(key, 1),
                      std::format("the SHA-256 of '{}' must be 64 hexadecimal digits", path)
                    );
                }
                files.push_back(font_origin_file{.path = std::string(path), .sha256 = digest.value_or(std::string())});
            }
            return files;
        }

        [[nodiscard]] std::optional<font_origin> font_document_read_origin(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/origin";
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            const std::vector<font_document_member> members =
              reader.members(member.value, pointer, FONT_DOCUMENT_ORIGIN_MEMBERS);
            const font_document_member *from = font_document_find(members, "from");
            std::optional<usize> source = {};
            if (from != nullptr) {
                source = reader.read_name(*from, font_document_child(pointer, "from"), FONT_DOCUMENT_ORIGIN_NAMES);
            } else {
                reader.fail(
                  font_error::FONT_MEMBER_MISSING,
                  font_document_child(pointer, "from"),
                  reader.line_of(member.key, 1),
                  std::format("'origin' must say 'from': {}", font_document_name_list(FONT_DOCUMENT_ORIGIN_NAMES))
                );
            }

            font_origin origin = {};
            if (source.has_value()) {
                origin.from = static_cast<font_origin_source>(*source);
            }
            // Whether an entry belongs here depends on a 'from' that could be read; what kind of value it is does not.
            const bool library = origin.from == font_origin_source::LIBRARY;
            const std::string entryPointer = font_document_child(pointer, "entry");
            const font_document_member *entry = font_document_find(members, "entry");
            if (entry != nullptr) {
                origin.entry = reader.read_string(*entry, entryPointer);
                const bool valid = library && origin.entry != std::string();
                if (source.has_value() && origin.entry.has_value() && !valid) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      entryPointer,
                      reader.line_of(entry->key, 1),
                      "'entry' must be the name of a font library entry, and 'from' must then be LIBRARY"
                    );
                }
            } else if (source.has_value() && library) {
                reader.fail(
                  font_error::FONT_MEMBER_MISSING,
                  entryPointer,
                  reader.line_of(member.key, 1),
                  "an 'origin' from the LIBRARY must name its 'entry'"
                );
            }
            const font_document_member *files = font_document_find(members, "sha256");
            if (files != nullptr) {
                const std::string filesPointer = font_document_child(pointer, "sha256");
                if (reader.expect_object(*files, filesPointer)) {
                    origin.sha256 = font_document_read_origin_files(reader, *files, filesPointer);
                }
            }
            if (!source.has_value()) {
                return std::nullopt;
            }
            return origin;
        }

        [[nodiscard]] std::optional<font_dynamic_settings> font_document_read_dynamic(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_dynamic_settings dynamic = {};
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_DYNAMIC_MEMBERS)) {
                const std::optional<usize> prewarm =
                  reader.read_name(child, font_document_child(pointer, child.name), FONT_DOCUMENT_PREWARM_NAMES);
                if (prewarm.has_value()) {
                    dynamic.prewarm = static_cast<font_prewarm>(*prewarm);
                }
            }
            return dynamic;
        }

        [[nodiscard]] std::optional<font_raster_settings> font_document_read_raster(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_raster_settings raster = {};
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_RASTER_MEMBERS)) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "sizes") {
                    const bool automatic = yyjson_is_str(child.value) &&
                      std::string_view(yyjson_get_str(child.value), yyjson_get_len(child.value)) == "AUTO";
                    if (automatic) {
                        raster.sizes = font_raster_sizes{};
                        continue;
                    }
                    if (!yyjson_is_arr(child.value)) {
                        reader.fail(
                          font_error::FONT_VALUE_INVALID,
                          childPointer,
                          reader.line_of(child.key, 1),
                          "'sizes' must be \"AUTO\" or a non-empty list of positive pixel sizes"
                        );
                        continue;
                    }
                    std::optional<std::vector<f64>> pixels = reader.read_positive_numbers(child, childPointer, false);
                    if (pixels.has_value()) {
                        raster.sizes = font_raster_sizes{.automatic = false, .pixels = std::move(*pixels)};
                    }
                } else if (child.name == "scales") {
                    raster.scales = reader.read_positive_numbers(child, childPointer, false);
                } else {
                    raster.antialias = reader.read_bool(child, childPointer);
                }
            }
            return raster;
        }

        [[nodiscard]] std::optional<font_sdf_settings> font_document_read_sdf(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_sdf_settings sdf = {};
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_SDF_MEMBERS)) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "bakeEmPx") {
                    sdf.bakeEmPx = reader.read_integer(child, childPointer, 1, MAX_SDF_BAKE_EM_PX);
                } else {
                    sdf.spreadPx = reader.read_integer(child, childPointer, MIN_SDF_SPREAD_PX, MAX_SDF_SPREAD_PX);
                }
            }
            return sdf;
        }

        [[nodiscard]] std::optional<font_render_mode> font_document_read_mode(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            if (yyjson_is_str(member.value)) {
                const std::string_view name(yyjson_get_str(member.value), yyjson_get_len(member.value));
                const u32 line = reader.line_of(member.value, reader.line_of(member.key, 1));
                const usize mode = font_document_find_name(FONT_DOCUMENT_MODE_NAMES, name);
                if (mode < FONT_DOCUMENT_MODE_NAMES.size()) {
                    return static_cast<font_render_mode>(mode);
                }
                if (name == "MSDF") {
                    reader.fail(
                      font_error::FONT_MODE_NOT_SUPPORTED,
                      pointer,
                      line,
                      "render mode MSDF is a reserved name with no renderer yet. Use SDF"
                    );
                    return std::nullopt;
                }
            }
            reader.fail(
              font_error::FONT_VALUE_INVALID,
              pointer,
              reader.line_of(member.key, 1),
              std::format("'mode' must be {}", font_document_name_list(FONT_DOCUMENT_MODE_NAMES))
            );
            return std::nullopt;
        }

        [[nodiscard]] std::optional<font_render_settings> font_document_read_render(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/render";
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_render_settings render = {};
            u32 hintingLine = 1;
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_RENDER_MEMBERS)) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "mode") {
                    render.mode = font_document_read_mode(reader, child, childPointer);
                } else if (child.name == "hinting") {
                    hintingLine = reader.line_of(child.key, 1);
                    const std::optional<usize> hinting =
                      reader.read_name(child, childPointer, FONT_DOCUMENT_HINTING_NAMES);
                    if (hinting.has_value()) {
                        render.hinting = static_cast<font_hinting>(*hinting);
                    }
                } else if (child.name == "subpixelBelowPx") {
                    render.subpixelBelowPx = reader.read_integer(child, childPointer, 0, MAX_SUBPIXEL_BELOW_PX);
                } else if (child.name == "dynamic") {
                    render.dynamic = font_document_read_dynamic(reader, child, childPointer);
                } else if (child.name == "raster") {
                    render.raster = font_document_read_raster(reader, child, childPointer);
                } else {
                    render.sdf = font_document_read_sdf(reader, child, childPointer);
                }
            }
            // A distance field is drawn at every size, so there is no pixel grid to snap its outlines to.
            if (render.mode == font_render_mode::SDF && render.hinting == font_hinting::LIGHT) {
                reader.fail(
                  font_error::FONT_VALUE_INVALID,
                  font_document_child(pointer, "hinting"),
                  hintingLine,
                  "an SDF family is baked without hinting: leave 'hinting' out or set it to NONE"
                );
            }
            return render;
        }

        [[nodiscard]] std::optional<std::vector<font_glyph_set>> font_document_read_sets(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            if (!reader.expect_array(member, pointer, "a list of glyph set names")) {
                return std::nullopt;
            }
            std::vector<font_glyph_set> sets = {};
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string itemPointer = std::format("{}/{}", pointer, index);
                ++index;
                usize set = FONT_DOCUMENT_SET_NAMES.size();
                if (yyjson_is_str(item)) {
                    set = font_document_find_name(
                      FONT_DOCUMENT_SET_NAMES,
                      std::string_view(yyjson_get_str(item), yyjson_get_len(item))
                    );
                }
                if (set == FONT_DOCUMENT_SET_NAMES.size()) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      itemPointer,
                      reader.line_of(item, reader.line_of(member.key, 1)),
                      std::format("a glyph set must be {}", font_document_name_list(FONT_DOCUMENT_SET_NAMES))
                    );
                    continue;
                }
                const font_glyph_set named = static_cast<font_glyph_set>(set);
                if (std::find(sets.begin(), sets.end(), named) != sets.end()) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      itemPointer,
                      reader.line_of(item, reader.line_of(member.key, 1)),
                      std::format("glyph set {} is listed twice", FONT_DOCUMENT_SET_NAMES[set])
                    );
                    continue;
                }
                sets.push_back(named);
            }
            return sets;
        }

        [[nodiscard]] std::optional<std::vector<code_point_range>> font_document_read_ranges(
          font_document_reader &reader,
          const font_document_member &member,
          const std::string &pointer
        ) {
            if (!reader.expect_array(member, pointer, "a list of [first, last] code point pairs")) {
                return std::nullopt;
            }
            std::vector<code_point_range> ranges = {};
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string itemPointer = std::format("{}/{}", pointer, index);
                ++index;
                const bool pair = yyjson_is_arr(item) && yyjson_arr_size(item) == 2;
                yyjson_val *first = pair ? yyjson_arr_get(item, 0) : nullptr;
                yyjson_val *last = pair ? yyjson_arr_get(item, 1) : nullptr;
                const bool valid = font_document_is_code_point(first) && font_document_is_code_point(last) &&
                  yyjson_get_uint(first) <= yyjson_get_uint(last);
                if (!valid) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      itemPointer,
                      reader.line_of(member.key, 1),
                      std::format(
                        "a range must be [first, last]: two code points from 0 to {}, the first no larger",
                        MAX_FONT_CODE_POINT
                      )
                    );
                    continue;
                }
                ranges.push_back(code_point_range{
                  .first = static_cast<char32_t>(yyjson_get_uint(first)),
                  .last = static_cast<char32_t>(yyjson_get_uint(last)),
                });
            }
            return ranges;
        }

        [[nodiscard]] std::optional<font_glyphs> font_document_read_glyphs(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/glyphs";
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_glyphs glyphs = {};
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_GLYPHS_MEMBERS)) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "sets") {
                    glyphs.sets = font_document_read_sets(reader, child, childPointer);
                } else if (child.name == "ranges") {
                    glyphs.ranges = font_document_read_ranges(reader, child, childPointer);
                } else if (is_engine_font_document(reader.file())) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      childPointer,
                      reader.line_of(child.key, 1),
                      "an engine font document has no glyph list, so it may not hold 'closure'"
                    );
                } else {
                    glyphs.closure = reader.read_bool(child, childPointer);
                }
            }
            return glyphs;
        }

        [[nodiscard]] std::optional<std::vector<std::string>> font_document_read_fallback(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/fallback";
            if (!reader.expect_array(member, pointer, "a list of font document paths")) {
                return std::nullopt;
            }
            std::vector<std::string> paths = {};
            std::set<std::string_view> listed = {};
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string itemPointer = std::format("{}/{}", pointer, index);
                ++index;
                if (!yyjson_is_str(item)) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      itemPointer,
                      reader.line_of(item, reader.line_of(member.key, 1)),
                      "a fallback must be the path of a font document"
                    );
                    continue;
                }
                const std::string_view path(yyjson_get_str(item), yyjson_get_len(item));
                if (!font_document_is_document_path(path)) {
                    reader.fail(
                      font_error::FONT_PATH_INVALID,
                      itemPointer,
                      reader.line_of(item, reader.line_of(member.key, 1)),
                      std::format(
                        "'{}' must be the path of a font document: assets:// or engine://, then a file ending in {}",
                        path,
                        FONT_DOCUMENT_EXTENSION
                      )
                    );
                    continue;
                }
                if (path == reader.file()) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      itemPointer,
                      reader.line_of(item, reader.line_of(member.key, 1)),
                      "a font document cannot be its own fallback"
                    );
                    continue;
                }
                if (!listed.insert(path).second) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      itemPointer,
                      reader.line_of(item, reader.line_of(member.key, 1)),
                      std::format("fallback '{}' is listed twice", path)
                    );
                    continue;
                }
                paths.emplace_back(path);
            }
            return paths;
        }

        [[nodiscard]] std::optional<font_atlas> font_document_read_atlas(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/atlas";
            if (!reader.expect_object(member, pointer)) {
                return std::nullopt;
            }
            font_atlas atlas = {};
            for (const font_document_member &child :
                 reader.members(member.value, pointer, FONT_DOCUMENT_ATLAS_MEMBERS)) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "pageSize") {
                    atlas.pageSize = reader.read_integer(child, childPointer, MIN_ATLAS_PAGE_SIZE, MAX_ATLAS_PAGE_SIZE);
                    if (atlas.pageSize.has_value() && (*atlas.pageSize & (*atlas.pageSize - 1u)) != 0) {
                        reader.fail(
                          font_error::FONT_VALUE_INVALID,
                          childPointer,
                          reader.line_of(child.key, 1),
                          std::format("'pageSize' must be a power of two; {} is not", *atlas.pageSize)
                        );
                        atlas.pageSize.reset();
                    }
                } else if (child.name == "paddingPx") {
                    atlas.paddingPx = reader.read_integer(child, childPointer, 0, MAX_ATLAS_PADDING_PX);
                } else {
                    atlas.maxPages = reader.read_integer(child, childPointer, 1, 0xFFFFFFFFu);
                }
            }
            return atlas;
        }

        /// <summary>
        /// The first member of an object named 'name' (before the strict walk, which reports repeats).
        /// </summary>
        [[nodiscard]] font_document_member font_document_raw_member(yyjson_val *object, std::string_view name) {
            yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
            yyjson_val *key = nullptr;
            while ((key = yyjson_obj_iter_next(&iterator)) != nullptr) {
                if (std::string_view(yyjson_get_str(key), yyjson_get_len(key)) == name) {
                    return font_document_member{.name = name, .key = key, .value = yyjson_obj_iter_get_val(key)};
                }
            }
            return {};
        }

        /// <summary>
        /// Checks "format" and "version" before anything else, since a newer version may hold members this build
        /// does not know; false when the rest of the document must not be read.
        /// </summary>
        [[nodiscard]] bool font_document_read_header(
          font_document_reader &reader,
          yyjson_val *root,
          const font_document_kind &kind
        ) {
            if (!yyjson_is_obj(root)) {
                reader.fail(
                  font_error::FONT_VALUE_INVALID,
                  "",
                  1,
                  std::format("{} must be a JSON object", kind.noun)
                );
                return false;
            }
            const font_document_member format = font_document_raw_member(root, "format");
            const bool formatValid = format.value != nullptr && yyjson_is_str(format.value) &&
              std::string_view(yyjson_get_str(format.value), yyjson_get_len(format.value)) == kind.format;
            if (!formatValid) {
                reader.fail(
                  font_error::FONT_FORMAT_INVALID,
                  "/format",
                  reader.line_of(format.key, 1),
                  std::format("{}'s \"format\" must be \"{}\"", kind.noun, kind.format)
                );
                return false;
            }
            const font_document_member version = font_document_raw_member(root, "version");
            if (version.value == nullptr) {
                reader.fail(
                  font_error::FONT_MEMBER_MISSING,
                  "/version",
                  1,
                  std::format("{} needs a \"version\"", kind.noun)
                );
                return false;
            }
            const u32 line = reader.line_of(version.key, 1);
            if (!yyjson_is_uint(version.value) || yyjson_get_uint(version.value) == 0) {
                reader.fail(
                  font_error::FONT_VALUE_INVALID,
                  "/version",
                  line,
                  "'version' must be a whole number from 1"
                );
                return false;
            }
            if (yyjson_get_uint(version.value) > kind.version) {
                reader.fail(
                  font_error::UNSUPPORTED_VERSION,
                  "/version",
                  line,
                  std::format(
                    "version {} is newer than this engine reads ({})",
                    yyjson_get_uint(version.value),
                    kind.version
                  )
                );
                return false;
            }
            return true;
        }

        [[nodiscard]] font_document font_document_read(font_document_reader &reader, yyjson_val *root) {
            font_document document = {};
            if (!font_document_read_header(reader, root, FONT_DOCUMENT_KIND)) {
                return document;
            }
            const std::vector<font_document_member> members = reader.members(root, "", FONT_DOCUMENT_ROOT_MEMBERS);
            if (font_document_find(members, "faces") == nullptr) {
                reader.fail(font_error::FONT_MEMBER_MISSING, "/faces", 1, "a font document needs \"faces\"");
            }
            for (const font_document_member &member : members) {
                if (member.name == "name") {
                    document.name = reader.read_string(member, "/name");
                    if (document.name.has_value() && document.name->empty()) {
                        reader.fail(
                          font_error::FONT_VALUE_INVALID,
                          "/name",
                          reader.line_of(member.key, 1),
                          "'name' must not be empty; leave it out to use the font's own family name"
                        );
                    }
                } else if (member.name == "faces") {
                    std::optional<font_faces> faces = font_document_read_faces(reader, member);
                    if (faces.has_value()) {
                        document.faces = std::move(*faces);
                    }
                } else if (member.name == "licence") {
                    document.licence = font_document_read_licence(reader, member);
                } else if (member.name == "origin") {
                    document.origin = font_document_read_origin(reader, member);
                } else if (member.name == "render") {
                    document.render = font_document_read_render(reader, member);
                } else if (member.name == "glyphs") {
                    document.glyphs = font_document_read_glyphs(reader, member);
                } else if (member.name == "atlas") {
                    document.atlas = font_document_read_atlas(reader, member);
                } else if (member.name == "fallback") {
                    document.fallback = font_document_read_fallback(reader, member);
                } else if (member.name == "notes") {
                    document.notes = reader.read_string(member, "/notes");
                }
            }
            return document;
        }

        /*-------------------------------------------------------------------*/
        // The glyph list

        /// <summary>
        /// `characters`: ascending code points, each once. The first failure stands for the list: a tool writes it.
        /// </summary>
        [[nodiscard]] std::vector<char32_t> font_document_read_characters(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = "/characters";
            std::vector<char32_t> characters = {};
            if (!reader.expect_array(member, pointer, "a list of code points")) {
                return characters;
            }
            characters.reserve(yyjson_arr_size(member.value));
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const bool valid = font_document_is_code_point(item) &&
                  (characters.empty() || yyjson_get_uint(item) > static_cast<u64>(characters.back()));
                if (!valid) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      std::format("{}/{}", pointer, characters.size()),
                      reader.line_of(member.key, 1),
                      std::format(
                        "'characters' must be code points from 0 to {} in ascending order, each once",
                        MAX_FONT_CODE_POINT
                      )
                    );
                    return characters;
                }
                characters.push_back(static_cast<char32_t>(yyjson_get_uint(item)));
            }
            return characters;
        }

        [[nodiscard]] std::vector<f64> font_document_read_pixels(
          font_document_reader &reader,
          const font_document_member &member
        ) {
            const std::string pointer = font_document_child("", member.name);
            // A family drawn without outlines has no outline widths, and a tool writes the empty list.
            std::vector<f64> pixels = reader.read_positive_numbers(member, pointer, true).value_or(std::vector<f64>{});
            if (std::adjacent_find(pixels.begin(), pixels.end(), std::greater_equal<f64>{}) != pixels.end()) {
                reader.fail(
                  font_error::FONT_VALUE_INVALID,
                  pointer,
                  reader.line_of(member.key, 1),
                  std::format("'{}' must be in ascending order, each once", member.name)
                );
            }
            return pixels;
        }

        [[nodiscard]] font_glyph_list font_document_read_list(font_document_reader &reader, yyjson_val *root) {
            font_glyph_list list = {};
            if (!font_document_read_header(reader, root, FONT_DOCUMENT_LIST_KIND)) {
                return list;
            }
            const std::vector<font_document_member> members = reader.members(root, "", FONT_DOCUMENT_LIST_MEMBERS);
            if (font_document_find(members, "characters") == nullptr) {
                reader.fail(
                  font_error::FONT_MEMBER_MISSING,
                  "/characters",
                  1,
                  "a glyph list needs its \"characters\""
                );
            }
            for (const font_document_member &member : members) {
                if (member.name == "characters") {
                    list.characters = font_document_read_characters(reader, member);
                } else if (member.name == "sizesPx") {
                    list.sizesPx = font_document_read_pixels(reader, member);
                } else if (member.name == "outlinesPx") {
                    list.outlinesPx = font_document_read_pixels(reader, member);
                }
            }
            return list;
        }

        /// <summary>
        /// Reads a text with 'readRoot', which reports what it finds, and turns the diagnostics into the error.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] core::result<ValueType> font_document_parse(
          std::string_view text,
          std::string_view file,
          const font_document_kind &kind,
          std::vector<font_diagnostic> &outDiagnostics,
          ValueType (*readRoot)(font_document_reader &, yyjson_val *)
        ) {
            outDiagnostics.clear();

            // yyjson reads in situ from a padded copy, so keys keep their place in the text.
            std::vector<char> buffer(text.size() + YYJSON_PADDING_SIZE, '\0');
            std::copy(text.begin(), text.end(), buffer.begin());
            font_document_reader reader(buffer.data(), text, file, kind.noun, outDiagnostics);

            yyjson_read_err readError = {};
            const std::unique_ptr<yyjson_doc, font_document_yyjson_deleter> json(
              yyjson_read_opts(buffer.data(), text.size(), YYJSON_READ_INSITU, nullptr, &readError)
            );
            ValueType value = {};
            if (json == nullptr) {
                reader.fail(
                  font_error::FONT_JSON_INVALID,
                  "",
                  reader.line_at(readError.pos),
                  std::format(
                    "the file is not valid JSON: {}",
                    readError.msg != nullptr ? readError.msg : "unknown error"
                  )
                );
            } else {
                value = readRoot(reader, yyjson_doc_get_root(json.get()));
            }

            if (!reader.failed()) {
                return value;
            }
            // Checks run root members first, then each object's members; the report reads in line order, so the
            // error's code is the first failure in the file. Failures on one line keep the order they were checked in.
            std::stable_sort(
              outDiagnostics.begin(),
              outDiagnostics.end(),
              [](const font_diagnostic &left, const font_diagnostic &right) { return left.line < right.line; }
            );
            if (reader.left_out() != 0) {
                outDiagnostics.push_back(font_diagnostic{
                  .code = font_error::NONE,
                  .file = std::string(file),
                  .line = outDiagnostics.back().line,
                  .message = std::format("failures found after these, not listed: {}", reader.left_out()),
                });
            }
            std::string message = {};
            for (const font_diagnostic &diagnostic : outDiagnostics) {
                if (!message.empty()) {
                    message += '\n';
                }
                message += format_diagnostic(diagnostic);
            }
            return core::make_error(outDiagnostics.front().code, message);
        }

        /*-------------------------------------------------------------------*/
        // Writing

        /// <summary>
        /// The canonical layout: objects one member per line, two spaces per level.
        /// </summary>
        class font_document_writer {
            private:
                std::string mText = {};
                std::vector<bool> mHasMembers = {};     // one per open object

            public:
                [[nodiscard]] std::string finish() {
                    mText += '\n';
                    return std::move(mText);
                }

                void begin_root() {
                    mText += '{';
                    mHasMembers.push_back(false);
                }

                void begin_object(std::string_view name) {
                    key(name);
                    mText += '{';
                    mHasMembers.push_back(false);
                }

                void end_object() {
                    const bool hadMembers = mHasMembers.back();
                    mHasMembers.pop_back();
                    if (hadMembers) {
                        mText += '\n';
                        indent();
                    }
                    mText += '}';
                }

                void string(std::string_view name, std::string_view value) {
                    key(name);
                    quoted(value);
                }

                void integer(std::string_view name, u64 value) {
                    key(name);
                    mText += std::to_string(value);
                }

                void boolean(std::string_view name, bool value) {
                    key(name);
                    mText += value ? "true" : "false";
                }

                void numbers(std::string_view name, std::span<const f64> values) {
                    key(name);
                    mText += '[';
                    for (usize index = 0; index < values.size(); ++index) {
                        if (index != 0) {
                            mText += ", ";
                        }
                        number(values[index]);
                    }
                    mText += ']';
                }

                void ranges(std::string_view name, std::span<const code_point_range> values) {
                    key(name);
                    mText += '[';
                    for (usize index = 0; index < values.size(); ++index) {
                        mText += std::format(
                          "{}[{}, {}]",
                          index != 0 ? ", " : "",
                          static_cast<u32>(values[index].first),
                          static_cast<u32>(values[index].last)
                        );
                    }
                    mText += ']';
                }

                void names(std::string_view name, std::span<const std::string_view> values) {
                    key(name);
                    mText += '[';
                    for (usize index = 0; index < values.size(); ++index) {
                        if (index != 0) {
                            mText += ", ";
                        }
                        quoted(values[index]);
                    }
                    mText += ']';
                }

            private:
                void indent() {
                    mText.append(mHasMembers.size() * 2, ' ');
                }

                void key(std::string_view name) {
                    mText += mHasMembers.back() ? ",\n" : "\n";
                    mHasMembers.back() = true;
                    indent();
                    quoted(name);
                    mText += ": ";
                }

                void number(f64 value) {
                    // The shortest text that reads back as the same double.
                    std::array<char, 32> buffer = {};
                    const std::to_chars_result written =
                      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
                    mText.append(buffer.data(), written.ptr);
                }

                void quoted(std::string_view value) {
                    mText += '"';
                    for (const char character : value) {
                        const u8 byte = static_cast<u8>(character);
                        if (character == '"') {
                            mText += "\\\"";
                        } else if (character == '\\') {
                            mText += "\\\\";
                        } else if (character == '\n') {
                            mText += "\\n";
                        } else if (character == '\r') {
                            mText += "\\r";
                        } else if (character == '\t') {
                            mText += "\\t";
                        } else if (byte < 0x20) {
                            mText += std::format("\\u{:04x}", byte);
                        } else {
                            mText += character;
                        }
                    }
                    mText += '"';
                }
        };
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Names

    std::string_view font_error_name(font_error code) noexcept {
        const usize index = static_cast<usize>(code);
        return index < FONT_DOCUMENT_ERROR_NAMES.size() ? FONT_DOCUMENT_ERROR_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_render_mode mode) noexcept {
        const usize index = static_cast<usize>(mode);
        return index < FONT_DOCUMENT_MODE_NAMES.size() ? FONT_DOCUMENT_MODE_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_hinting hinting) noexcept {
        const usize index = static_cast<usize>(hinting);
        return index < FONT_DOCUMENT_HINTING_NAMES.size() ? FONT_DOCUMENT_HINTING_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_glyph_set set) noexcept {
        const usize index = static_cast<usize>(set);
        return index < FONT_DOCUMENT_SET_NAMES.size() ? FONT_DOCUMENT_SET_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_licence_type type) noexcept {
        const usize index = static_cast<usize>(type);
        return index < FONT_DOCUMENT_LICENCE_NAMES.size() ? FONT_DOCUMENT_LICENCE_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_face_style style) noexcept {
        const usize index = static_cast<usize>(style);
        return index < FONT_DOCUMENT_FACE_NAMES.size() ? FONT_DOCUMENT_FACE_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_prewarm prewarm) noexcept {
        const usize index = static_cast<usize>(prewarm);
        return index < FONT_DOCUMENT_PREWARM_NAMES.size() ? FONT_DOCUMENT_PREWARM_NAMES[index] : std::string_view{};
    }

    std::string_view to_string(font_origin_source source) noexcept {
        const usize index = static_cast<usize>(source);
        return index < FONT_DOCUMENT_ORIGIN_NAMES.size() ? FONT_DOCUMENT_ORIGIN_NAMES[index] : std::string_view{};
    }

    std::string_view display_name(font_licence_type type) noexcept {
        const usize index = static_cast<usize>(type);
        if (index >= FONT_DOCUMENT_LICENCE_DISPLAY_NAMES.size()) {
            return {};
        }
        return FONT_DOCUMENT_LICENCE_DISPLAY_NAMES[index];
    }

    std::span<const code_point_range> glyph_set_ranges(font_glyph_set set) noexcept {
        const usize index = static_cast<usize>(set);
        if (index >= FONT_DOCUMENT_SET_SPANS.size()) {
            return {};
        }
        const font_document_set_span span = FONT_DOCUMENT_SET_SPANS[index];
        return std::span<const code_point_range>(FONT_DOCUMENT_SET_RANGES).subspan(span.first, span.count);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The document's members and effective settings

    const std::string *font_faces::path_of(font_face_style style) const noexcept {
        const auto named = [](const std::optional<std::string> &path) noexcept {
            return path.has_value() ? &*path : nullptr;
        };
        switch (style) {
            case font_face_style::REGULAR:
                return &regular;
            case font_face_style::BOLD:
                return named(bold);
            case font_face_style::ITALIC:
                return named(italic);
            case font_face_style::BOLD_ITALIC:
                return named(boldItalic);
            case font_face_style::COUNT:
                break;
        }
        return nullptr;
    }

    font_render_mode font_document::effective_mode() const noexcept {
        return render.has_value() && render->mode.has_value() ? *render->mode : font_render_mode::DYNAMIC;
    }

    font_hinting font_document::effective_hinting() const noexcept {
        if (effective_mode() == font_render_mode::SDF) {
            return font_hinting::NONE;
        }
        return render.has_value() && render->hinting.has_value() ? *render->hinting : font_hinting::LIGHT;
    }

    u32 font_document::effective_subpixel_below_px() const noexcept {
        if (render.has_value() && render->subpixelBelowPx.has_value()) {
            return *render->subpixelBelowPx;
        }
        return DEFAULT_SUBPIXEL_BELOW_PX;
    }

    font_raster_sizes font_document::effective_raster_sizes() const {
        if (render.has_value() && render->raster.has_value() && render->raster->sizes.has_value()) {
            return *render->raster->sizes;
        }
        return {};
    }

    std::vector<f64> font_document::effective_raster_scales() const {
        if (render.has_value() && render->raster.has_value() && render->raster->scales.has_value()) {
            return *render->raster->scales;
        }
        return std::vector<f64>(DEFAULT_RASTER_SCALES.begin(), DEFAULT_RASTER_SCALES.end());
    }

    bool font_document::effective_antialias() const noexcept {
        return !render.has_value() || !render->raster.has_value() || render->raster->antialias.value_or(true);
    }

    u32 font_document::effective_bake_em_px() const noexcept {
        if (render.has_value() && render->sdf.has_value()) {
            return render->sdf->bakeEmPx.value_or(DEFAULT_SDF_BAKE_EM_PX);
        }
        return DEFAULT_SDF_BAKE_EM_PX;
    }

    u32 font_document::effective_spread_px() const noexcept {
        if (render.has_value() && render->sdf.has_value()) {
            return render->sdf->spreadPx.value_or(DEFAULT_SDF_SPREAD_PX);
        }
        return DEFAULT_SDF_SPREAD_PX;
    }

    u32 font_document::effective_page_size() const noexcept {
        return atlas.has_value() ? atlas->pageSize.value_or(DEFAULT_ATLAS_PAGE_SIZE) : DEFAULT_ATLAS_PAGE_SIZE;
    }

    u32 font_document::effective_padding_px() const noexcept {
        return atlas.has_value() ? atlas->paddingPx.value_or(DEFAULT_ATLAS_PADDING_PX) : DEFAULT_ATLAS_PADDING_PX;
    }

    u32 font_document::effective_max_pages() const noexcept {
        return atlas.has_value() ? atlas->maxPages.value_or(DEFAULT_ATLAS_MAX_PAGES) : DEFAULT_ATLAS_MAX_PAGES;
    }

    std::vector<font_glyph_set> font_document::effective_glyph_sets() const {
        if (glyphs.has_value() && glyphs->sets.has_value()) {
            return *glyphs->sets;
        }
        return {font_glyph_set::LATIN_1, font_glyph_set::GENERAL_PUNCTUATION};
    }

    font_licence_type font_document::effective_licence_type() const noexcept {
        if (licence.has_value() && licence->type.has_value()) {
            return *licence->type;
        }
        return font_licence_type::UNDECLARED;
    }

    bool font_document::effective_closure() const noexcept {
        return !glyphs.has_value() || glyphs->closure.value_or(true);
    }

    bool is_engine_font_document(std::string_view file) noexcept {
        return file.starts_with("engine://");
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Parsing

    std::string format_diagnostic(const font_diagnostic &diagnostic) {
        return std::format(
          "{}:{}: {}: {}",
          diagnostic.file,
          diagnostic.line,
          diagnostic.pointer.empty() ? std::string_view("/") : std::string_view(diagnostic.pointer),
          diagnostic.message
        );
    }

    core::result<font_document> parse_font_document(
      std::string_view text,
      std::string_view file,
      std::vector<font_diagnostic> &outDiagnostics
    ) {
        return font_document_parse(text, file, FONT_DOCUMENT_KIND, outDiagnostics, &font_document_read);
    }

    core::result<font_document> parse_font_document(std::string_view text, std::string_view file) {
        std::vector<font_diagnostic> diagnostics = {};
        return parse_font_document(text, file, diagnostics);
    }

    core::result<font_glyph_list> parse_font_glyph_list(std::string_view text, std::string_view file) {
        std::vector<font_diagnostic> diagnostics = {};
        return font_document_parse(text, file, FONT_DOCUMENT_LIST_KIND, diagnostics, &font_document_read_list);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Writing

    std::string write_font_document(const font_document &document) {
        font_document_writer out = {};
        out.begin_root();
        out.string("format", FONT_DOCUMENT_FORMAT);
        out.integer("version", FONT_DOCUMENT_VERSION);
        if (document.name.has_value()) {
            out.string("name", *document.name);
        }
        out.begin_object("faces");
        for (u32 style = 0; style < static_cast<u32>(font_face_style::COUNT); ++style) {
            const font_face_style named = static_cast<font_face_style>(style);
            const std::string *path = document.faces.path_of(named);
            if (path != nullptr) {
                out.string(to_string(named), *path);
            }
        }
        out.end_object();

        if (document.licence.has_value()) {
            const font_licence &licence = *document.licence;
            out.begin_object("licence");
            if (licence.type.has_value()) {
                out.string("type", to_string(*licence.type));
            }
            if (licence.file.has_value()) {
                out.string("file", *licence.file);
            }
            if (licence.copyright.has_value()) {
                out.string("copyright", *licence.copyright);
            }
            if (licence.notice.has_value()) {
                out.string("notice", *licence.notice);
            }
            if (licence.noticeFile.has_value()) {
                out.string("noticeFile", *licence.noticeFile);
            }
            out.end_object();
        }

        if (document.origin.has_value()) {
            out.begin_object("origin");
            out.string("from", to_string(document.origin->from));
            if (document.origin->entry.has_value()) {
                out.string("entry", *document.origin->entry);
            }
            if (document.origin->sha256.has_value()) {
                out.begin_object("sha256");
                for (const font_origin_file &file : *document.origin->sha256) {
                    out.string(file.path, file.sha256);
                }
                out.end_object();
            }
            out.end_object();
        }

        if (document.render.has_value()) {
            const font_render_settings &render = *document.render;
            out.begin_object("render");
            if (render.mode.has_value()) {
                out.string("mode", to_string(*render.mode));
            }
            if (render.hinting.has_value()) {
                out.string("hinting", to_string(*render.hinting));
            }
            if (render.subpixelBelowPx.has_value()) {
                out.integer("subpixelBelowPx", *render.subpixelBelowPx);
            }
            if (render.dynamic.has_value()) {
                out.begin_object("dynamic");
                if (render.dynamic->prewarm.has_value()) {
                    out.string("prewarm", to_string(*render.dynamic->prewarm));
                }
                out.end_object();
            }
            if (render.raster.has_value()) {
                const font_raster_settings &raster = *render.raster;
                out.begin_object("raster");
                if (raster.sizes.has_value()) {
                    if (raster.sizes->automatic) {
                        out.string("sizes", "AUTO");
                    } else {
                        out.numbers("sizes", raster.sizes->pixels);
                    }
                }
                if (raster.scales.has_value()) {
                    out.numbers("scales", *raster.scales);
                }
                if (raster.antialias.has_value()) {
                    out.boolean("antialias", *raster.antialias);
                }
                out.end_object();
            }
            if (render.sdf.has_value()) {
                out.begin_object("sdf");
                if (render.sdf->bakeEmPx.has_value()) {
                    out.integer("bakeEmPx", *render.sdf->bakeEmPx);
                }
                if (render.sdf->spreadPx.has_value()) {
                    out.integer("spreadPx", *render.sdf->spreadPx);
                }
                out.end_object();
            }
            out.end_object();
        }

        if (document.glyphs.has_value()) {
            out.begin_object("glyphs");
            if (document.glyphs->sets.has_value()) {
                std::vector<std::string_view> names = {};
                for (const font_glyph_set set : *document.glyphs->sets) {
                    names.push_back(to_string(set));
                }
                out.names("sets", names);
            }
            if (document.glyphs->ranges.has_value()) {
                out.ranges("ranges", *document.glyphs->ranges);
            }
            if (document.glyphs->closure.has_value()) {
                out.boolean("closure", *document.glyphs->closure);
            }
            out.end_object();
        }

        if (document.atlas.has_value()) {
            out.begin_object("atlas");
            if (document.atlas->pageSize.has_value()) {
                out.integer("pageSize", *document.atlas->pageSize);
            }
            if (document.atlas->paddingPx.has_value()) {
                out.integer("paddingPx", *document.atlas->paddingPx);
            }
            if (document.atlas->maxPages.has_value()) {
                out.integer("maxPages", *document.atlas->maxPages);
            }
            out.end_object();
        }

        if (document.fallback.has_value()) {
            const std::vector<std::string_view> paths(document.fallback->begin(), document.fallback->end());
            out.names("fallback", paths);
        }

        if (document.notes.has_value()) {
            out.string("notes", *document.notes);
        }
        out.end_object();
        return out.finish();
    }
}
