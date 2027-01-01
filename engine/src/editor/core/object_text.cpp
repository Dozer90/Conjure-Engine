#include "editor/core/object_text.h"

#include "editor/core/commands/command_support.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_id.h"

#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace conjure::editor::objects {
    namespace {
        using core::json::document;
        using core::json::value;
        using support::invalid_args;

        constexpr i32 VERSION = 1;

        [[nodiscard]] core::error too_large() {
            return invalid_args("The copied objects take more than 64 MiB. Copy fewer objects.");
        }

        [[nodiscard]] core::error damaged() {
            return invalid_args("The copied objects are damaged. Copy them again.");
        }

        [[nodiscard]] bool unique_members(value item) {
            if (item.is_object()) {
                std::set<std::string_view> keys = {};
                for (const auto &[name, child] : item.members()) {
                    if (!keys.insert(name).second || !unique_members(child)) {
                        return false;
                    }
                }
            } else if (item.is_array()) {
                for (const auto child : item) {
                    if (!unique_members(child)) {
                        return false;
                    }
                }
            }
            return true;
        }

        [[nodiscard]] document matrix(const math::mat4 &pose) {
            auto result = document::array();
            for (int column = 0; column < 4; ++column) {
                for (int row = 0; row < 4; ++row) {
                    result.push_back(pose[column][row]);
                }
            }
            return result;
        }

        [[nodiscard]] bool matrix(value input, math::mat4 &pose) {
            if (!input.is_array() || input.size() != 16) {
                return false;
            }
            int index = 0;
            for (const auto item : input) {
                const f64 number = item.as_f64();
                if (!item.is_number() || !std::isfinite(number) ||
                  std::abs(number) > static_cast<f64>(std::numeric_limits<f32>::max())) {
                    return false;
                }
                pose[index / 4][index % 4] = static_cast<f32>(number);
                ++index;
            }
            return pose[0][3] == 0.0f && pose[1][3] == 0.0f && pose[2][3] == 0.0f && pose[3][3] == 1.0f;
        }

        core::status known(value components, const ecs::component_registry &registry) {
            for (const auto &[key, data] : components.members()) {
                std::string_view name = key;
                if (name.ends_with(":off")) {
                    name.remove_suffix(4);
                }
                const auto id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(name)));
                if (!registry.is_available(id) || registry.info(id).name.view() != name ||
                  name == "conjure.scene.guid" || name == "conjure.scene.parent" ||
                  name == "conjure.scene.prefab_link" || name == "conjure.scene.prefab_instance") {
                    return invalid_args(std::format("Cannot paste the component '{}'.", name));
                }
                if (name == "conjure.scene.layer" && data.contains("index") &&
                  (!data["index"].is_integer() || data["index"].as_u64(32) >= 32)) {
                    return damaged();
                }
            }
            return {};
        }

        // Check the forest before consulting a destination. A path into an instance can only be
        // resolved at Paste, when the destination's current version of that prefab is known.
        core::status forest(const group &objects, const ecs::component_registry &registry) {
            const auto &file = objects.file;
            if (file.kind != scene::prefab_file_kind::SCENE || file.settings.root().size() != 0 ||
              file.entities.size() + file.instances.size() > scene::MAX_PREFAB_PARTS) {
                return damaged();
            }
            std::map<core::uuid, core::uuid> parents = {};
            const auto add = [&](core::uuid id, const scene::part_place &place) {
                return parents.emplace(id, place.parent.empty() ? core::uuid{} : place.parent.ids.front()).second;
            };
            for (const auto &entry : file.entities) {
                CONJURE_TRY(known(entry.components.root(), registry));
                if (!add(entry.guid, entry.place)) {
                    return damaged();
                }
            }
            for (const auto &instance : file.instances) {
                if (!add(instance.guid, instance.place)) {
                    return damaged();
                }
            }
            for (const auto &change : file.changes) {
                if (!parents.contains(change.part.ids.front())) {
                    return damaged();
                }
                CONJURE_TRY(known(change.components.root(), registry));
            }
            std::set<core::uuid> expected = {};
            for (const auto &[id, parent] : parents) {
                if (parent.is_null()) {
                    expected.insert(id);
                }
                core::uuid at = parent;
                u32 depth = 1;
                while (!at.is_null()) {
                    const auto next = parents.find(at);
                    if (next == parents.end() || ++depth > scene::MAX_HIERARCHY_DEPTH) {
                        return damaged();
                    }
                    at = next->second;
                }
            }
            for (const auto &root : objects.roots) {
                if (!expected.erase(root.id)) {
                    return damaged();
                }
            }
            if (!expected.empty()) {
                return damaged();
            }
            return {};
        }
    }

    core::result<core::json::document> write(const group &objects) {
        CONJURE_TRY_ASSIGN(const auto sceneText, scene::write_prefab_file(objects.file));
        CONJURE_TRY_ASSIGN(const auto contents, document::parse(sceneText));
        auto roots = document::array();
        for (const auto &root : objects.roots) {
            roots.push_back(core::json::object({
              {"guid", root.id.to_string()}, {"parent", root.parent.to_string()},
              {"world", matrix(root.world)}, {"above", matrix(root.above)}
            }));
        }
        auto result = core::json::object({
          {"format", MARKER}, {"version", VERSION}, {"source", objects.source.to_string()},
          {"copy", objects.copy.to_string()}, {"cut", objects.cut}, {"roots", roots}, {"scene", contents}
        });
        if (result.to_string().size() > MAX_TEXT) {
            return too_large();
        }
        return result;
    }

    core::result<group> read(const core::json::value &packet, const ecs::component_registry &registry) {
        if (!packet.is_object() || packet["format"].as_string() != MARKER) {
            return invalid_args("Copy an object first.");
        }
        if (!packet["version"].is_integer() || packet["version"].as_i64() != VERSION) {
            return invalid_args("This version of the editor cannot read these copied objects.");
        }
        if (packet.size() != 7 || !packet["cut"].is_bool() || !packet["roots"].is_array() ||
          packet["roots"].size() == 0 || packet["roots"].size() > scene::MAX_PREFAB_PARTS ||
          !unique_members(packet)) {
            return damaged();
        }
        group result = {};
        result.source = core::uuid::parse(packet["source"].as_string()).value_or(core::uuid{});
        result.copy = core::uuid::parse(packet["copy"].as_string()).value_or(core::uuid{});
        result.cut = packet["cut"].as_bool();
        if (result.source.is_null() || result.copy.is_null()) {
            return damaged();
        }
        for (const auto row : packet["roots"]) {
            auto &root = result.roots.emplace_back();
            const auto parent = core::uuid::parse(row["parent"].as_string());
            root.id = core::uuid::parse(row["guid"].as_string()).value_or(core::uuid{});
            if (row.size() != 4 || !parent || root.id.is_null() ||
              !matrix(row["world"], root.world) || !matrix(row["above"], root.above)) {
                return damaged();
            }
            root.parent = *parent;
        }
        // Files allow forward-compatible warnings. Clipboard text must round-trip without dropping a key.
        CONJURE_TRY_ASSIGN(result.file, scene::read_prefab_file(packet["scene"], "Clipboard"));
        CONJURE_TRY(forest(result, registry));
        CONJURE_TRY_ASSIGN(const auto check, scene::write_prefab_file(result.file));
        CONJURE_TRY_ASSIGN(const auto saved, document::parse(check));
        if (saved.root() != packet["scene"]) {
            return damaged();
        }
        return result;
    }

    core::result<group> parse(std::string_view text, const ecs::component_registry &registry) {
        if (text.size() > MAX_TEXT) {
            return too_large();
        }
        CONJURE_TRY_ASSIGN(const auto packet, document::parse(text));
        return read(packet.root(), registry);
    }
}
