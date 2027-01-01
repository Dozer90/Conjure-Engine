#include "editor/core/prefab_changes.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/value.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <iterator>
#include <map>
#include <numbers>
#include <set>
#include <string_view>
#include <utility>

namespace conjure::editor::changes {
    namespace {
        using core::json::document;
        using core::json::value;
        using core::reflect::field_info;
        using core::reflect::type_info;

        [[nodiscard]] std::string path_key(const scene::prefab_path &path) {
            std::string key = {};
            for (const auto &id : path.ids) {
                if (!key.empty()) {
                    key += '/';
                }
                key += id.to_string();
            }
            return key;
        }

        [[nodiscard]] std::string title(std::string_view key) {
            key.remove_prefix(key.find_last_of('.') + 1);
            std::string label = {};
            bool start = true;
            for (char letter : key) {
                if (letter == '_') {
                    start = true;
                    continue;
                }
                if (!label.empty() && (start || (letter >= 'A' && letter <= 'Z' && label.back() >= 'a'))) {
                    label += ' ';
                }
                if (start && letter >= 'a' && letter <= 'z') {
                    letter = static_cast<char>(letter - 'a' + 'A');
                }
                label += letter;
                start = false;
            }
            return label;
        }

        [[nodiscard]] bool entity_field(value entry, const ecs::keyed_list_hook &hook, std::string_view key) {
            for (const value field : entry[hook.entityFieldsMember]) {
                if (field.as_string() == key) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] document effective(value entry, const ecs::keyed_list_hook &hook) {
            document filled = {};
            if (entry.is_valid() && hook.fillDefaults && hook.fillDefaults(entry, filled)) {
                return filled;
            }
            document saved = entry.is_valid() ? document::from_value(entry) : document::object();
            // A missing class can still carry archive links without entityFields. Follow the
            // join's rule for those entries only. A live class owns the declared field types.
            if (!hook.entityFieldsMember.empty()) {
                const auto packed = [](value item) {
                    return item.is_integer() && ecs::entity::from_u64(item.as_u64()).is_archive_local();
                };
                auto names = document::array();
                for (const auto [key, item] : entry[hook.fieldsMember].members()) {
                    if (entity_field(entry, hook, key) || packed(item) ||
                        (item.is_array() && std::any_of(item.begin(), item.end(), packed))) {
                        names.push_back(key);
                    }
                }
                saved.set(hook.entityFieldsMember, names);
            }
            return saved;
        }

        [[nodiscard]] std::string identity(value entry, const ecs::keyed_list_hook &hook) {
            return hook.uniqueKey ? std::to_string(hook.uniqueKey(entry)) :
              document::from_value(entry[hook.keyMember]).to_canonical_string();
        }

        // One index per comparison. Do not search the scene for each entity field or take a
        // second capture to expand a script list.
        struct presenter {
            const scene::copy_comparison &copy;
            const ecs::component_registry &registry;
            comparison result = {};
            std::map<u32, const scene::comparison_link *> links = {};

            [[nodiscard]] std::string show(
              value item, bool entity, bool &local, const field_info *field, bool metres
            ) const {
                if (!item.is_valid()) {
                    return "Absent";
                }
                if (item.is_array()) {
                    std::string text = "[";
                    for (const value element : item) {
                        if (text.size() > 1) {
                            text += ", ";
                        }
                        text += show(element, entity, local, field, false);
                    }
                    return text + (metres ? "] m" : "]");
                }
                if (entity) {
                    if (!item.is_integer()) {
                        return "None";
                    }
                    const auto handle = ecs::entity::from_u64(item.as_u64());
                    const auto found = links.find(handle.index);
                    if (found == links.end()) {
                        return "None";
                    }
                    const auto &link = *found->second;
                    local = local || link.local;
                    return link.hierarchy + (link.local ? " (local)" : "");
                }
                if (item.is_string()) {
                    return std::string(item.as_string());
                }
                if (item.is_number()) {
                    using core::reflect::field_unit;
                    const auto unit = field ? field->attributes.unit : field_unit::NONE;
                    if (unit == field_unit::RADIANS) {
                        return std::format("{} deg", item.as_f64() * 180.0 / std::numbers::pi);
                    }
                    if (unit == field_unit::DEGREES) {
                        return std::format("{} deg", item.as_f64());
                    }
                    if (metres) {
                        return std::format("{} m", item.as_f64());
                    }
                }
                return document::from_value(item).to_string();
            }

            void field_row(
              line row,
              std::string_view path,
              value before,
              value after,
              const field_info *field,
              bool oldLink = false,
              bool newLink = false
            ) {
                row.key += core::json::array({path}).to_string();
                const auto property = title(path);
                if (row.component == "conjure.scene.name" && path == "value") {
                    if (!row.placement) {
                        row.label += " / Name";
                    }
                } else {
                    row.label += " / " + property;
                }
                row.list = before.is_array() || after.is_array();
                const bool entity = field && field->value_kind() == core::reflect::field_kind::ENTITY;
                const bool metres = (row.component == "conjure.renderer.light" &&
                                     (path == "lightData.range" || path == "lightData.innerRange")) ||
                  (row.component == "conjure.scene.local_transform" && path == "position");
                bool ignored = false;
                row.before = show(before, entity || oldLink, ignored, field, metres);
                row.after = show(after, entity || newLink, row.local, field, metres);
                if (row.local) {
                    row.hint = "This link points outside the copy. It stays in this document.";
                }
                row.unavailable = !before.is_valid() && !after.is_valid();
                result.rows.push_back(std::move(row));
            }

            void properties(
              const line &row, value patch, value before, value after, const type_info *type, const std::string &prefix
            ) {
                for (const auto [key, edit] : patch.members()) {
                    const auto *field = type ? type->find_field(key) : nullptr;
                    const auto path = prefix + std::string(key);
                    if (edit.is_object() && edit.size() > 0 && (before[key].is_object() || after[key].is_object())) {
                        properties(row, edit, before[key], after[key], field ? field->structType : nullptr, path + ".");
                    } else {
                        field_row(row, path, before[key], after[key], field);
                    }
                }
            }

            void presence(line row, bool was, bool now) {
                row.before = was ? "Present" : "Absent";
                row.after = now ? (was ? "Present" : "Added") : (was ? "Removed" : "Unavailable");
                row.unavailable = row.unavailable || (!was && !now);
                if (row.unavailable) {
                    row.after = "Unavailable";
                }
                result.rows.push_back(std::move(row));
            }

            void enabled(line row, bool was, bool now) {
                row.key += "/enabled";
                row.label += " / Enabled";
                row.before = was ? "On" : "Off";
                row.after = now ? "On" : "Off";
                result.rows.push_back(std::move(row));
            }

            void scripts(const line &base, const ecs::keyed_list_hook &hook, value edit, value before, value after) {
                using groups = std::map<std::string, std::vector<value>>;
                const auto entries = [&](value component) {
                    groups all = {};
                    for (const value entry : component[hook.listMember]) {
                        all[identity(entry, hook)].push_back(entry);
                    }
                    return all;
                };
                groups prior = entries(before);
                groups current = entries(after);
                std::map<std::string, std::set<usize>> removed = {};
                for (const value change : edit["list"]) {
                    if (change.contains("removed")) {
                        removed[identity(change, hook)].insert(static_cast<usize>(change["nth"].as_u64()));
                    }
                }
                const auto entry_row = [&](const std::string &id, usize nth, value left, value right) {
                    line row = base;
                    row.script = true;
                    row.key += core::json::array({id, nth}).to_string();
                    const auto name = right["class"].as_string(left["class"].as_string(id));
                    row.label = std::string(name);
                    if (prior[id].size() > 1 || current[id].size() > 1) {
                        row.label += std::format(" ({})", nth + 1);
                    }
                    return row;
                };
                std::map<std::string, usize> added = {};
                const auto add = [&](value entry) {
                    const auto id = identity(entry, hook);
                    const usize nth = prior[id].size() + added[id]++;
                    presence(entry_row(id, nth, {}, entry), false, true);
                };
                for (const value entry : edit["add"][hook.listMember]) {
                    add(entry);
                }
                for (const value change : edit["list"]) {
                    if (change.contains("add")) {
                        add(change["add"]);
                        continue;
                    }
                    const auto id = identity(change, hook);
                    const auto nth = static_cast<usize>(change["nth"].as_u64());
                    const auto &gone = removed[id];
                    const auto skipped = static_cast<usize>(std::distance(gone.begin(), gone.lower_bound(nth)));
                    const value old = nth < prior[id].size() ? prior[id][nth] : value{};
                    const value now = !gone.contains(nth) && nth - skipped < current[id].size()
                      ? current[id][nth - skipped] : value{};
                    const line row = entry_row(id, nth, old, now);
                    if (!old.is_valid() || !now.is_valid()) {
                        presence(row, old.is_valid(), now.is_valid());
                        continue;
                    }
                    const auto left = effective(old, hook);
                    const auto right = effective(now, hook);
                    if (!hook.enabledMember.empty() && change.contains(hook.enabledMember)) {
                        enabled(row, old[hook.enabledMember].as_bool(true), now[hook.enabledMember].as_bool(true));
                    }
                    const auto field = [&](std::string_view key) {
                        field_row(
                          row, key, left.root()[hook.fieldsMember][key], right.root()[hook.fieldsMember][key], nullptr,
                          entity_field(left.root(), hook, key), entity_field(right.root(), hook, key)
                        );
                    };
                    for (const auto member : change["set"].members()) {
                        field(member.key);
                    }
                    for (const auto key : change["clear"]) {
                        field(key.as_string());
                    }
                }
            }

            void components(const scene::part_difference &part, const line &base, bool root) {
                const value left = part.inherited->components.root();
                const value right = part.current->components.root();
                for (const auto [key, change] : part.edit.components.root().members()) {
                    const bool flip = key.ends_with(":off");
                    const auto type = flip ? key.substr(0, key.size() - 4) : key;
                    line row = base;
                    row.component = type;
                    row.key += core::json::array({type}).to_string();
                    row.placement = root && (type == "conjure.scene.name" || type == "conjure.scene.local_transform");
                    const auto id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(type)));
                    const auto *info = id.is_valid() && id.value != 0 && registry.is_available(id) ?
                      &registry.info(id) : nullptr;
                    const auto *hook = info ? info->serializer.keyedList : nullptr;
                    const value old = left[type];
                    const value now = right[type];
                    if (flip) {
                        row.label += " / " + title(type);
                        row.unavailable = !now.is_valid();
                        enabled(row, !left.contains(key), !right.contains(key));
                    } else if (hook && (change.contains("list") || change["add"].contains(hook->listMember))) {
                        scripts(row, *hook, change, old, now);
                    } else if (change.contains("set") && now.is_valid()) {
                        if (root) {
                            row.label = title(type);
                        }
                        properties(row, change["set"], old, now, info ? info->reflection : nullptr, "");
                    } else {
                        row.label = root ? title(type) : row.label + " / " + title(type);
                        row.unavailable = !now.is_valid() && !change.contains("removed");
                        presence(row, old.is_valid(), now.is_valid());
                    }
                }
            }

