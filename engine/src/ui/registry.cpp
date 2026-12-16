#include "conjure/ui/ui_registry.h"

#include "conjure/core/error.h"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace conjure::ui {

    namespace {

        constexpr usize REGISTRY_NAME_MAX_BYTES = 64;

        constexpr std::array<std::string_view, 3> REGISTRY_ROOT_MEMBERS = {"format", "version", "instances"};
        constexpr std::array<std::string_view, 2> REGISTRY_ROOT_LATER = {"profiles", "dragTypes"};
        constexpr std::array<std::string_view, 3> REGISTRY_ENTRY_MEMBERS = {"name", "asset", "create"};

        // The reserved keywords of C#, sorted: a registration becomes the C# property UI.Instances.<Name>, which one
        // of these would stop compiling.
        constexpr std::array<std::string_view, 77> REGISTRY_CSHARP_KEYWORDS = {
          "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const",
          "continue", "decimal", "default", "delegate", "do", "double", "else", "enum", "event", "explicit", "extern",
          "false", "finally", "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int", "interface",
          "internal", "is", "lock", "long", "namespace", "new", "null", "object", "operator", "out", "override",
          "params", "private", "protected", "public", "readonly", "ref", "return", "sbyte", "sealed", "short",
          "sizeof", "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true", "try", "typeof",
          "uint", "ulong", "unchecked", "unsafe", "ushort", "using", "virtual", "void", "volatile", "while"
        };

        struct registry_yyjson_deleter {
            void operator()(yyjson_doc *document) const noexcept {
                yyjson_doc_free(document);
            }
        };

        struct registry_member {
            std::string_view name = {};
            yyjson_val *key = nullptr;
            yyjson_val *value = nullptr;
        };

        bool registry_is_ascii_letter(char character) noexcept {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        }

        bool registry_is_ascii_digit(char character) noexcept {
            return character >= '0' && character <= '9';
        }

        // A member name as a JSON pointer token ('~' as "~0", '/' as "~1", RFC 6901).
        std::string registry_pointer_token(std::string_view name) {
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

        // "<mount>://<path>": a lower-case mount, then '/'-separated segments that are neither empty, "." nor "..",
        // with no backslash and no control character.
        bool registry_is_asset_path(std::string_view path) noexcept {
            const usize separator = path.find("://");
            if (separator == std::string_view::npos || separator == 0) {
                return false;
            }
            const std::string_view mount = path.substr(0, separator);
            if (!(mount[0] >= 'a' && mount[0] <= 'z')) {
                return false;
            }
            for (const char character : mount) {
                const bool lower = character >= 'a' && character <= 'z';
                if (!lower && !registry_is_ascii_digit(character) && character != '_') {
                    return false;
                }
            }
            std::string_view rest = path.substr(separator + 3);
            if (rest.empty()) {
                return false;
            }
            for (const char character : rest) {
                if (character == '\\' || static_cast<unsigned char>(character) < 0x20u) {
                    return false;
                }
            }
            while (true) {
                const usize slash = rest.find('/');
                const std::string_view segment = rest.substr(0, slash);
                if (segment.empty() || segment == "." || segment == "..") {
                    return false;
                }
                if (slash == std::string_view::npos) {
                    return true;
                }
                rest = rest.substr(slash + 1);
            }
        }

        // Appends 'text' as a JSON string.
        void registry_write_string(std::string &out, std::string_view text) {
            out += '"';
            for (const char character : text) {
                switch (character) {
                    case '"':
                        out += "\\\"";
                        break;
                    case '\\':
                        out += "\\\\";
                        break;
                    case '\n':
                        out += "\\n";
                        break;
                    case '\r':
                        out += "\\r";
                        break;
                    case '\t':
                        out += "\\t";
                        break;
                    default:
                        if (static_cast<unsigned char>(character) < 0x20u) {
                            const unsigned code = static_cast<unsigned char>(character);
                            out += std::format("\\u{:04x}", code);
                        } else {
                            out += character;
                        }
                        break;
                }
            }
            out += '"';
        }

        /// <summary>
        /// Reads one registry document from yyjson's in-situ copy and collects its diagnostics.
        /// </summary>
        class registry_reader {
            private:
                // The in-situ copy: strings point into it, at the same offsets as in the caller's text. Unescaping
                // rewrites a string's own bytes, so lines are counted in the caller's text.
                const char *mBase = nullptr;
                std::string_view mText = {};
                std::vector<ui_diagnostic> &mDiagnostics;

            public:
                registry_reader(const char *base, std::string_view text, std::vector<ui_diagnostic> &diagnostics) :
                    mBase(base),
                    mText(text),
                    mDiagnostics(diagnostics) {}

            public:
                [[nodiscard]] u32 line_at(usize position) const noexcept {
                    const std::string_view before = mText.substr(0, std::min(position, mText.size()));
                    return 1u + static_cast<u32>(std::count(before.begin(), before.end(), '\n'));
                }

                // The line of a string key or value; 'fallback' for anything else.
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

                void fail(std::string_view code, std::string pointer, u32 line, std::string message) {
                    mDiagnostics.push_back(ui_diagnostic{
                      .code = std::string(code),
                      .pointer = std::move(pointer),
                      .line = line,
                      .message = std::move(message),
                    });
                }

                // The members of an object in text order; unknown, later-wave and repeated members are reported and
                // left out.
                [[nodiscard]] std::vector<registry_member> members(
                  yyjson_val *object,
                  std::string_view pointer,
                  std::span<const std::string_view> known,
                  std::span<const std::string_view> later
                ) {
                    std::vector<registry_member> found = {};
                    yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
                    yyjson_val *key = nullptr;
                    while ((key = yyjson_obj_iter_next(&iterator)) != nullptr) {
                        const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
                        std::string memberPointer = std::format("{}/{}", pointer, registry_pointer_token(name));
                        const u32 line = line_of(key, 1);
                        if (std::find(later.begin(), later.end(), name) != later.end()) {
                            fail(
                              "UI_NOT_YET_SUPPORTED",
                              std::move(memberPointer),
                              line,
                              std::format("'{}' is not supported in this version of the engine", name)
                            );
                            continue;
                        }
                        if (std::find(known.begin(), known.end(), name) == known.end()) {
                            fail(
                              "UI_SCHEMA",
                              std::move(memberPointer),
                              line,
                              std::format("'{}' is not a member of a UI registry here", name)
                            );
                            continue;
                        }
                        const auto same = [name](const registry_member &member) { return member.name == name; };
                        if (std::find_if(found.begin(), found.end(), same) != found.end()) {
                            fail(
                              "UI_SCHEMA",
                              std::move(memberPointer),
                              line,
                              std::format("'{}' appears twice", name)
                            );
                            continue;
                        }
                        yyjson_val *value = yyjson_obj_iter_get_val(key);
                        found.push_back(registry_member{.name = name, .key = key, .value = value});
                    }
                    return found;
                }

                // A string member, or nothing after reporting a value of another type.
                [[nodiscard]] std::optional<std::string_view> read_string(
                  const registry_member &member,
                  const std::string &pointer
                ) {
                    if (!yyjson_is_str(member.value)) {
                        fail(
                          "UI_SCHEMA",
                          pointer,
                          line_of(member.key, 1),
                          std::format("'{}' must be a string", member.name)
                        );
                        return std::nullopt;
                    }
                    return std::string_view(yyjson_get_str(member.value), yyjson_get_len(member.value));
                }
        };

        const registry_member *registry_find(const std::vector<registry_member> &members, std::string_view name) {
            const auto found = std::find_if(
              members.begin(),
              members.end(),
              [name](const registry_member &member) { return member.name == name; }
            );
            return found == members.end() ? nullptr : &*found;
        }

        // Checks "format" and "version"; false when the rest must not be read.
        bool registry_read_header(registry_reader &reader, const std::vector<registry_member> &members) {
            const registry_member *format = registry_find(members, "format");
            const bool formatValid = format != nullptr && yyjson_is_str(format->value) &&
              std::string_view(yyjson_get_str(format->value), yyjson_get_len(format->value)) == REGISTRY_FORMAT;
            if (!formatValid) {
                reader.fail(
                  "UI_SCHEMA",
                  "/format",
                  format != nullptr ? reader.line_of(format->key, 1) : 1,
                  std::format("a UI registry's \"format\" must be \"{}\"", REGISTRY_FORMAT)
                );
                return false;
            }
            const registry_member *version = registry_find(members, "version");
            if (version == nullptr) {
                reader.fail("UI_SCHEMA", "/version", 1, "a UI registry needs a \"version\"");
                return false;
            }
            if (!yyjson_is_uint(version->value) || yyjson_get_uint(version->value) != REGISTRY_VERSION) {
                reader.fail(
                  "UI_SCHEMA",
                  "/version",
                  reader.line_of(version->key, 1),
                  std::format("this engine reads UI registry version {}", REGISTRY_VERSION)
                );
                return false;
            }
            return true;
        }

        void registry_read_entry(
          registry_reader &reader,
          yyjson_val *item,
          usize index,
          u32 arrayLine,
          std::vector<std::string> &seenNames,
          registry_document &document
        ) {
            const std::string pointer = std::format("/instances/{}", index);
            if (!yyjson_is_obj(item)) {
                reader.fail("UI_SCHEMA", pointer, arrayLine, "each registration must be a JSON object");
                return;
            }
            const std::vector<registry_member> members = reader.members(item, pointer, REGISTRY_ENTRY_MEMBERS, {});
            registry_entry entry = {};
            bool valid = true;
            u32 entryLine = arrayLine;
            if (!members.empty()) {
                entryLine = reader.line_of(members.front().key, arrayLine);
            }

            const registry_member *name = registry_find(members, "name");
            if (name == nullptr) {
                reader.fail("UI_SCHEMA", pointer + "/name", entryLine, "a registration needs a \"name\"");
                valid = false;
            } else if (const std::optional<std::string_view> text = reader.read_string(*name, pointer + "/name")) {
                const u32 line = reader.line_of(name->key, entryLine);
                if (!is_registration_name(*text)) {
                    reader.fail(
                      "UI_REGISTRATION_NAME_INVALID",
                      pointer + "/name",
                      line,
                      std::format(
                        "'{}' is not a name Game code can use: start with a letter or '_', then use letters, digits "
                        "and '_', at most {} characters, and not a C# keyword",
                        *text,
                        REGISTRY_NAME_MAX_BYTES
                      )
                    );
                    valid = false;
                } else if (std::ranges::find(seenNames, *text) != seenNames.end()) {
                    reader.fail(
                      "UI_DUPLICATE_NAME",
                      pointer + "/name",
                      line,
                      std::format("'{}' is registered twice", *text)
                    );
                    valid = false;
                } else {
                    // Every well-formed name counts, so a repeat of a name whose entry failed for another reason is
                    // still reported.
                    seenNames.emplace_back(*text);
                    entry.name = std::string(*text);
                }
            } else {
                valid = false;
            }

            const registry_member *asset = registry_find(members, "asset");
            if (asset == nullptr) {
                reader.fail("UI_SCHEMA", pointer + "/asset", entryLine, "a registration needs an \"asset\"");
                valid = false;
            } else if (const std::optional<std::string_view> text = reader.read_string(*asset, pointer + "/asset")) {
                if (!registry_is_asset_path(*text)) {
                    reader.fail(
                      "UI_ASSET_PATH_INVALID",
                      pointer + "/asset",
                      reader.line_of(asset->key, entryLine),
                      std::format("'{}' is not an asset path such as \"assets://ui/hud.ui.json\"", *text)
                    );
                    valid = false;
                } else {
                    entry.asset = std::string(*text);
                }
            } else {
                valid = false;
            }

            if (const registry_member *create = registry_find(members, "create")) {
                if (const std::optional<std::string_view> text = reader.read_string(*create, pointer + "/create")) {
                    const u32 line = reader.line_of(create->key, entryLine);
                    if (*text == "STARTUP") {
                        entry.create = registry_create::STARTUP;
                    } else if (*text == "MANUAL") {
                        reader.fail(
                          "UI_NOT_YET_SUPPORTED",
                          pointer + "/create",
                          line,
                          "\"create\": \"MANUAL\" is not supported in this version of the engine; use \"STARTUP\""
                        );
                        valid = false;
                    } else {
                        reader.fail(
                          "UI_SCHEMA",
                          pointer + "/create",
                          line,
                          std::format("\"create\" must be \"STARTUP\" or \"MANUAL\", not '{}'", *text)
                        );
                        valid = false;
                    }
                } else {
                    valid = false;
                }
            }

            if (valid) {
                document.instances.push_back(std::move(entry));
            }
        }

        registry_document registry_read(registry_reader &reader, yyjson_val *root) {
            registry_document document = {};
            if (!yyjson_is_obj(root)) {
                reader.fail("UI_SCHEMA", "", 1, "a UI registry must be a JSON object");
                return document;
            }
            const std::vector<registry_member> members = reader.members(
              root,
              "",
              REGISTRY_ROOT_MEMBERS,
              REGISTRY_ROOT_LATER
            );
            if (!registry_read_header(reader, members)) {
                return document;
            }
            const registry_member *instances = registry_find(members, "instances");
            if (instances == nullptr) {
                reader.fail("UI_SCHEMA", "/instances", 1, "a UI registry needs \"instances\"");
                return document;
            }
            const u32 arrayLine = reader.line_of(instances->key, 1);
            if (!yyjson_is_arr(instances->value)) {
                reader.fail("UI_SCHEMA", "/instances", arrayLine, "\"instances\" must be an array");
                return document;
            }
            yyjson_arr_iter iterator = yyjson_arr_iter_with(instances->value);
            yyjson_val *item = nullptr;
            usize index = 0;
            std::vector<std::string> seenNames = {};
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                registry_read_entry(reader, item, index, arrayLine, seenNames, document);
                ++index;
            }
            return document;
        }
    }

    const registry_entry *registry_document::find(std::string_view name) const noexcept {
        for (const registry_entry &entry : instances) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }

    bool is_registration_name(std::string_view name) noexcept {
        if (name.empty() || name.size() > REGISTRY_NAME_MAX_BYTES) {
            return false;
        }
        if (!registry_is_ascii_letter(name[0]) && name[0] != '_') {
            return false;
        }
        const bool identifier = std::all_of(name.begin(), name.end(), [](char character) {
            return registry_is_ascii_letter(character) || registry_is_ascii_digit(character) || character == '_';
        });
        return identifier &&
          !std::binary_search(REGISTRY_CSHARP_KEYWORDS.begin(), REGISTRY_CSHARP_KEYWORDS.end(), name);
    }

    core::result<registry_document> parse_registry_document(
      std::string_view json,
      std::vector<ui_diagnostic> &diagnostics
    ) {
        diagnostics.clear();

        // yyjson reads in situ from a padded copy, so keys keep their place in the text.
        std::vector<char> buffer(json.size() + YYJSON_PADDING_SIZE, '\0');
        std::copy(json.begin(), json.end(), buffer.begin());
        registry_reader reader(buffer.data(), json, diagnostics);

        yyjson_read_err readError = {};
        const std::unique_ptr<yyjson_doc, registry_yyjson_deleter> parsed(
          yyjson_read_opts(buffer.data(), json.size(), YYJSON_READ_INSITU, nullptr, &readError)
        );
        registry_document document = {};
        if (parsed == nullptr) {
            const char *reason = readError.msg != nullptr ? readError.msg : "unknown error";
            reader.fail(
              "UI_JSON_INVALID",
              "",
              reader.line_at(readError.pos),
              std::format("the file is not valid JSON: {}", reason)
            );
        } else {
            document = registry_read(reader, yyjson_doc_get_root(parsed.get()));
        }

        if (diagnostics.empty()) {
            return document;
        }
        // Document order: the reader checks the header before the members it found, so sort by line.
        const auto byLine = [](const ui_diagnostic &left, const ui_diagnostic &right) {
            return left.line < right.line;
        };
        std::stable_sort(diagnostics.begin(), diagnostics.end(), byLine);
        const ui_diagnostic &first = diagnostics.front();
        return core::make_error(
          ui_error::DOCUMENT_INVALID,
          "{} at '{}' (line {}): {}",
          first.code,
          first.pointer,
          first.line,
          first.message
        );
    }

    std::string write_registry_document(const registry_document &document) {
        std::string out = {};
        out += "{\n  \"format\": ";
        registry_write_string(out, REGISTRY_FORMAT);
        out += std::format(",\n  \"version\": {},\n  \"instances\": [", REGISTRY_VERSION);
        for (usize index = 0; index < document.instances.size(); ++index) {
            const registry_entry &entry = document.instances[index];
            out += index == 0 ? "\n    {\n      \"name\": " : ",\n    {\n      \"name\": ";
            registry_write_string(out, entry.name);
            out += ",\n      \"asset\": ";
            registry_write_string(out, entry.asset);
            out += ",\n      \"create\": ";
            registry_write_string(out, entry.create == registry_create::MANUAL ? "MANUAL" : "STARTUP");
            out += "\n    }";
        }
        out += document.instances.empty() ? "]\n}\n" : "\n  ]\n}\n";
        return out;
    }
}
