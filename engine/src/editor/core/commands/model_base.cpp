#include "editor/core/commands/model_base.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/scene/register.h"

#include <algorithm>
#include <format>
#include <limits>
#include <utility>

namespace conjure::editor::model_base {

    namespace json = core::json;
    using json::document;
    using json::value;
    using scene::file_entity;

    namespace {

        [[nodiscard]] std::string signature(std::string_view text) {
            return std::format("{}-{:016x}", text.size(), core::hash::fnv1a64(text));
        }

        constexpr std::string_view CHECKSUM = "/modelBase/checksum";

        // Apply changes only the prefab. Bind it to the entire generator stamp from the last import.
        [[nodiscard]] std::string source_of(value stamp) {
            return signature(document::from_value(stamp).to_canonical_string());
        }

        [[nodiscard]] document place_of(const scene::part_place &place) {
            const auto path = [](const scene::prefab_path &name) {
                auto ids = document::array();
                for (const auto &id : name.ids) {
                    ids.push_back(id.to_string());
                }
                return ids;
            };
            return json::object({
              {"parent", path(place.parent)}, {"after", path(place.after)}, {"order", place.order}
            });
        }

        [[nodiscard]] core::status read_place(scene::part_place &place, value in) {
            const auto path = [](value ids, scene::prefab_path &name) -> core::status {
                if (!ids.is_array() || ids.size() > scene::MAX_PREFAB_PATH_LENGTH) {
                    return support::invalid_args("Invalid path in the model base");
                }
                name.ids.clear();
                for (const auto item : ids) {
                    const auto id = core::uuid::parse(item.as_string());
                    if (!id || id->is_null()) {
                        return support::invalid_args("Invalid part in the model base");
                    }
                    name.ids.push_back(*id);
                }
                return {};
            };
            CONJURE_TRY(path(in["parent"], place.parent));
            CONJURE_TRY(path(in["after"], place.after));
            const auto order = in["order"].as_u64(std::numeric_limits<u64>::max());
            if (order > std::numeric_limits<u32>::max()) {
                return support::invalid_args("Invalid order in the model base");
            }
            place.order = static_cast<u32>(order);
            return {};
        }

        [[nodiscard]] core::result<scene::prefab_file> parts_of(value file, const ecs::component_registry &registry) {
            return scene::read_prefab_text(file, file["name"].as_string(), {}, registry);
        }

        // Keep this sparse even if a person adds many components. References, nested instances and their
        // changes belong to the applied file alone. A generated model has no references to entities.
        [[nodiscard]] core::result<document> inverse(const history &data, const ecs::component_registry &registry) {
            std::map<core::uuid, const file_entity *> current = {};
            for (const auto &part : data.applied.entities) {
                current.emplace(part.guid, &part);
            }
            auto rows = document::array();
            for (const auto &part : data.original) {
                const auto at = current.find(part.guid);
                if (at == current.end()) {
                    rows.push_back(json::object({
                      {"id", part.guid.to_string()}, {"deleted", part.components}, {"place", place_of(part.place)}
                    }));
                    continue;
                }
                const auto &now = *at->second;
                current.erase(at);
                if (part.place == now.place && part.components.root() == now.components.root() &&
                  !data.noCollider.contains(part.guid)) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(auto row, changes(part, now, registry));
                if (data.noCollider.contains(part.guid)) {
                    row.set("noCollider", true);
                }
                if (row.root().size() != 0) {
                    row.set("id", part.guid.to_string());
                    rows.push_back(row);
                }
            }
            for (const auto &[id, part] : current) {
                rows.push_back(json::object({{"id", id.to_string()}, {"added", true}}));
            }
            return rows;
        }
    }

    bool matches(document &file, value stamp) {
        const auto key = file.root()["modelBase"];
        if (!key.is_valid()) {
            return stamp["content"].as_string() == signature(file.to_canonical_string());
        }
        if (key["version"].as_u64() != 1 || !key["rows"].is_array() || !key["lost"].is_array() ||
          key["source"].as_string() != source_of(stamp)) {
            return false;
        }
        // Use the empty checksum slot when signing so we never need a deep copy of a large prefab.
        const std::string expected(key["checksum"].as_string());
        if (expected.empty() || !file.set_pointer(CHECKSUM, "")) {
            return false;
        }
        const bool same = expected == signature(file.to_canonical_string());
        return file.set_pointer(CHECKSUM, expected) && same;
    }

