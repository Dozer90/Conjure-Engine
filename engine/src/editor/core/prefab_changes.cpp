#include "editor/core/prefab_changes.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/prefab_draft.h"
#include "editor/core/property_display.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/script_build.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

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
#include <cmath>
#include <limits>
#include <map>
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

        namespace display = ui::display;
        using kind = core::reflect::field_kind;
        using operation = scene::copy_change::operation;

        struct appearance {
            kind type = kind::COUNT;
            const field_info *field = nullptr;
            std::string_view unit = {};
            bool colour = false;
            bool list = false;
            std::map<i64, std::string> choices = {};
        };

        [[nodiscard]] appearance script_display(editor_context *context, value entry, std::string_view key) {
            appearance style = {};
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (!context) {
                return style;
            }
            const auto name = entry["class"].as_string();
            const u64 hash = entry["hash"].is_number() ? entry["hash"].as_u64() :
              (name.empty() ? 0 : scripting::script_name_hash(name));
            const auto *scripts = context->scripts();
            const auto *runtime = context->scripting();
            const auto *type = scripts ? scripts->class_info(hash) : runtime ? runtime->classes().find(hash) : nullptr;
            const auto *field = type ? type->find_field(key) : nullptr;
            if (!field) {
                return style;
            }
            using script = scripting::script_field_kind;
            style.list = field->kind == script::LIST;
            switch (style.list ? field->elementKind : field->kind) {
                case script::FLOAT: style.type = kind::F32; break;
                case script::VEC2: style.type = kind::VEC2; break;
                case script::VEC3: style.type = kind::VEC3; break;
                case script::VEC4: style.type = kind::VEC4; break;
                case script::ASSET: style.type = kind::ASSET_REF; break;
                case script::QUAT: style.type = kind::QUAT; break;
                case script::ENTITY: style.type = kind::ENTITY; break;
                case script::COLOR: style.colour = true; break;
                case script::ENUM: {
                    style.type = kind::ENUM;
                    const auto names = field->meta.root()["enumNames"];
                    const auto numbers = field->meta.root()["enumValues"];
                    for (usize i = 0; i < std::min(names.size(), numbers.size()); ++i) {
                        style.choices.emplace(numbers[i].as_i64(), names[i].as_string());
                    }
                    break;
                }
                default: break;
            }
#else
            (void) context;
            (void) entry;
            (void) key;
#endif
            return style;
        }

        [[nodiscard]] std::string asset_text(editor_context *context, std::string_view id, std::string &hover) {
            const auto guid = core::uuid::parse(id);
            if (id.empty() || (guid && guid->is_null())) {
                return "None";
            }
            const auto *database = context ? context->asset_database() : nullptr;
            const auto record = database && guid ? database->find(*guid) : std::nullopt;
            if (!record) {
                return "Missing";
            }
            if (!hover.empty()) {
                hover += "\n";
            }
            hover += record->relativePath;
            if (record->status == assets::asset_record_status::MISSING_SOURCE) {
                return "Missing";
            }
            if (record->is_sub_asset() && !record->displayName.empty()) {
                return record->displayName;
            }
            const auto path = std::string_view(record->relativePath);
            return std::string(display::asset_stem(path.substr(path.find_last_of("/\\") + 1)));
        }

        [[nodiscard]] std::string angles(value item, bool precise) {
            const auto q = glm::normalize(math::quat(
              item[3].as_f32(), item[0].as_f32(), item[1].as_f32(), item[2].as_f32()
            ));
            const auto full = display::rotation_angles(q);
            auto degrees = precise ? full : display::short_angles(full, q);
            std::string text = {};
            for (usize i = 0; i < degrees.size(); ++i) {
                const auto number = precise ? degrees[i] : std::round(degrees[i] * 1000.0f) / 1000.0f;
                if (i != 0) {
                    text += "  ";
                }
                text += "XYZ"[i];
                text += ' ';
                text += display::detail::number_text(static_cast<f64>(number), true);
                text += display::DEGREES;
            }
            return text;
        }

        [[nodiscard]] document raw(value item) {
            return item.is_valid() ? document::from_value(item) : document{};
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
            editor_context *context = nullptr;
            comparison result = {};
            std::map<u32, const scene::comparison_link *> links = {};

            [[nodiscard]] std::string show(
              value item, appearance style, bool &local, std::string &hover, swatch &colour, bool precise = false
            ) const {
                if (!item.is_valid()) {
                    return "Absent";
                }
                if (item.is_array()) {
                    if (!style.list && style.type == kind::QUAT && item.size() == 4) {
                        return angles(item, precise);
                    }
                    if (!style.list && style.colour) {
                        const auto hex = display::detail::colour_text(item);
                        if (!hex.empty()) {
                            auto &bytes = colour.emplace();
                            bytes[3] = 255;
                            for (usize i = 0; i < item.size(); ++i) {
                                bytes[i] = static_cast<u8>(std::lround(static_cast<f64>(item[i].as_f32()) * 255.0));
                            }
                            return hex;
                        }
                    }
                    const auto unit = style.unit;
                    style.unit = {};
                    style.list = false;
                    std::string text = "[";
                    for (const value element : item) {
                        if (text.size() > 1) {
                            text += ", ";
                        }
                        swatch child = {};
                        text += show(element, style, local, hover, child, precise);
                    }
                    return text + "]" + std::string(unit);
                }
                if (style.type == kind::ASSET_REF) {
                    return asset_text(context, item.as_string(), hover);
                }
                if (style.type == kind::ENTITY) {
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
                if (item.is_bool()) {
                    return item.as_bool() ? "On" : "Off";
                }
                if (style.type == kind::ENUM) {
                    if (style.field && style.field->enumType) {
                        const auto &info = *style.field->enumType;
                        const auto name = item.is_string() ? std::string(item.as_string()) :
                          info.format_value(item.as_i64()).value_or("");
                        if (!name.empty()) {
                            return display::choice_label(info, name);
                        }
                    }
                    if (const auto found = style.choices.find(item.as_i64()); found != style.choices.end()) {
                        return found->second;
                    }
                    if (item.is_string()) {
                        return display::sentence_words(item.as_string());
                    }
                }
                if (item.is_string()) {
                    return std::string(item.as_string());
                }
                if (item.is_number()) {
                    const auto unit = display::unit_of(style.field);
                    const bool single = style.type == kind::F32 || style.type == kind::VEC2 ||
                      style.type == kind::VEC3 || style.type == kind::VEC4 || style.colour;
                    if (unit.isAngle || single) {
                        f64 number = (single ? static_cast<f64>(item.as_f32()) : item.as_f64()) * unit.scale;
                        if (single && !unit.isAngle) {
                            // Three decimals, as an angle has. The whole number shows on hover.
                            if (!precise && std::abs(number) >= 0.001 && std::abs(number) < 1.0e9) {
                                number = std::round(number * 1000.0) / 1000.0;
                            }
                            return display::detail::number_text(static_cast<f64>(static_cast<f32>(number)), true) +
                              std::string(style.unit);
                        }
                        if (!precise && unit.isAngle && std::abs(number - std::round(number)) < 1.0e-5) {
                            number = std::round(number);
                        }
                        if (single && !precise &&
                            std::abs(number) <= static_cast<f64>(std::numeric_limits<f32>::max())) {
                            number = static_cast<f64>(static_cast<f32>(number));
                        }
                        return display::detail::number_text(number, single && !precise) +
                          std::string(unit.isAngle ? unit.unit : style.unit);
                    }
                    return display::value_text(item) + std::string(style.unit);
                }
                return document::from_value(item).to_string();
            }

            void field_row(
              line row,
              std::string_view path,
              value before,
              value after,
              appearance style,
              std::string_view owner = {}
            ) {
                row.target.action = operation::FIELD;
                row.target.field = path;
                row.key += core::json::array({path}).to_string();
                const auto leaf = path.substr(path.rfind('.') + 1);
                if (row.component == "conjure.scene.name" && path == "value") {
                    if (!row.placement) {
                        row.label += " / Name";
                    }
                } else {
                    row.label += " / " + display::property_label(owner, leaf);
                }
                if ((row.component == "conjure.renderer.light" &&
                     (path == "lightData.range" || path == "lightData.innerRange")) ||
                    (row.component == "conjure.scene.local_transform" && path == "position")) {
                    style.unit = " m";
                } else if (owner == "conjure.renderer.skylight") {
                    style.unit = display::sky_unit(leaf);
                }
                row.list = style.list || ((before.is_array() || after.is_array()) &&
                  !style.colour && style.type != kind::QUAT);
                row.prefabValue = raw(before);
                row.copyValue = raw(after);
                bool ignored = false;
                row.before = show(before, style, ignored, row.beforeHint, row.beforeColour);
                row.after = show(after, style, row.local, row.afterHint, row.afterColour);
                std::string file = {};      // the hint has it already
                row.beforeWhole = show(before, style, ignored, file, row.beforeColour, true);
                row.afterWhole = show(after, style, ignored, file, row.afterColour, true);
                if (row.before == row.after && row.prefabValue.to_string() != row.copyValue.to_string()) {
                    row.before = row.beforeWhole;
                    row.after = row.afterWhole;
                }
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
                        appearance style = {};
                        style.field = field;
                        style.type = field ? field->value_kind() : kind::COUNT;
                        style.list = field && field->is_array();
                        style.colour = display::names_colour(key);
                        field_row(row, path, before[key], after[key], style, type ? type->name : row.component);
                    }
                }
            }

            void presence(line row, bool was, bool now) {
                row.prefabValue = raw(core::json::array({was}).root()[0]);
                row.copyValue = raw(core::json::array({now}).root()[0]);
                row.before = was ? "Present" : "Absent";
                row.after = now ? (was ? "Present" : "Added") : (was ? "Removed" : "Unavailable");
                row.unavailable = row.unavailable || (!was && !now);
                if (row.unavailable) {
                    row.after = "Unavailable";
                }
                result.rows.push_back(std::move(row));
            }

            void enabled(line row, bool was, bool now) {
                row.target.action = operation::ENABLED;
                row.key += "/enabled";
                row.label += " / Enabled";
                row.prefabValue = raw(core::json::array({was}).root()[0]);
                row.copyValue = raw(core::json::array({now}).root()[0]);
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
                usize entryIndex = 0;
                const auto entry_row = [&](const std::string &id, usize nth, value left, value right) {
                    line row = base;
                    row.script = true;
                    row.icon = "component.script";
                    row.target.entry = entryIndex++;
                    row.key += core::json::array({id, nth}).to_string();
                    const auto name = right["class"].as_string(left["class"].as_string(id));
                    row.label = display::script_title(name);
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
                        auto style = script_display(context, now, key);
                        if (entity_field(left.root(), hook, key) || entity_field(right.root(), hook, key)) {
                            style.type = kind::ENTITY;
                        }
                        field_row(row, key, left.root()[hook.fieldsMember][key],
                          right.root()[hook.fieldsMember][key], style);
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
                    row.target.component = type;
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
                        row.label += " / " + display::component_title(type);
                        row.unavailable = !now.is_valid();
                        enabled(row, !left.contains(key), !right.contains(key));
                    } else if (hook && (change.contains("list") || change["add"].contains(hook->listMember))) {
                        scripts(row, *hook, change, old, now);
                    } else if (change.contains("set") && now.is_valid()) {
                        if (root) {
                            row.label = display::component_title(type);
                        }
                        properties(row, change["set"], old, now, info ? info->reflection : nullptr, "");
                    } else {
                        const auto name = display::component_title(type);
                        row.label = root ? name : row.label + " / " + name;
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
                row.prefabValue = core::json::object({
                  {"parent", path_key(left.parent)}, {"position", left.position}
                });
                row.copyValue = core::json::object({
                  {"parent", path_key(right.parent)}, {"position", right.position}
                });
                row.oldPosition = left.position;
                row.newPosition = right.position;
                row.hint = order ? std::format("Moved in the Hierarchy. Still under {}.", to)
                                 : std::format("Moved in the Hierarchy from {} to {}.", from, to);
                result.rows.push_back(std::move(row));
            }

            void append(const scene::part_difference &part) {
                line row = {};
                row.target.part = part.edit.part;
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
                // The icon the Hierarchy gives the object.
                const bool isCopy = shown.prefab != assets::asset_id{} && part.edit.part != copy.root;
                row.icon = isCopy ? "entity.prefab" :
                  shown.components.root().contains("conjure.renderer.camera") ? "entity.camera" : "entity.group";
                if (!left || !right) {
                    row.target.action = left ? operation::REMOVE_PART : operation::ADD_PART;
                    row.target.below = part.below;
                    row.unavailable = !right && !part.edit.removed;
                    presence(row, left.has_value(), right.has_value());
                    return;
                }
                const bool root = part.edit.part == copy.root;
                if (part.movedOut || (part.edit.place && !root)) {
                    line move = row;
                    move.target.action = part.movedOut ? operation::MOVE_OUT : operation::MOVE;
                    moved(std::move(move), *left, *right);
                }
                if (part.edit.prefab && !root) {
                    line source = row;
                    source.target.action = operation::SOURCE;
                    source.key += "/prefab";
                    source.label += " / Prefab";
                    const auto from = left->prefab.to_string();
                    const auto to = part.edit.prefab->to_string();
                    source.prefabValue = raw(core::json::array({from}).root()[0]);
                    source.copyValue = raw(core::json::array({to}).root()[0]);
                    source.before = asset_text(context, from, source.beforeHint);
                    source.after = asset_text(context, to, source.afterHint);
                    result.rows.push_back(std::move(source));
                }
                components(part, row, root);
            }
        };
    }

    comparison lines_of(
      const scene::copy_comparison &copy, const ecs::component_registry &registry, editor_context *context
    ) {
        presenter output{copy, registry, context};
        output.result.source = copy.sourceName;
        output.result.count = copy.count;
        output.result.nested = copy.root.size() > 1 || (context && context->editing_prefab());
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
                row.hint = output.result.apply_hint();
            } else if (row.hint.empty()) {
                row.hint = row.part;
                if (!row.component.empty()) {
                    row.hint += " / " + display::component_title(row.component);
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

    core::status check_source(editor_context &context, const assets::asset_id &id) {
        const auto *database = context.asset_database();
        if (!database) {
            return support::not_available("Open a project first.");
        }
        CONJURE_TRY_ASSIGN(const auto file, support::read_source(*database, id));
        const auto record = database->find(id);
        const auto hash = core::hash::fnv1a64(file.bytes);
        if (!record || record->sourceHash != (hash == 0 ? 1 : hash)) {
            return core::make_error(
              protocol_error_code::STALE_STATE, "'{}' changed. Wait for it to reload and check the list.", file.path
            );
        }
        return core::status::success();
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
        comparison result = lines_of(copy.value(), context.scene().world().registry(), &context);
        result.guid = context.scene().guid_of(root).value_or(core::uuid{}).to_string();
        const auto *database = context.asset_database();
        result.file = database ? database->asset_path_of(id).value_or(id.to_string()) : id.to_string();
        result.writable = database && support::require_writable(context, result.file).has_value();
        return result;
    }

    bool comparison::may_apply(const line &row) const noexcept {
        return writable && !row.unavailable && !row.local &&
          (!row.placement || (!nested && row.target.field != "position"));
    }

    bool comparison::may_apply_all() const {
        if (!writable) {
            return false;
        }
        return count != 0 || std::ranges::any_of(rows, [this](const line &row) {
            return row.placement && may_apply(row);
        });
    }

    std::string_view comparison::apply_hint() const noexcept {
        return nested ?
          "Apply All keeps the inner prefab's root name, position, rotation, and scale. "
          "Revert All keeps this copy's root values." :
          "Apply All writes the root name, position, rotation, and scale. Position alone does not enable Apply. "
          "Revert All keeps this copy's root values.";
    }

    core::json::document comparison::describe() const {
        auto changes = document::array();
        for (const auto &row : rows) {
            changes.push_back(core::json::object({
              {"key", row.key}, {"part", row.part}, {"property", row.label}, {"component", row.component},
              {"prefab", row.before}, {"copy", row.after}, {"explanation", row.hint},
              {"prefabValue", row.prefabValue}, {"copyValue", row.copyValue},
              {"prefabPath", row.beforeHint}, {"copyPath", row.afterHint},
              {"prefabPosition", row.oldPosition}, {"copyPosition", row.newPosition},
              {"canApply", may_apply(row)}, {"canRevert", !row.unavailable},
              {"placement", row.placement}, {"local", row.local}, {"unavailable", row.unavailable}, {"list", row.list}
            }));
        }
        return core::json::object({
          {"guid", guid}, {"source", source}, {"path", file}, {"nested", nested}, {"overrides", count},
          {"changes", changes}
        });
    }
}
