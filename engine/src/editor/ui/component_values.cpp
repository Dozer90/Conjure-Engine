#include "editor/ui/component_values.h"

#include "editor/core/component_access.h"
#include "editor/core/sprite_choices.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/panels/script_rows.h"
#include "editor/ui/sprite_rows.h"

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace conjure::editor::ui::component_values {
    namespace {
        using core::json::document;
        using core::json::value;
        using core::json::object;
        using core::reflect::field_kind;

        constexpr std::string_view COPY = "Copy Component Values";
        constexpr std::string_view PASTE = "Paste Component Values";
        constexpr std::string_view ADD = "Paste Component Values as New";
        constexpr std::string_view MARKER = "conjureComponentValues";

        // Do not intern arbitrary clipboard text, accept aliases, or offer internal scene components.
        [[nodiscard]] ecs::component_id component(editor_context &context, std::string_view type) {
            const auto &registry = context.components();
            const auto id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(type)));
            if (type.empty() || !registry.is_available(id) || entity_level_component(context.scene(), id)) {
                return {};
            }
            const auto &info = registry.info(id);
            return access::is_editable(info) && info.name.view() == type ? id : ecs::component_id{};
        }

        struct notices {
            std::set<std::string> missing = {};
            std::set<std::string> removed = {};

            void asset(editor_context &context, std::string_view field, const value &reference) {
                const auto id = core::uuid::parse(reference.as_string());
                if (id && !id->is_null() &&
                  (!context.asset_database() || !context.asset_database()->find(*id))) {
                    missing.insert(std::format("{} ({})", field, reference.as_string()));
                }
            }

            void report(const std::set<std::string> &names, std::string_view label) const {
                if (names.empty()) {
                    return;
                }
                std::string list = {};
                for (const auto &name : names) {
                    if (!list.empty()) {
                        list += ", ";
                    }
                    list += name;
                }
                CONJURE_LOG_WARN(LOG_EDITOR, "{} {}", label, list);
            }
        };

        [[nodiscard]] document marked(std::string_view type, const value &data, bool enabled) {
            return object({{MARKER, 1}, {"type", type}, {"value", data}, {"enabled", enabled}});
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        using scripting::script_field_kind;

        [[nodiscard]] bool entity_field(const value &entry, const scripting::script_field_info *field,
          std::string_view name) {
            if (field != nullptr) {
                return field->kind == script_field_kind::ENTITY ||
                  (field->kind == script_field_kind::LIST && field->elementKind == script_field_kind::ENTITY);
            }
            const auto marks = entry["entityFields"];
            return std::any_of(marks.begin(), marks.end(), [name](const auto mark) {
                return mark.as_string() == name;
            });
        }

        // A packed handle could point at an unrelated live object in another editor. None travels as
        // null, a lost link as "missing", and a live link as a guid. Apply this to list elements too.
        [[nodiscard]] document script_copy(editor_context &context, const value &entry) {
            const auto hash = entry["hash"].as_u64();
            const auto *type = script_class_of(context, hash);
            auto fields = document::object();
            auto marks = document::array();
            const auto encode = [&](const value &item) {
                const auto handle = ecs::entity::from_u64(item.as_u64());
                if (handle.is_null()) {
                    return document{};
                }
                const auto guid = context.scene().guid_of(handle);
                return core::json::init_value(guid ? guid->to_string() : "missing").to_document();
            };
            for (const auto &[name, item] : entry["fields"].members()) {
                const auto *field = type ? type->find_field(name) : nullptr;
                if (!entity_field(entry, field, name)) {
                    fields.set(name, item);
                    continue;
                }
                marks.push_back(name);
                if (item.is_array()) {
                    auto list = document::array();
                    for (const auto element : item) {
                        list.push_back(encode(element));
                    }
                    fields.set(name, list);
                } else {
                    fields.set(name, encode(item));
                }
            }
            return object({
              {"class", entry["class"]}, {"hash", hash}, {"fields", fields}, {"entityFields", marks},
            });
        }

        // A legacy file can have several occurrences. Replace only the one whose menu was used.
        [[nodiscard]] std::optional<usize> index_of(const value &scripts, script_key key) {
            for (usize i = 0; i < scripts.size(); ++i) {
                if (scripts[i]["hash"].as_u64() == key.hash) {
                    if (key.turn == 0) {
                        return i;
                    }
                    --key.turn;
                }
            }
            return {};
        }
#endif

        void copy(editor_context &context, std::string_view section, const script_key &script) {
            const auto guid = context.selection().primary();
            const auto &scene = context.scene();
            const auto entity = scene.find_guid(guid);
            const auto id = component(context, section);
            if (!id.is_valid() || entity.is_null()) {
                return;
            }
            const auto read = access::read_component(scene, entity, id);
            if (!read.has_value()) {
                return;
            }
            auto text = marked(section, read.value().root(), scene.world().is_component_enabled(entity, id));
            if (section == SCRIPT_SECTION) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                const auto scripts = read.value().root()["scripts"];
                const auto index = index_of(scripts, script);
                if (!index) {
                    return;
                }
                const auto entry = scripts[*index];
                text = marked(section, script_copy(context, entry).root(), entry["enabled"].as_bool(true));
#else
                (void) script;
                return;
#endif
            } else if (section == sprite_rows::PICTURE && sprite_rows::paired(context, guid)) {
                const auto pose = component(context, sprite_rows::ANIMATION);
                const auto data = access::read_component(scene, entity, pose);
                if (!data.has_value()) {
                    return;
                }
                text.set("animation", data.value());
                text.set("animationEnabled", scene.world().is_component_enabled(entity, pose));
            }
            kit::set_clipboard_text(text.to_string(true));
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // Generation zero is never issued. A missing reference must neither alias a live object
        // at the same index nor become the all-zero None value.
        [[nodiscard]] std::optional<u64> resolve_object(editor_context &context, std::string_view field,
          const value &source, notices &notes) {
            if (source.is_null() || (source.is_integer() && source.as_u64(1) == 0)) {
                return u64{0};
            }
            const auto guid = core::uuid::parse(source.as_string());
            if (!guid && source.as_string() != "missing") {
                return {};     // in particular, never import a packed handle from Copy as JSON
            }
            if (guid) {
                const auto target = context.scene().find_guid(*guid);
                if (!target.is_null()) {
                    return target.to_u64();
                }
            }
            notes.missing.insert(std::format("{} ({})", field, source.as_string()));
            return ecs::entity{1, 0}.to_u64();
        }

        // Build a fresh entry. Never import another instance's lifecycle state or field positions.
        [[nodiscard]] std::optional<document> script_data(editor_context &context, const value &entry, notices &notes) {
            const auto hash = entry["hash"].as_u64();
            const auto name = entry["class"].as_string();
            if (!context.scripting() || !entry["hash"].is_integer() || hash == 0 || !entry["class"].is_string() ||
              (!name.empty() && scripting::script_name_hash(name) != hash) || !entry["fields"].is_object() ||
              (entry.contains("entityFields") && !entry["entityFields"].is_array())) {
                return {};
            }
            // Even after a field changes type or goes away, a marked object handle from bare JSON is unsafe.
            for (const auto mark : entry["entityFields"]) {
                if (!mark.is_string() || mark.as_string().empty()) {
                    return {};
                }
                const auto item = entry["fields"][mark.as_string()];
                const auto packed = [](const value &part) {
                    return part.is_number() && part.as_u64(1) != 0;
                };
                if (packed(item) || (item.is_array() && std::any_of(item.begin(), item.end(), packed))) {
                    return {};
                }
            }
            const auto *type = script_class_of(context, hash);
            auto fields = document::object();
            auto marks = document::array();
            for (const auto &[key, item] : entry["fields"].members()) {
                const auto *field = type ? type->find_field(key) : nullptr;
                if (type && !field) {
                    notes.removed.emplace(key);
                    continue;
                }
                auto part = document::from_value(item);
                if (entity_field(entry, field, key)) {
                    marks.push_back(key);
                    if (item.is_array()) {
                        part = document::array();
                        for (const auto element : item) {
                            const auto resolved = resolve_object(context, key, element, notes);
                            if (!resolved) {
                                return {};
                            }
                            part.push_back(*resolved);
                        }
                    } else {
                        const auto resolved = resolve_object(context, key, item, notes);
                        if (!resolved) {
                            return {};
                        }
                        part = core::json::init_value(*resolved).to_document();
                    }
                }
                if (field != nullptr) {
                    if (!prepare_script_paste(*field, part) || !fits_script_field(*field, part.root())) {
                        return {};
                    }
                    if (field->kind == script_field_kind::ASSET) {
                        notes.asset(context, key, item);
                    } else if (field->kind == script_field_kind::LIST &&
                      field->elementKind == script_field_kind::ASSET) {
                        for (const auto element : item) {
                            notes.asset(context, key, element);
                        }
                    }
                }
                fields.set(key, part);
            }
            return object({{"hash", hash}, {"class", name}, {"fields", fields}, {"entityFields", marks}});
        }
#endif

        // Keep surviving siblings when a nested member has gone, including inside a fixed-size list.
        // Only trim where the command's own check found unknown members. Custom readers own their shape.
        [[nodiscard]] document current_fields(editor_context &context, const core::reflect::type_info *type,
          const value &data, notices &notes, bool trim, std::string_view prefix = {}) {
            if (data.is_array()) {
                auto items = document::array();
                for (const auto item : data) {
                    items.push_back(current_fields(context, type, item, notes, trim, prefix));
                }
                return items;
            }
            if (!type || !data.is_object()) {
                return document::from_value(data);
            }
            auto result = document::object();
            for (const auto &[name, item] : data.members()) {
                const auto *field = type->find_field(name);
                if (!field && trim) {
                    notes.removed.insert(std::format("{}{}", prefix, name));
                    continue;
                }
                if (field && field->value_kind() == field_kind::STRUCT && field->structType) {
                    const auto path = std::format("{}{}.", prefix, name);
                    result.set(name, current_fields(context, field->structType, item, notes, trim, path));
                    continue;
                }
                if (field && field->value_kind() == field_kind::ASSET_REF) {
                    const auto path = std::format("{}{}", prefix, name);
                    if (item.is_array()) {
                        for (const auto element : item) {
                            notes.asset(context, path, element);
                        }
                    } else {
                        notes.asset(context, path, item);
                    }
                }
                result.set(name, item);
            }
            return result;
        }

        [[nodiscard]] document component_data(editor_context &context, ecs::component_id id,
          const value &data, notices &notes) {
            const auto &info = context.components().info(id);
            auto result = current_fields(context, info.reflection, data, notes,
              access::unknown_member(info, data).has_value());
            // A joint with no partner and toWorld off already has a Missing Object row.
            if (info.name.view() == "conjure.physics.joint" && data["toWorld"].is_bool() &&
              !data["toWorld"].as_bool()) {
                const auto other = data["other"];
                const auto guid = core::uuid::parse(other.as_string());
                if (other.is_null() || (guid && context.scene().find_guid(*guid).is_null())) {
                    result.set("other", nullptr);
                    notes.missing.insert(std::format("Other ({})", other.as_string("missing")));
                }
            }
            return result;
        }

        struct batch {
            std::vector<command_request> steps = {};
            document sets = document::array();
            sprite_choices::changes memories = {};

            void write(std::string_view guid, std::string_view type, const document &data, bool enabled,
              const ecs::component_info &info, bool add) {
                if (add) {
                    auto args = object({{"entity", guid}, {"type", type}, {"value", data}});
                    if (info.is_switchable()) {
                        args.set("enabled", enabled);
                    }
                    steps.push_back({"component.add", std::move(args)});
                    return;
                }
                if (!info.is_tag()) {
                    sets.push_back(object({{"entity", guid}, {"path", type}, {"value", data}}));
                }
                if (info.is_switchable()) {
                    steps.push_back({"component.set_enabled", object({
                      {"entity", guid}, {"type", type}, {"enabled", enabled},
                    })});
                }
            }
        };

        [[nodiscard]] bool prepare_pose(editor_context &context, batch &edits, core::uuid target,
          const value &packet, const document &pose, ecs::component_id animation, bool adding) {
            const auto &scene = context.scene();
            const auto entity = scene.find_guid(target);
            const bool present = scene.world().has_raw(entity, animation);
            if (packet.contains("animation")) {
                edits.write(target.to_string(), sprite_rows::ANIMATION, pose, packet["animationEnabled"].as_bool(),
                  context.components().info(animation), !present);
            } else if (present && !adding) {
                // As for unticking Animated, remember the clip against the picture it came from.
                const auto current = access::read_component(scene, entity, animation);
                const auto picture = access::read_component(scene, entity, component(context, sprite_rows::PICTURE));
                if (!current.has_value() || !picture.has_value()) {
                    return false;
                }
                const auto clip = current.value().root()["clip"].as_string();
                const auto texture = core::uuid::parse(picture.value().root()["texture"].as_string());
                if (!clip.empty() && clip != core::string_id{}.to_string()) {
                    const auto key = sprite_choices::key(context, target, texture.value_or(core::uuid{}));
                    edits.memories[{target, key}] = clip;
                    edits.sets.push_back(object({
                      {"entity", target.to_string()}, {"path", std::format("{}.clip", sprite_rows::ANIMATION)},
                      {"value", core::string_id{}.to_string()},
                    }));
                }
            }
            return true;
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        [[nodiscard]] bool holds_script(editor_context &context, ecs::entity target, u64 hash) {
            const auto *runtime = context.scripting();
            const auto &world = std::as_const(context.scene().world());
            const auto *scripts = world.get<scripting::script_component>(target);
            if (!scripts || !runtime) {
                return false;
            }
            const auto *set = runtime->store().find(scripts->setHandle);
            return set && std::ranges::any_of(set->entries, [hash](const auto &entry) {
                return entry.classHash == hash;     // including missing classes and switched-off instances
            });
        }

        [[nodiscard]] bool prepare_script(editor_context &context, batch &edits, core::uuid target,
          const document &data, ecs::component_id id, script_key key, bool enabled, bool adding) {
            const auto &scene = context.scene();
            const auto entity = scene.find_guid(target);
            const bool present = scene.world().has_raw(entity, id);
            auto scripts = document::array();
            if (present) {
                const auto old = access::read_component(scene, entity, id);
                if (!old.has_value()) {
                    return false;
                }
                scripts = document::from_value(old.value().root()["scripts"]);
            }
            if (adding) {
                if (scripts.root().size() >= scripting::MAX_SCRIPTS_PER_ENTITY) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "Cannot paste. The object has the maximum number of scripts.");
                    return false;
                }
                auto entry = data;
                if (!enabled) {
                    entry.set("enabled", false);
                }
                scripts.push_back(entry);
                edits.write(target.to_string(), SCRIPT_SECTION, object({{"scripts", scripts}}), true,
                  context.components().info(id), !present);
                return true;
            }
            const auto index = index_of(scripts.root(), key);
            if (!index) {
                return false;
            }
            const auto entry = scripts.root()[*index];
            auto updated = document::from_value(entry);
            updated.set("fields", data.root()["fields"]);
            updated.set("entityFields", data.root()["entityFields"]);
            updated.set("enabled", enabled);
            if (!scripts.set_pointer(std::format("/{}", *index), updated)) {
                return false;
            }
            edits.write(target.to_string(), SCRIPT_SECTION, object({{"scripts", scripts}}), true,
              context.components().info(id), false);
            return true;
        }