    core::result<document> changes(
      const file_entity &part, const file_entity &base, const ecs::component_registry &registry
    ) {
        auto row = document::object();
        if (part.place != base.place) {
            row.set("place", place_of(part.place));
        }
        const auto now = part.components.root();
        const auto was = base.components.root();
        if (now != was) {
            const auto nothing = document::object();
            CONJURE_TRY_ASSIGN(auto delta, scene::diff_part(now, was, nothing.root(), {}, registry));
            // A script list is one property here. A whole addition already uses the numbers in this file's
            // references table. Do not remap its entity fields through the model's empty table.
            for (const auto [name, item] : now.members()) {
                const auto change = delta.root()[name];
                if (change.contains("list") || change.contains("add")) {
                    delta.set(name, json::object({{"add", item}}));
                }
            }
            if (delta.root().size() != 0) {
                row.set("components", delta);
            }
        }
        return row;
    }

    core::status restore(file_entity &part, value row, const ecs::component_registry &registry) {
        if (row.contains("place")) {
            CONJURE_TRY(read_place(part.place, row["place"]));
        }
        if (row.contains("components")) {
            CONJURE_TRY_ASSIGN(part.components, scene::apply_part(part.components.root(), row["components"], registry));
        }
        return {};
    }

    core::result<history> read(value file, const ecs::component_registry &registry) {
        history data = {};
        CONJURE_TRY_ASSIGN(data.applied, parts_of(file, registry));
        const auto base = file["modelBase"];
        if (base.is_valid()) {
            data.lost = document::from_value(base["lost"]);
        }
        std::map<core::uuid, value> patches = {};
        for (const auto row : base["rows"]) {
            const auto id = core::uuid::parse(row["id"].as_string());
            if (!id || id->is_null() || !patches.emplace(*id, row).second) {
                return support::invalid_args("Invalid or repeated model part");
            }
            if (row["noCollider"].as_bool()) {
                data.noCollider.insert(*id);
            }
        }
        data.original.reserve(data.applied.entities.size());
        for (const auto &part : data.applied.entities) {
            const auto found = patches.find(part.guid);
            if (found == patches.end()) {
                data.original.push_back(part);
                continue;
            }
            const auto row = found->second;
            patches.erase(found);
            if (!row["added"].as_bool()) {
                data.original.push_back(part);
                CONJURE_TRY(restore(data.original.back(), row, registry));
            }
        }
        for (const auto &[id, row] : patches) {
            if (!row["deleted"].is_object()) {
                return support::invalid_args("A model part is missing from its applied file");
            }
            auto &part = data.original.emplace_back();
            part.guid = id;
            part.components = document::from_value(row["deleted"]);
            CONJURE_TRY(read_place(part.place, row["place"]));
        }
        if (data.original.empty() || !data.original.front().place.parent.empty()) {
            return support::invalid_args("The applied prefab has lost its model root");
        }
        return data;
    }

    namespace {

        // The ordinary writer owns the prefab lines. Only asset.set and Duplicate bring the previous
        // base along with them. Recover the writer's spelling in that case before appending a fresh base.
        [[nodiscard]] core::status without_base(document &file, std::string &text) {
            if (!file.erase("modelBase")) {
                return {};
            }
            if (file.root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION) {
                const auto name = file.root()["name"].as_string();
                CONJURE_TRY_ASSIGN(const auto parts, scene::read_prefab_file(file.root(), name));
                CONJURE_TRY_ASSIGN(text, scene::write_prefab_file(parts));
                CONJURE_TRY_ASSIGN(file, document::parse(text));
            } else {
                text = file.to_string();
            }
            return {};
        }

        void append_rows(std::string &text, std::string_view name, value rows) {
            text += ",\n    \"";
            text += name;
            text += "\": [";
            bool first = true;
            for (const auto row : rows) {
                text += first ? "\n      " : ",\n      ";
                text += document::from_value(row).to_canonical_string();
                first = false;
            }
            text += first ? "]" : "\n    ]";
        }

