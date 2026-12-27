#include "editor/core/commands/material_edit.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/value.h"
#include "conjure/core/native_path.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>

namespace conjure::editor::support {

    namespace {
        [[nodiscard]] std::string material_stamp(std::string_view bytes) {
            return std::format("{}:{:016x}", bytes.size(), core::hash::fnv1a64(bytes));
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The path comes from the database, relative to the native file system's own root.
        [[nodiscard]] bool direct_file(const core::vfs::file_system &files, std::string_view file) {
            const auto *native = dynamic_cast<const core::vfs::native_file_system *>(&files);
            if (native == nullptr) {
                return true;
            }
            const auto path = native->to_native(file);
            const auto root = native->to_native("");
            if (!path.has_value() || !root.has_value()) {
                return false;
            }
            using kind = core::vfs::native_entry_kind;
            const auto leaf = core::display_path(path.value());
            const auto top = core::display_path(root.value());
            auto current = leaf;
            while (current != top) {
                const auto entry = core::vfs::native_kind_of(current);
                const auto wanted = current == leaf ? kind::REGULAR_FILE : kind::DIRECTORY;
                if (!entry.has_value() || *entry != wanted || current.parent_path() == current) {
                    return false;
                }
                current = current.parent_path();
            }
            return true;
        }

        // Strict JSON has already been parsed. Walk its members in input order using their decoded names.
        // Skip a whole nested value iteratively, including punctuation inside escaped strings.
        [[nodiscard]] usize value_end(std::string_view text, usize start) {
            usize depth = 0;
            bool quoted = false;
            for (usize i = start; i < text.size(); ++i) {
                const char c = text[i];
                if (quoted && c == '\\') {
                    ++i;
                } else if (c == '"') {
                    quoted = !quoted;
                } else if (!quoted) {
                    if (depth == 0 && std::string_view(",}: \t\r\n").find(c) != std::string_view::npos) {
                        return i;
                    }
                    if (c == '[' || c == '{') {
                        ++depth;
                    } else if (c == ']' || c == '}') {
                        --depth;
                    }
                }
            }
            return text.size();
        }

        // At most two levels, a top-level field or textures.<slot>.
        [[nodiscard]] core::result<void> splice_field(
          std::string &text,
          usize start,
          const core::json::value &object,
          std::string_view path,
          const std::string &replacement
        ) {
            const auto dot = path.find('.');
            const auto key = path.substr(0, dot);
            const auto child = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
            usize cursor = text.find('{', start) + 1;
            std::optional<usize> found = {};
            for (const auto member : object.members()) {
                const auto name = text.find('"', cursor);
                const auto colon = text.find(':', value_end(text, name));
                const auto first = text.find_first_not_of(" \t\r\n", colon + 1);
                cursor = value_end(text, first);
                if (member.key == key) {
                    if (found) {
                        return invalid_args(std::format("The material has two '{}' members", key));
                    }
                    found = first;
                }
            }
            if (found) {
                if (!child.empty()) {
                    return splice_field(text, *found, object[key], child, replacement);
                }
                text.replace(*found, value_end(text, *found) - *found, replacement);
            } else {
                const auto value = child.empty() ? replacement : std::format(R"({{"{}":{}}})", child, replacement);
                text.insert(text.find('}', cursor), std::format(R"({}"{}":{})", object.size() ? "," : "", key, value));
            }
            return core::status::success();
        }
#endif
    }

    core::json::document material_guard(std::string_view path, std::string_view source, std::string_view meta) {
        return core::json::object({
          {"path", path}, {"source", material_stamp(source)}, {"sidecar", material_stamp(meta)}
        });
    }

    core::result<void> check_material_target(
      assets::asset_database &database,
      const assets::asset_id &id,
      std::string_view file,
      const core::json::value &args
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto guard = args["materialEdit"];
        const auto record = database.find(id);
        const auto path = database.asset_path_of(id);
        auto &files = database.vfs();
        const auto sidecar = assets::meta_path_of(file);
        if (!record || !path || record->is_sub_asset() || record->status != assets::asset_record_status::OK ||
          record->importerId != renderer::MATERIAL_IMPORTER_ID || core::uuid::parse(args["asset"].as_string()) != id ||
          *path != guard["path"].as_string() || database.find_by_path(*path) != id ||
          !direct_file(files, file) || !direct_file(files, sidecar)) {
            return invalid_args(std::format("Cannot edit '{}'. Check the material and its location.", file));
        }
        if (is_read_only_file(files, file)) {
            return io_error(std::format("'{}' is read-only", file));
        }
        const auto bytes = files.read_file(sidecar);
        if (!bytes.has_value()) {
            return io_error(std::format("Cannot read '{}'", sidecar));
        }
        std::string_view raw(reinterpret_cast<const char *>(bytes->data()), bytes->size());
        if (material_stamp(raw) != guard["sidecar"].as_string()) {
            return invalid_args(std::format("'{}' changed outside Properties", sidecar));
        }
        if (raw.starts_with("\xEF\xBB\xBF")) {
            raw.remove_prefix(3);
        }
        const auto meta = assets::parse_asset_meta(raw);
        if (!meta.has_value() || meta->id != id || meta->importerId != renderer::MATERIAL_IMPORTER_ID) {
            return invalid_args(std::format("'{}' no longer names this material", sidecar));
        }
        return core::status::success();
#else
        (void) database;
        (void) id;
        (void) file;
        (void) args;
        return not_available("Editing a material needs the renderer");
#endif
    }

    core::result<std::string> edit_material(
      const assets::asset_database &database,
      const core::json::value &root,
      std::string_view source,
      const core::json::value &args
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        constexpr std::string_view FIELDS[] = {
          "baseColourFactor", "metallicFactor", "roughnessFactor", "normalScale", "occlusionStrength",
          "emissiveFactor", "emissiveStrength", "alphaMode", "alphaCutoff", "doubleSided", "unlit",
          "textures.baseColour", "textures.metallicRoughness", "textures.normal", "textures.occlusion",
          "textures.emissive"
        };
        auto path = args["path"].as_string();
        if (path == "baseColor" && !root.contains("baseColor")) {
            path = "baseColourFactor";
        }
        const auto value = args["value"];
        if (std::ranges::find(FIELDS, path) == std::end(FIELDS)) {
            return invalid_args(std::format("'{}' is not an editable material field", path));
        }
        if (path.starts_with("textures.") && !value.is_null()) {
            const auto texture = core::uuid::parse(value.as_string());
            const auto record = texture ? database.find(*texture) : std::nullopt;
            if (!record || record->type != assets::asset_type_traits<renderer::texture_asset>::id() ||
              record->status != assets::asset_record_status::OK) {
                return invalid_args("Choose a texture for this slot");
            }
        }
        if (material_stamp(source) != args["materialEdit"]["source"].as_string()) {
            return invalid_args("The material changed outside Properties. Check the file and try again.");
        }
        if (!renderer::material_asset::parse_json(source).has_value()) {
            return invalid_args("Fix the material file before editing its values");
        }
        std::string updated(source);
        CONJURE_TRY(splice_field(updated, 0, root, path, core::json::document::from_value(value).to_string()));
        const auto parsed = renderer::material_asset::parse_json(updated);
        if (!parsed.has_value()) {
            return invalid_args(parsed.get_error().message());
        }
        return updated;
#else
        (void) database;
        (void) root;
        (void) source;
        (void) args;
        return not_available("Editing a material needs the renderer");
#endif
    }
}
