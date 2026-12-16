#include "conjure/text/font_document.h"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <memory>
#include <string>
#include <utility>

// The font document's parser and canonical writer (font_document.h). The parser reads a padded copy of the text with
// yyjson in situ, so every string, key included, points into that copy, and its line is counted at the same offset in
// the caller's text: the line of a member is the line of its key (core::json keeps no positions, which is why
// conjure_text reads yyjson itself). The checks run over every member, so one parse reports every failure of a
// well-formed text.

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
            "FONT_NOT_YET_SUPPORTED",
            "FONT_MODE_NOT_SUPPORTED",
            "FONT_FACE_MISSING",
            "FONT_FACE_INVALID",
            "FONT_LICENCE_INVALID",
            "FONT_RASTERISER_MISMATCH",
        };

        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_MODE_NAMES = {"DYNAMIC", "RASTER", "SDF"};
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_HINTING_NAMES = {"LIGHT", "NONE"};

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

        // The wave that adds the members this build refuses (doc 19 12.1.2 and section 28).
        constexpr std::string_view FONT_DOCUMENT_LATER_WAVE = "U2";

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
        /// The members one object of the schema defines, and those a later wave adds.
        /// </summary>
        struct font_document_object_rules {
            std::span<const std::string_view> known = {};
            std::span<const std::string_view> later = {};
        };

        constexpr std::array<std::string_view, 9> FONT_DOCUMENT_ROOT_MEMBERS = {
            "format", "version", "name", "faces", "licence", "render", "glyphs", "atlas", "notes"
        };
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_ROOT_LATER = {"origin", "fallback"};
        constexpr std::array<std::string_view, 1> FONT_DOCUMENT_FACES_MEMBERS = {"regular"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_FACES_LATER = {"bold", "italic", "boldItalic"};
        constexpr std::array<std::string_view, 4> FONT_DOCUMENT_LICENCE_MEMBERS = {
            "type", "file", "copyright", "notice"
        };
        constexpr std::array<std::string_view, 1> FONT_DOCUMENT_LICENCE_LATER = {"noticeFile"};
        constexpr std::array<std::string_view, 6> FONT_DOCUMENT_RENDER_MEMBERS = {
            "mode", "hinting", "subpixelBelowPx", "dynamic", "raster", "sdf"
        };
        constexpr std::array<std::string_view, 1> FONT_DOCUMENT_DYNAMIC_LATER = {"prewarm"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_RASTER_MEMBERS = {"sizes", "scales", "antialias"};
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_SDF_MEMBERS = {"bakeEmPx", "spreadPx"};
        constexpr std::array<std::string_view, 1> FONT_DOCUMENT_GLYPHS_MEMBERS = {"sets"};
        constexpr std::array<std::string_view, 2> FONT_DOCUMENT_GLYPHS_LATER = {"ranges", "closure"};
        constexpr std::array<std::string_view, 3> FONT_DOCUMENT_ATLAS_MEMBERS = {"pageSize", "paddingPx", "maxPages"};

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
                // The caller's list; a reference because the reader only lives inside one parse call.
                std::vector<font_diagnostic> &mDiagnostics;

            public:
                font_document_reader(
                  const char *base,
                  std::string_view text,
                  std::string_view file,
                  std::vector<font_diagnostic> &diagnostics
                ) :
                    mBase(base),
                    mText(text),
                    mFile(file),
                    mDiagnostics(diagnostics) {}

            public:
                [[nodiscard]] bool failed() const noexcept {
                    return !mDiagnostics.empty();
                }

                /// <summary>
                /// The 1-based line of a byte position in the text.
                /// </summary>
                [[nodiscard]] u32 line_at(usize position) const noexcept {
                    const std::string_view before = mText.substr(0, std::min(position, mText.size()));
                    return 1u + static_cast<u32>(std::count(before.begin(), before.end(), '\n'));
                }

                /// <summary>
                /// The line of a string value or key (read in situ, so it points into the text); 'fallback' for
                /// anything else.
                /// </summary>
                [[nodiscard]] u32 line_of(yyjson_val *value, u32 fallback) const noexcept {
                    if (value == nullptr || !yyjson_is_str(value)) {
                        return fallback;
                    }
                    const char *text = yyjson_get_str(value);
                    if (text < mBase || text > mBase + mText.size()) {
                        return fallback;
                    }
                    return line_at(static_cast<usize>(text - mBase));
                }

                void fail(font_error code, std::string pointer, u32 line, std::string message) {
                    mDiagnostics.push_back(font_diagnostic{
                      .code = code,
                      .file = std::string(mFile),
                      .pointer = std::move(pointer),
                      .line = line,
                      .message = std::move(message),
                    });
                }

                /// <summary>
                /// The members of an object: unknown ones, duplicates and later-wave ones are reported, the rest
                /// returned in text order.
                /// </summary>
                [[nodiscard]] std::vector<font_document_member> members(
                  yyjson_val *object,
                  std::string_view pointer,
                  const font_document_object_rules &rules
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
                        const u32 line = line_of(key, 1);
                        if (std::find(rules.later.begin(), rules.later.end(), name) != rules.later.end()) {
                            fail(
                              font_error::FONT_NOT_YET_SUPPORTED,
                              memberPointer,
                              line,
                              std::format(
                                "'{}' is not supported in this version of the engine; it arrives with UI wave {}",
                                name,
                                FONT_DOCUMENT_LATER_WAVE
                              )
                            );
                            continue;
                        }
                        if (std::find(rules.known.begin(), rules.known.end(), name) == rules.known.end()) {
                            fail(
                              font_error::FONT_MEMBER_UNKNOWN,
                              memberPointer,
                              line,
                              std::format("'{}' is not a member of a font document here", name)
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
                              line,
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
                /// A non-empty array of positive numbers.
                /// </summary>
                [[nodiscard]] std::optional<std::vector<f64>> read_positive_numbers(
                  const font_document_member &member,
                  const std::string &pointer
                ) {
                    std::vector<f64> numbers = {};
                    bool valid = yyjson_is_arr(member.value) && yyjson_arr_size(member.value) != 0;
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
                          std::format("'{}' must be a non-empty list of positive numbers", member.name)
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
                /// A file path relative to the document, inside its folder: '/'-separated names, none empty, "."
                /// or "..", no '\' or ':', no control character (NUL included) and no leading '/'.
                /// </summary>
                [[nodiscard]] std::optional<std::string> read_path(
                  const font_document_member &member,
                  const std::string &pointer
                ) {
                    std::optional<std::string> path = read_string(member, pointer);
                    if (!path.has_value()) {
                        return std::nullopt;
                    }
                    bool valid = !path->empty() && path->find_first_of("\\:") == std::string::npos &&
                      std::none_of(path->begin(), path->end(), [](char character) {
                          return static_cast<u8>(character) < 0x20u;
                      });
                    usize start = 0;
                    while (valid && start <= path->size()) {
                        usize end = path->find('/', start);
                        if (end == std::string::npos) {
                            end = path->size();
                        }
                        const std::string_view segment = std::string_view(*path).substr(start, end - start);
                        valid = !segment.empty() && segment != "." && segment != "..";
                        start = end + 1;
                    }
                    if (!valid) {
                        fail(
                          font_error::FONT_PATH_INVALID,
                          pointer,
                          line_of(member.value, line_of(member.key, 1)),
                          std::format(
                            "'{}' must name a file inside the document's folder: a relative path of '/'-separated "
                            "names, without '..', '.', '\\', ':' or control characters",
                            *path
                          )
                        );
                        return std::nullopt;
                    }
                    return path;
                }
        };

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
            const std::vector<font_document_member> members = reader.members(
              member.value,
              pointer,
              {.known = FONT_DOCUMENT_FACES_MEMBERS, .later = FONT_DOCUMENT_FACES_LATER}
            );
            const font_document_member *regular = font_document_find(members, "regular");
            if (regular == nullptr) {
                reader.fail(
                  font_error::FONT_MEMBER_MISSING,
                  font_document_child(pointer, "regular"),
                  reader.line_of(member.key, 1),
                  "'faces' must name the 'regular' face"
                );
                return std::nullopt;
            }
            std::optional<std::string> path = reader.read_path(*regular, font_document_child(pointer, "regular"));
            if (!path.has_value()) {
                return std::nullopt;
            }
            return font_faces{.regular = std::move(*path)};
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
            for (const font_document_member &child : reader.members(
                   member.value,
                   pointer,
                   {.known = FONT_DOCUMENT_LICENCE_MEMBERS, .later = FONT_DOCUMENT_LICENCE_LATER}
                 )) {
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
                } else {
                    licence.notice = reader.read_string(child, childPointer);
                }
            }
            return licence;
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
                 reader.members(member.value, pointer, {.known = FONT_DOCUMENT_RASTER_MEMBERS})) {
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
                    std::optional<std::vector<f64>> pixels = reader.read_positive_numbers(child, childPointer);
                    if (pixels.has_value()) {
                        raster.sizes = font_raster_sizes{.automatic = false, .pixels = std::move(*pixels)};
                    }
                } else if (child.name == "scales") {
                    raster.scales = reader.read_positive_numbers(child, childPointer);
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
                 reader.members(member.value, pointer, {.known = FONT_DOCUMENT_SDF_MEMBERS})) {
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
                if (name == "DYNAMIC") {
                    return font_render_mode::DYNAMIC;
                }
                if (name == "RASTER" || name == "SDF") {
                    reader.fail(
                      font_error::FONT_MODE_NOT_SUPPORTED,
                      pointer,
                      line,
                      std::format(
                        "render mode {} is not built in this version of the engine; it arrives with UI wave {}. "
                        "Use DYNAMIC",
                        name,
                        FONT_DOCUMENT_LATER_WAVE
                      )
                    );
                    return std::nullopt;
                }
                if (name == "MSDF") {
                    reader.fail(
                      font_error::FONT_MODE_NOT_SUPPORTED,
                      pointer,
                      line,
                      "render mode MSDF is a reserved name with no renderer yet. Use DYNAMIC"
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
            for (const font_document_member &child :
                 reader.members(member.value, pointer, {.known = FONT_DOCUMENT_RENDER_MEMBERS})) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (child.name == "mode") {
                    render.mode = font_document_read_mode(reader, child, childPointer);
                } else if (child.name == "hinting") {
                    const std::optional<usize> hinting =
                      reader.read_name(child, childPointer, FONT_DOCUMENT_HINTING_NAMES);
                    if (hinting.has_value()) {
                        render.hinting = static_cast<font_hinting>(*hinting);
                    }
                } else if (child.name == "subpixelBelowPx") {
                    render.subpixelBelowPx = reader.read_integer(child, childPointer, 0, MAX_SUBPIXEL_BELOW_PX);
                } else if (child.name == "dynamic") {
                    if (reader.expect_object(child, childPointer)) {
                        (void) reader.members(child.value, childPointer, {.later = FONT_DOCUMENT_DYNAMIC_LATER});
                        render.dynamic = font_dynamic_settings{};
                    }
                } else if (child.name == "raster") {
                    render.raster = font_document_read_raster(reader, child, childPointer);
                } else {
                    render.sdf = font_document_read_sdf(reader, child, childPointer);
                }
            }
            return render;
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
            for (const font_document_member &child : reader.members(
                   member.value,
                   pointer,
                   {.known = FONT_DOCUMENT_GLYPHS_MEMBERS, .later = FONT_DOCUMENT_GLYPHS_LATER}
                 )) {
                const std::string childPointer = font_document_child(pointer, child.name);
                if (!yyjson_is_arr(child.value)) {
                    reader.fail(
                      font_error::FONT_VALUE_INVALID,
                      childPointer,
                      reader.line_of(child.key, 1),
                      "'sets' must be a list of glyph set names"
                    );
                    continue;
                }
                std::vector<font_glyph_set> sets = {};
                bool valid = true;
                usize index = 0;
                yyjson_arr_iter iterator = yyjson_arr_iter_with(child.value);
                yyjson_val *item = nullptr;
                while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                    const std::string itemPointer = std::format("{}/{}", childPointer, index);
                    const u32 line = reader.line_of(item, reader.line_of(child.key, 1));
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
                          line,
                          std::format("a glyph set must be {}", font_document_name_list(FONT_DOCUMENT_SET_NAMES))
                        );
                        valid = false;
                        continue;
                    }
                    const font_glyph_set named = static_cast<font_glyph_set>(set);
                    if (std::find(sets.begin(), sets.end(), named) != sets.end()) {
                        reader.fail(
                          font_error::FONT_VALUE_INVALID,
                          itemPointer,
                          line,
                          std::format("glyph set {} is listed twice", FONT_DOCUMENT_SET_NAMES[set])
                        );
                        valid = false;
                        continue;
                    }
                    sets.push_back(named);
                }
                if (valid) {
                    glyphs.sets = std::move(sets);
                }
            }
            return glyphs;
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
                 reader.members(member.value, pointer, {.known = FONT_DOCUMENT_ATLAS_MEMBERS})) {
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
        [[nodiscard]] bool font_document_read_header(font_document_reader &reader, yyjson_val *root) {
            const font_document_member format = font_document_raw_member(root, "format");
            const bool formatValid = format.value != nullptr && yyjson_is_str(format.value) &&
              std::string_view(yyjson_get_str(format.value), yyjson_get_len(format.value)) == FONT_DOCUMENT_FORMAT;
            if (!formatValid) {
                reader.fail(
                  font_error::FONT_FORMAT_INVALID,
                  "/format",
                  reader.line_of(format.key, 1),
                  std::format("a font document's \"format\" must be \"{}\"", FONT_DOCUMENT_FORMAT)
                );
                return false;
            }
            const font_document_member version = font_document_raw_member(root, "version");
            if (version.value == nullptr) {
                reader.fail(font_error::FONT_MEMBER_MISSING, "/version", 1, "a font document needs a \"version\"");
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
            if (yyjson_get_uint(version.value) > FONT_DOCUMENT_VERSION) {
                reader.fail(
                  font_error::UNSUPPORTED_VERSION,
                  "/version",
                  line,
                  std::format(
                    "version {} is newer than this engine reads ({})",
                    yyjson_get_uint(version.value),
                    FONT_DOCUMENT_VERSION
                  )
                );
                return false;
            }
            return true;
        }

        [[nodiscard]] font_document font_document_read(font_document_reader &reader, yyjson_val *root) {
            font_document document = {};
            if (!yyjson_is_obj(root)) {
                reader.fail(font_error::FONT_VALUE_INVALID, "", 1, "a font document must be a JSON object");
                return document;
            }
            if (!font_document_read_header(reader, root)) {
                return document;
            }
            const std::vector<font_document_member> members = reader.members(
              root,
              "",
              {.known = FONT_DOCUMENT_ROOT_MEMBERS, .later = FONT_DOCUMENT_ROOT_LATER}
            );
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
                } else if (member.name == "render") {
                    document.render = font_document_read_render(reader, member);
                } else if (member.name == "glyphs") {
                    document.glyphs = font_document_read_glyphs(reader, member);
                } else if (member.name == "atlas") {
                    document.atlas = font_document_read_atlas(reader, member);
                } else if (member.name == "notes") {
                    document.notes = reader.read_string(member, "/notes");
                }
            }
            return document;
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
    // Effective settings

    font_render_mode font_document::effective_mode() const noexcept {
        return render.has_value() && render->mode.has_value() ? *render->mode : font_render_mode::DYNAMIC;
    }

    font_hinting font_document::effective_hinting() const noexcept {
        return render.has_value() && render->hinting.has_value() ? *render->hinting : font_hinting::LIGHT;
    }

    u32 font_document::effective_subpixel_below_px() const noexcept {
        if (render.has_value() && render->subpixelBelowPx.has_value()) {
            return *render->subpixelBelowPx;
        }
        return DEFAULT_SUBPIXEL_BELOW_PX;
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
        outDiagnostics.clear();

        // yyjson reads in situ from a padded copy, so keys keep their place in the text.
        std::vector<char> buffer(text.size() + YYJSON_PADDING_SIZE, '\0');
        std::copy(text.begin(), text.end(), buffer.begin());
        font_document_reader reader(buffer.data(), text, file, outDiagnostics);

        yyjson_read_err readError = {};
        const std::unique_ptr<yyjson_doc, font_document_yyjson_deleter> json(
          yyjson_read_opts(buffer.data(), text.size(), YYJSON_READ_INSITU, nullptr, &readError)
        );
        font_document document = {};
        if (json == nullptr) {
            reader.fail(
              font_error::FONT_JSON_INVALID,
              "",
              reader.line_at(readError.pos),
              std::format("the file is not valid JSON: {}", readError.msg != nullptr ? readError.msg : "unknown error")
            );
        } else {
            document = font_document_read(reader, yyjson_doc_get_root(json.get()));
        }

        if (!reader.failed()) {
            return document;
        }
        // Checks run root members first, then each object's members; the report reads in line order, so the error's
        // code is the first failure in the file. Failures on one line keep the order they were checked in.
        std::stable_sort(
          outDiagnostics.begin(),
          outDiagnostics.end(),
          [](const font_diagnostic &left, const font_diagnostic &right) { return left.line < right.line; }
        );
        std::string message = {};
        for (const font_diagnostic &diagnostic : outDiagnostics) {
            if (!message.empty()) {
                message += '\n';
            }
            message += format_diagnostic(diagnostic);
        }
        return core::make_error(outDiagnostics.front().code, message);
    }

    core::result<font_document> parse_font_document(std::string_view text, std::string_view file) {
        std::vector<font_diagnostic> diagnostics = {};
        return parse_font_document(text, file, diagnostics);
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
        out.string("regular", document.faces.regular);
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

        if (document.notes.has_value()) {
            out.string("notes", *document.notes);
        }
        out.end_object();
        return out.finish();
    }
}