            void moved(line row, const scene::compared_part &left, const scene::compared_part &right) {
                row.key += "/place";
                const bool order = left.parent == right.parent;
                const bool paths = !order && left.parentName == right.parentName;
                const auto &from = paths ? left.parentHierarchy : left.parentName;
                const auto &to = paths ? right.parentHierarchy : right.parentName;
                row.before = "Under " + from;
                row.after = "Under " + to;
                row.oldPosition = left.position;
                row.newPosition = right.position;
                row.hint = order ? std::format("Moved in the Hierarchy. Still under {}.", to)
                                 : std::format("Moved in the Hierarchy from {} to {}.", from, to);
                result.rows.push_back(std::move(row));
            }

            void append(const scene::part_difference &part) {
                line row = {};
                row.key = path_key(part.edit.part);
                const auto &left = part.inherited;
                const auto &right = part.current;
                if (!left && !right) {
                    row.label = "Missing part";
                    presence(row, false, false);
                    return;
                }
                const auto &shown = right ? *right : *left;
                row.part = shown.hierarchy;
                row.label = shown.name;
                if (!left || !right) {
                    row.unavailable = !right && !part.edit.removed;
                    presence(row, left.has_value(), right.has_value());
                    return;
                }
                const bool root = part.edit.part == copy.root;
                if (part.movedOut || (part.edit.place && !root)) {
                    moved(row, *left, *right);
                }
                if (part.edit.prefab && !root) {
                    line kind = row;
                    kind.key += "/prefab";
                    kind.label += " / Prefab";
                    kind.before = "Inherited";
                    kind.after = part.edit.prefab->to_string();
                    result.rows.push_back(std::move(kind));
                }
                components(part, row, root);
            }
        };
    }

    comparison lines_of(const scene::copy_comparison &copy, const ecs::component_registry &registry) {
        presenter output{copy, registry};
        output.result.source = copy.sourceName;
        output.result.count = copy.count;
        output.result.nested = copy.root.size() > 1;
        for (const auto &link : copy.links) {
            output.links.emplace(link.number, &link);
        }
        for (const auto &part : copy.parts) {
            output.append(part);
        }
        for (line &row : output.result.rows) {
            if (row.unavailable) {
                row.hint = "Kept for a missing part or property. This change has no effect at present.";
            } else if (row.placement) {
                row.hint = "Revert All keeps the root name and placement.";
            } else if (row.hint.empty()) {
                row.hint = row.part;
                if (!row.component.empty()) {
                    row.hint += " / " + title(row.component);
                }
            }
        }
        // Placement never inflates the banner count. Retained entries without a live
        // target are last so they cannot be mistaken for a change somebody can see.
        const auto active = std::stable_partition(
          output.result.rows.begin(), output.result.rows.end(), [](const line &row) { return !row.unavailable; }
        );
        std::stable_partition(
          output.result.rows.begin(), active, [](const line &row) { return !row.placement; }
        );
        return std::move(output.result);
    }

    core::result<comparison> inspect(editor_context &context, ecs::entity root) {
        if (!context.play().is_editing()) {
            return support::not_available("Stop Play to compare a copy with its prefab.");
        }
        if (!support::steps_go_by_text(context)) {
            return support::not_available("This document has no connected prefab data to compare.");
        }
        const auto *instance = context.scene().world().get<const scene::prefab_instance>(root);
        if (!instance) {
            return support::invalid_args("Select the root of a prefab copy to see its changes.");
        }
        const auto *slot = instance->prefab.slot();
        if (slot && slot->componentValuesStripped.load(std::memory_order_acquire)) {
            return support::not_available("The prefab is incomplete. Load the missing components before comparing.");
        }
        const auto id = instance->prefab.id();
        auto copy = scene::compare_scene_copy(
          context.scene(), *context.kept_scene_text(), root, scene::published_prefabs(context.assets())
        );
        if (!copy.has_value()) {
            return support::not_available(std::string(copy.get_error().message()));
        }
        comparison result = lines_of(copy.value(), context.scene().world().registry());
        result.guid = context.scene().guid_of(root).value_or(core::uuid{}).to_string();
        const auto *database = context.asset_database();
        result.file = database ? database->asset_path_of(id).value_or(id.to_string()) : id.to_string();
        return result;
    }

    core::json::document comparison::describe() const {
        auto changes = document::array();
        for (const auto &row : rows) {
            changes.push_back(core::json::object({
              {"key", row.key}, {"part", row.part}, {"property", row.label}, {"component", row.component},
              {"prefab", row.before}, {"copy", row.after}, {"explanation", row.hint},
              {"prefabPosition", row.oldPosition}, {"copyPosition", row.newPosition},
              {"placement", row.placement}, {"local", row.local}, {"unavailable", row.unavailable}, {"list", row.list}
            }));
        }
        return core::json::object({
          {"guid", guid}, {"source", source}, {"path", file}, {"nested", nested}, {"overrides", count},
          {"changes", changes}
        });
    }
}