#endif

        [[nodiscard]] bool has(editor_context &context, ecs::entity entity, ecs::component_id id, const value &packet) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (packet["type"].as_string() == SCRIPT_SECTION) {
                return holds_script(context, entity, packet["value"]["hash"].as_u64());
            }
#else
            (void) packet;
#endif
            return context.scene().world().has_raw(entity, id);
        }

        void paste(editor_context &context, const value &packet, script_key script, bool adding) {
            const auto type = packet["type"].as_string();
            const auto id = component(context, type);
            const bool enabled = packet["enabled"].as_bool();
            const auto animation = component(context, sprite_rows::ANIMATION);
            if (!id.is_valid() || (adding && id == context.scene().ids().localTransform) ||
              (packet.contains("animation") && !animation.is_valid())) {
                return;
            }
            notices notes = {};
            document data = {};
            if (type == SCRIPT_SECTION) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                auto entry = script_data(context, packet["value"], notes);
                if (!entry || (!adding && entry->root()["hash"].as_u64() != script.hash)) {
                    return;
                }
                data = std::move(*entry);
#else
                (void) script;
                return;
#endif
            } else {
                data = component_data(context, id, packet["value"], notes);
            }
            const auto pose = packet.contains("animation") ?
              component_data(context, animation, packet["animation"], notes) : document{};
            batch edits = {};
            usize skipped = 0;
            for (const auto &guid : context.selection().guids()) {
                const auto entity = context.scene().find_guid(guid);
                if (entity.is_null() || has(context, entity, id, packet) == adding) {
                    ++skipped;
                    continue;
                }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                if (type == SCRIPT_SECTION) {
                    if (!prepare_script(context, edits, guid, data, id, script, enabled, adding)) {
                        return;
                    }
                    continue;
                }
#endif
                edits.write(guid.to_string(), type, data, enabled, context.components().info(id), adding);
                if (type == sprite_rows::PICTURE && animation.is_valid() &&
                  !prepare_pose(context, edits, guid, packet, pose, animation, adding)) {
                    return;
                }
            }
            if (edits.sets.root().size() != 0) {
                edits.steps.push_back({"component.set_many", object({{"sets", edits.sets}})});
            }
            if (!entity_menu::edit_selection(context, adding ? ADD : PASTE, edits.steps)) {
                return;
            }
            sprite_choices::remember(context, edits.memories);
            notes.report(notes.removed, "Paste skipped fields no longer present:");
            notes.report(notes.missing, "Pasted with missing references:");
            if (skipped != 0) {
                CONJURE_LOG_INFO(LOG_EDITOR, "Paste skipped {} {}.", skipped, skipped == 1 ? "object" : "objects");
            }
        }

        // Copy as JSON usually has no type. Only the pair and the script wrapper identify their type.
        [[nodiscard]] document unpack(const value &root) {
            if (root.contains(MARKER)) {
                if (!root[MARKER].is_integer() || root[MARKER].as_i64() != 1 || !root["enabled"].is_bool() ||
                  !root["value"].is_object() || !root["type"].is_string()) {
                    return {};
                }
                if (root.contains("animation") || root.contains("animationEnabled")) {
                    if (root["type"].as_string() != sprite_rows::PICTURE || !root["animation"].is_object() ||
                      !root["animationEnabled"].is_bool() || root.size() != 6) {
                        return {};
                    }
                } else if (root.size() != 4) {
                    return {};
                }
                return document::from_value(root);
            }
            const auto enabled = root["enabled"];
            if (root.size() == 3 && root["sprite"].is_object() && root["sprite_animation"].is_object() &&
              enabled["sprite"].is_bool() && enabled["sprite_animation"].is_bool()) {
                auto both = marked(sprite_rows::PICTURE, root["sprite"], enabled["sprite"].as_bool());
                both.set("animation", root["sprite_animation"]);
                both.set("animationEnabled", enabled["sprite_animation"]);
                return both;
            }
            const auto scripts = root["scripts"];
            if (root.size() == 1 && scripts.is_array() && scripts.size() == 1) {
                const auto entry = scripts[0];
                if (!entry.contains("enabled") || entry["enabled"].is_bool()) {
                    return marked(SCRIPT_SECTION, entry, entry["enabled"].as_bool(true));
                }
            }
            return {};
        }
    }

    document read(editor_context &context) {
        const auto parsed = document::parse(kit::clipboard_text());
        if (!parsed.has_value() || !parsed.value().root().is_object()) {
            return {};
        }
        auto text = unpack(parsed.value().root());
        const auto packet = text.root();
        const auto type = packet["type"].as_string();
        const auto id = component(context, type);
        if (!id.is_valid()) {
            return {};
        }
        if (type == SCRIPT_SECTION) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            notices silent = {};
            if (!script_data(context, packet["value"], silent)) {
                return {};
            }
#else
            return {};
#endif
        } else {
            const auto &info = context.components().info(id);
            if (packet["value"].size() == 0 && !info.is_tag() && info.reflection && !info.reflection->fields.empty()) {
                return {};
            }
        }
        return text;
    }

    bool draw(editor_context &context, const document &clipboard, inspector_selection *selection,
      std::string_view section, const script_key &script) {
        const auto packet = clipboard.root();
        const auto type = packet["type"].as_string();
        const auto id = component(context, type);
        const bool available = id.is_valid();
        if (!section.empty()) {
            if (kit::menu_item(COPY, {.label = COPY, .enabled = !selection}) && !selection) {
                copy(context, section, script);
            }
            if (selection) {
                (void) kit::tooltip(SINGLE_OBJECT_HINT);
            }
            const bool same = available && type == section &&
              (section != SCRIPT_SECTION || script.hash == packet["value"]["hash"].as_u64());
            if (kit::menu_item(PASTE, {.label = PASTE, .enabled = same}) && same) {
                if (!selection || selection->ready(context)) {
                    paste(context, packet, script, false);
                }
                return true;
            }
        }
        const bool transform = available && id == context.scene().ids().localTransform;
        const bool allowed = available && !transform &&
          std::ranges::any_of(context.selection().guids(), [&](const auto &guid) {
              const auto entity = context.scene().find_guid(guid);
              return !entity.is_null() && !has(context, entity, id, packet);
          });
        if (kit::menu_item(ADD, {.label = ADD, .enabled = allowed}) && allowed) {
            if (!selection || selection->ready(context)) {
                paste(context, packet, script, true);
            }
            return true;
        }
        if (!allowed && available) {
            if (type == SCRIPT_SECTION && !selection) {
                const auto &scene = context.scene();
                const auto target = scene.find_guid(context.selection().primary());
                (void) kit::tooltip(std::format("'{}' already has the script '{}'.",
                  scene.name_of(target).view(), packet["value"]["class"].as_string()));
            } else {
                (void) kit::tooltip(transform ? "Transform cannot be added as new." :
                  selection ? "All selected objects already have it." : "This object already has it.");
            }
        }
        return false;
    }
}
