#include "conjure/ui/ui_registry.h"

#include "model/json_reader.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <array>
#include <format>
#include <span>
#include <string>
#include <vector>

namespace conjure::ui {

    namespace {

        constexpr std::array<std::string_view, 4> REGISTRY_ROOT_MEMBERS = {
          "format", "version", "instances", "startScreen"
        };
        constexpr std::array<std::string_view, 2> REGISTRY_ROOT_LATER = {"profiles", "dragTypes"};
        constexpr std::array<std::string_view, 3> REGISTRY_ENTRY_MEMBERS = {"name", "asset", "create"};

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

        // Checks "format" and "version"; false when the rest must not be read.
        bool registry_read_header(detail::json_reader &reader, std::span<const detail::json_member> members) {
            const detail::json_member *format = detail::find_member(members, "format");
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
            const detail::json_member *version = detail::find_member(members, "version");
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
          detail::json_reader &reader,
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
            const std::vector<detail::json_member> members = reader.members(
              item,
              pointer,
              REGISTRY_ENTRY_MEMBERS,
              {},
              "a registration"
            );
            registry_entry entry = {};
            bool valid = true;
            u32 entryLine = arrayLine;
            if (!members.empty()) {
                entryLine = reader.line_of(members.front().key, arrayLine);
            }

            const detail::json_member *name = detail::find_member(members, "name");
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
                        detail::REGISTRATION_NAME_MAX_BYTES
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

            const detail::json_member *asset = detail::find_member(members, "asset");
            if (asset == nullptr) {
                reader.fail("UI_SCHEMA", pointer + "/asset", entryLine, "a registration needs an \"asset\"");
                valid = false;
            } else if (const std::optional<std::string_view> text = reader.read_string(*asset, pointer + "/asset")) {
                if (!detail::is_asset_path(*text)) {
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

            if (const detail::json_member *create = detail::find_member(members, "create")) {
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

        registry_document registry_read(detail::json_reader &reader, yyjson_val *root) {
            registry_document document = {};
            if (!yyjson_is_obj(root)) {
                reader.fail("UI_SCHEMA", "", 1, "a UI registry must be a JSON object");
                return document;
            }
            const std::vector<detail::json_member> members = reader.members(
              root,
              "",
              REGISTRY_ROOT_MEMBERS,
              REGISTRY_ROOT_LATER,
              "a UI registry"
            );
            if (!registry_read_header(reader, members)) {
                return document;
            }
            if (const auto *start = detail::find_member(members, "startScreen")) {
                if (const auto text = reader.read_string(*start, "/startScreen")) {
                    // A missing registration is recoverable. Game startup warns once and keeps the others usable.
                    document.startScreen = *text;
                }
            }
            const detail::json_member *instances = detail::find_member(members, "instances");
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

    core::result<registry_document> parse_registry_document(
      std::string_view json,
      std::vector<ui_diagnostic> &diagnostics,
      std::string_view file
    ) {
        diagnostics.clear();

        detail::json_reader reader(json, file, diagnostics);
        registry_document document = {};
        if (yyjson_val *root = reader.root(); root != nullptr) {
            document = registry_read(reader, root);
        }
        if (diagnostics.empty()) {
            return document;
        }
        return detail::document_error(diagnostics);
    }

    std::string write_registry_document(const registry_document &document) {
        std::string out = {};
        out += "{\n  \"format\": ";
        registry_write_string(out, REGISTRY_FORMAT);
        out += std::format(",\n  \"version\": {}", REGISTRY_VERSION);
        if (!document.startScreen.empty()) {
            out += ",\n  \"startScreen\": ";
            registry_write_string(out, document.startScreen);
        }
        out += ",\n  \"instances\": [";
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