        [[nodiscard]] core::status write_sealed(
          document &file, value stamp, value rows, value lost, std::string &text
        ) {
            const auto source = source_of(stamp);
            const auto base = json::object({
              {"version", 1}, {"source", source}, {"checksum", ""}, {"rows", rows}, {"lost", lost}
            });
            CONJURE_TRY(without_base(file, text));
            const auto end = text.find_last_not_of(" \n\r\t");
            if (end == std::string::npos || text[end] != '}') {
                return support::invalid_args("Could not seal the model prefab");
            }
            file.set("modelBase", base);
            const auto checksum = signature(file.to_canonical_string());
            if (!file.set_pointer(CHECKSUM, checksum)) {
                return support::invalid_args("Could not seal the model prefab");
            }
            // Put the separator with the new field so even the writer's last table line stays unchanged.
            auto tail = text.substr(end);
            text.resize(end);
            if (!text.ends_with('\n')) {
                text += '\n';
            }
            text += "  , \"modelBase\": {\n    \"version\": 1,\n    \"source\": \"";
            text += source;
            text += "\",\n    \"checksum\": \"";
            text += checksum;
            text += '"';
            append_rows(text, "rows", base.root()["rows"]);
            append_rows(text, "lost", base.root()["lost"]);
            text += "\n  }\n";
            text += tail;
            return {};
        }

        [[nodiscard]] std::string_view root_id(value file) {
            if (file["version"].as_u64() != scene::NESTED_FORMAT_VERSION) {
                return file["archive"]["entities"][0]["components"]["conjure.scene.guid"]["value"].as_string();
            }
            // Both forms require the root first.
            return file["entities"][0]["guid"].as_string();
        }
    }

    core::status seal(
      document &file, value stamp, const history &data, const ecs::component_registry &registry, std::string &text
    ) {
        CONJURE_TRY_ASSIGN(const auto rows, inverse(data, registry));
        return write_sealed(file, stamp, rows.root(), data.lost.root(), text);
    }

    core::status seal_copy(document &file, value stamp, std::string &text) {
        const auto base = file.root()["modelBase"];
        return write_sealed(file, stamp, base["rows"], base["lost"], text);
    }

    core::status record_edit(
      editor_context &context, const core::uuid &id, std::string_view before, std::string &after
    ) {
        const auto *database = context.asset_database();
        if (!database || id.is_null() || before == after) {
            return {};
        }
        const auto meta = database->read_meta(id);
        const auto stamp = meta.has_value() ? meta->unknown.root()["modelPrefab"] : value{};
        if (!stamp.is_valid() && before.find("\"modelBase\"") == std::string_view::npos) {
            return {};
        }
        CONJURE_TRY_ASSIGN(auto previous, document::parse(before));
        if (!stamp.is_valid() && !previous.root().contains("modelBase")) {
            return {};
        }
        CONJURE_TRY_ASSIGN(auto edited, document::parse(after));
        const auto root = core::uuid::parse(root_id(previous.root()));
        if (!root || root != core::uuid::parse(root_id(edited.root()))) {
            return support::invalid_args("The model prefab root changed identity");
        }
        if (!meta.has_value() || meta->id != id || meta->importerId != scene::PREFAB_IMPORTER_ID ||
          stamp["version"].as_u64() != 1 || stamp["prefab"].as_string() != id.to_string() ||
          !matches(previous, stamp)) {
            // Do not guess a base for a legacy edit. A hand-edited tracked file becomes an ordinary
            // edited prefab. The original bytes, including the stale key, still belong to Undo.
            if (previous.root().contains("modelBase")) {
                CONJURE_TRY(without_base(edited, after));
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "'{}' was changed outside the editor, so new exports of its model no longer reach it.",
                  database->asset_path_of(id).value_or(id.to_string())
                );
            }
            return {};
        }
        const auto &registry = context.components();
        CONJURE_TRY_ASSIGN(auto data, read(previous.root(), registry));
        CONJURE_TRY_ASSIGN(data.applied, parts_of(edited.root(), registry));
        return seal(edited, stamp, data, registry, after);
    }

}
