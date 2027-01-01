#include "scene/prefab_values.h"

#include "scene/archive_tools.h"

#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/serialization.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::scene;

namespace {

    namespace json = core::json;
    using json::document;
    using json::value;
    using conjure::scene::detail::prefab_list_key;
    using conjure::scene::detail::prefab_values;
    using reference_table = std::span<const numbered_reference>;
    using list_changes = std::map<prefab_list_key, value>;

    [[nodiscard]] const ecs::component_info *component(const ecs::component_registry &registry, std::string_view name) {
        const auto id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(name)));
        return id.is_valid() && registry.info(id).name.view() == name ? &registry.info(id) : nullptr;
    }

    [[nodiscard]] std::string_view switched(std::string_view name) {
        return name.ends_with(ecs::OFF_TAG_SUFFIX) ? name.substr(0, name.size() - ecs::OFF_TAG_SUFFIX.size())
                                                   : std::string_view{};
    }

    [[nodiscard]] bool can_switch(value part, std::string_view name, const ecs::component_registry &registry) {
        const auto *info = component(registry, name);
        // An unloaded type and its switch travel together as text.
        return part.contains(name) && (info == nullptr || info->is_switchable());
    }

    void missed(std::vector<std::string> *unapplied, std::string_view name) {
        if (unapplied != nullptr) {
            unapplied->emplace_back(name);
        }
    }

    [[nodiscard]] bool listed(value names, std::string_view key) {
        return std::any_of(names.begin(), names.end(), [key](value name) { return name.as_string() == key; });
    }

    [[nodiscard]] document names_array(const std::set<std::string_view> &names) {
        auto list = document::array();
        for (const auto name : names) {
            list.push_back(name);
        }
        return list;
    }

    // Fields of a keyed entry are values in their own right. A clear removes the written value so the
    // class default applies. Keep reference names for fields the change doesn't touch.
    [[nodiscard]] document apply_entry(const ecs::keyed_list_hook &hook, value entry, value change) {
        auto result = document::from_value(entry);
        auto fields = document::from_value(entry[hook.fieldsMember]);
        const auto set = change["set"];
        const auto clear = change["clear"];
        for (const auto [key, item] : set.members()) {
            fields.set(key, item);
        }
        for (const auto key : clear) {
            fields.erase(key.as_string());
        }
        result.set(hook.fieldsMember, fields);
        if (!hook.enabledMember.empty() && change.contains(hook.enabledMember)) {
            if (change[hook.enabledMember].as_bool()) {
                result.erase(hook.enabledMember);
            } else {
                result.set(hook.enabledMember, false);
            }
        }
        if (!hook.entityFieldsMember.empty()) {
            std::set<std::string_view> names = {};
            for (const auto key : entry[hook.entityFieldsMember]) {
                if (!set.contains(key.as_string()) && !listed(clear, key.as_string())) {
                    names.insert(key.as_string());
                }
            }
            for (const auto key : change[hook.entityFieldsMember]) {
                if (set.contains(key.as_string())) {
                    names.insert(key.as_string());
                }
            }
            if (names.empty()) {
                result.erase(hook.entityFieldsMember);
            } else {
                result.set(hook.entityFieldsMember, names_array(names));
            }
        }
        return result;
    }

    [[nodiscard]] std::string entry_key(const ecs::keyed_list_hook &hook, value entry) {
        if (hook.uniqueKey != nullptr) {
            return std::to_string(hook.uniqueKey(entry));
        }
        const auto key = entry[hook.keyMember];
        if (key.is_integer() && key.as_i64() >= 0) {
            return std::to_string(key.as_u64());
        }
        return document::from_value(key).to_canonical_string();
    }

    [[nodiscard]] list_changes index_changes(const ecs::keyed_list_hook &hook, value changes) {
        list_changes index = {};
        for (const auto row : changes) {
            if (!row.contains("add")) {
                index.emplace(prefab_list_key{entry_key(hook, row), row["nth"].as_u64()}, row);
            }
        }
        return index;
    }

    // When an instance added a script first, the prefab gaining it later must not produce two scripts or
    // silently discard either set of fields. Translate its explicit values to the same edits a person types.
    [[nodiscard]] std::optional<document> inherited_additions(
      const ecs::keyed_list_hook *hook, value inner, value edit, list_changes *local = nullptr
    ) {
        if (hook == nullptr || hook->uniqueKey == nullptr || !inner[hook->listMember].is_array()) {
            return std::nullopt;
        }
        const auto whole = edit["add"][hook->listMember];
        const auto rows = edit["list"];
        if (!whole.is_array()) {
            bool added = false;
            for (const auto row : rows) {
                if (row.contains("add")) {
                    added = true;
                    break;
                }
            }
            if (!added) {
                return std::nullopt;
            }
        }
        std::set<u64> inherited = {};
        for (const auto entry : inner[hook->listMember]) {
            if (const u64 key = hook->uniqueKey(entry); key != 0) {
                inherited.insert(key);
            }
        }
        for (const auto row : rows) {
            if (!row.contains("add") && row["nth"].as_u64() == 0) {
                inherited.erase(hook->uniqueKey(row));
            }
        }
        auto list = document::array();
        bool changed = whole.is_array();
        for (const auto row : whole.is_array() ? whole : rows) {
            const auto added = whole.is_array() ? row : row["add"];
            const u64 key = hook->uniqueKey(added);
            if (inherited.erase(key) == 0) {
                if (whole.is_array()) {
                    list.push_back(json::object({{"add", added}}));
                } else {
                    list.push_back(row);
                }
                continue;
            }
            changed = true;
            if (local != nullptr) {
                local->emplace(prefab_list_key{std::to_string(key), 0}, added);
            }
            auto change = document::object();
            change.set(hook->keyMember, key);
            change.set("nth", 0);
            if (added[hook->fieldsMember].is_object()) {
                change.set("set", added[hook->fieldsMember]);
            }
            if (!hook->enabledMember.empty()) {
                change.set(hook->enabledMember, added[hook->enabledMember].as_bool(true));
            }
            if (!hook->entityFieldsMember.empty() && added.contains(hook->entityFieldsMember)) {
                change.set(hook->entityFieldsMember, added[hook->entityFieldsMember]);
            }
            list.push_back(change);
        }
        if (!changed) {
            return std::nullopt;
        }
        return json::object({{"list", list}});
    }

    [[nodiscard]] document apply_list(
      const ecs::keyed_list_hook &hook,
      std::string_view name,
      value inner,
      value changes,
      std::vector<std::string> *unapplied
    ) {
        auto edits = index_changes(hook, changes);
        auto list = document::array();
        std::map<std::string, u64> counts = {};
        for (const auto entry : inner[hook.listMember]) {
            const auto key = entry_key(hook, entry);
            const auto found = edits.find({key, counts[key]++});
            if (found == edits.end()) {
                list.push_back(entry);
            } else {
                if (!found->second.contains("removed")) {
                    list.push_back(apply_entry(hook, entry, found->second));
                }
                edits.erase(found);
            }
        }
        for (const auto &[key, edit] : edits) {
            missed(unapplied, std::format("{}[{},{}]", name, key.key, key.nth));
        }
        for (const auto row : changes) {
            if (row.contains("add")) {
                list.push_back(row["add"]);
            }
        }
        auto result = document::from_value(inner);
        result.set(hook.listMember, list);
        return result;
    }

    // An object is patched member by member. A list, including a vector represented by an array, is one value.
    [[nodiscard]] document apply_set(
      value inner,
      value fields,
      const core::reflect::type_info *type,
      std::string_view name,
      std::vector<std::string> *unapplied
    ) {
        auto result = inner.is_valid() ? document::from_value(inner) : document::object();
        for (const auto [key, item] : fields.members()) {
            const auto base = inner[key];
            const auto *field = type == nullptr ? nullptr : type->find_field(key);
            const auto *nested = field == nullptr ? nullptr : field->structType;
            if (!base.is_valid() && field == nullptr) {
                missed(unapplied, std::format("{}.{}", name, key));
            } else if (item.is_object() && (base.is_object() || nested != nullptr)) {
                const auto changed = apply_set(base, item, nested, std::format("{}.{}", name, key), unapplied);
                if (base.is_valid() || changed.root().size() != 0) {
                    result.set(key, changed);
                }
            } else {
                result.set(key, item);
            }
        }
        return result;
    }
}

core::result<core::json::document> conjure::scene::apply_part(
  const value &inner,
  const value &change,
  const ecs::component_registry &registry,
  std::vector<std::string> *unapplied
) {
    if (!inner.is_object() || !change.is_object()) {
        return core::make_error(scene_error::BAD_FORMAT, "the part and its changes must be objects");
    }
    auto result = document::from_value(inner);
    for (const auto [name, edit] : change.members()) {
        if (!switched(name).empty()) {
            continue;
        }
        const auto *info = component(registry, name);
        const auto *hook = info == nullptr ? nullptr : info->serializer.keyedList;
        if (const auto merged = inherited_additions(hook, inner[name], edit)) {
            result.set(name, apply_list(*hook, name, inner[name], merged->root()["list"], unapplied));
        } else if (edit.contains("add")) {
            result.set(name, edit["add"]);
        } else if (!inner.contains(name)) {
            missed(unapplied, name);
        } else if (edit.contains("removed")) {
            result.erase(name);
        } else if (edit.contains("set")) {
            const auto *type = info == nullptr ? nullptr : info->reflection;
            result.set(name, apply_set(inner[name], edit["set"], type, name, unapplied));
        } else {
            if (hook != nullptr && edit["list"].is_array()) {
                result.set(name, apply_list(*hook, name, inner[name], edit["list"], unapplied));
            } else {
                missed(unapplied, name);
            }
        }
    }
    // Switches depend on the resulting components, independent of the order of the input keys.
    for (const auto [name, item] : inner.members()) {
        const auto owner = switched(name);
        if (!owner.empty() && !can_switch(result.root(), owner, registry)) {
            result.erase(name);
        }
    }
    for (const auto [name, edit] : change.members()) {
        const auto owner = switched(name);
        if (owner.empty()) {
            continue;
        }
        if (!can_switch(result.root(), owner, registry)) {
            missed(unapplied, name);
        } else if (edit.contains("add")) {
            result.set(name, document::object());
        } else if (edit.contains("removed")) {
            result.erase(name);
        } else {
            return core::make_error(scene_error::BAD_FORMAT, "an off key needs an add or removed change");
        }
    }
    return result;
}

namespace {

    // A reflected archive field writes just the index, including zero. A script field packs the
    // archive-local generation above it and uses zero for null. An unrelated number stays a number.
    [[nodiscard]] prefab_reference target_of(value field, reference_table table) {
        if (field.is_null()) {
            return {};
        }
        const auto number = static_cast<u32>(field.as_u64());
        const auto found = std::lower_bound(table.begin(), table.end(), number, [](const auto &row, u32 key) {
            return row.number < key;
        });
        if (found == table.end() || found->number != number
            || (found->target.kind == prefab_reference_kind::PART && !found->present)) {
            return {};
        }
        return found->target;
    }

    [[nodiscard]] bool same(
      value a,
      value b,
      reference_table table,
      const core::reflect::field_info *field = nullptr,
      bool scriptEntity = false
    ) {
        if (a == b) {
            return true;
        }
        if (!a.is_valid() || !b.is_valid()) {
            return false;
        }
        if (a.is_array() && b.is_array()) {
            return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](value left, value right) {
                return same(left, right, table, field, scriptEntity);
            });
        }
        if (scriptEntity && a.is_integer() && b.is_integer()) {
            const auto resolve = [&](value item) {
                const auto id = ecs::entity::from_u64(item.as_u64());
                if (id.is_archive_local()) {
                    return target_of(item, table);
                }
                return id.is_null() ? prefab_reference{} : prefab_reference{prefab_reference_kind::OUTSIDE, {}, id};
            };
            return resolve(a) == resolve(b);
        }
        if (field == nullptr) {
            return false;
        }
        if (field->value_kind() == core::reflect::field_kind::ENTITY) {
            return target_of(a, table) == target_of(b, table);
        }
        if (field->structType == nullptr || !a.is_object() || !b.is_object() || a.size() != b.size()) {
            return false;
        }
        for (const auto [key, item] : a.members()) {
            if (!same(item, b[key], table, field->structType->find_field(key))) {
                return false;
            }
        }
        return true;
    }

    // Extra members can belong to a newer version of the type. The reader skips them, but they
    // still participate in the comparison when a prefab has written them.
    void keep_extra_members(document &typed, value source) {
        for (const auto [key, item] : source.members()) {
            const auto read = typed.root()[key];
            if (!read.is_valid()) {
                typed.set(key, item);
            } else if (item.is_object() && read.is_object()) {
                auto nested = document::from_value(read);
                keep_extra_members(nested, item);
                typed.set(key, nested);
            }
        }
    }

    // Compare what instantiation would read. A fresh image supplies defaults even for an older
    // file that omits a whole nested struct. No image is needed on the equal-text path.
    [[nodiscard]] bool component_reading(const ecs::component_info &info, value source, document &out) {
        if (!source.is_valid()) {
            return true;
        }
        conjure::scene::detail::component_image image(info, nullptr);
        if (info.ops.constructDefault != nullptr) {
            info.ops.constructDefault(image.data(), 1);
        } else if (!info.defaultValue.empty()) {
            std::memcpy(image.data(), info.defaultValue.data(), info.size);
        }
        json::writer writer = {};
        if (!ecs::read_component_json(info, image.data(), source).has_value()
            || !ecs::write_component_json(info, image.data(), writer).has_value()) {
            return false;
        }
        auto parsed = document::parse(writer.finish());
        if (!parsed.has_value() || !parsed->root().is_object()) {
            return false;
        }
        out = std::move(parsed).value();
        keep_extra_members(out, source);
        return true;
    }

    [[nodiscard]] bool same_component(
      const prefab_values &part,
      const core::reflect::type_info *type,
      reference_table table
    ) {
        if (!part.now.is_object() || !part.replay.is_object() || part.now.size() != part.replay.size()) {
            return false;
        }
        for (const auto [key, item] : part.now.members()) {
            if (!same(item, part.replay[key], table, type == nullptr ? nullptr : type->find_field(key))) {
                return false;
            }
        }
        return true;
    }

    // Keep the old spelling of a reference even if another field changed, including a number whose
    // target is missing. Only an explicit change to that field should make it stop following.
    [[nodiscard]] document changed_fields(
      const prefab_values &values,
      value written,
      const core::reflect::type_info *type,
      reference_table table,
      bool whole
    ) {
        auto fields = document::object();
        for (const auto [name, item] : values.now.members()) {
            const auto *field = type == nullptr ? nullptr : type->find_field(name);
            const auto part = values.member(name);
            if (part.old.is_valid() && same(item, part.replay, table, field)) {
                fields.set(name, part.old);
            } else if (item.is_object() && (whole ? written[name].is_object() : part.inner.is_object())) {
                const auto nested = changed_fields(
                  part, written[name], field == nullptr ? nullptr : field->structType, table, whole
                );
                if (whole || nested.root().size() != 0) {
                    fields.set(name, nested);
                }
            } else if (whole ? written.contains(name) : !same(item, part.inner, table, field)) {
                fields.set(name, written.contains(name) ? written[name] : item);
            }
        }
        for (const auto [name, item] : values.old.members()) {
            if (!whole && !values.now.contains(name) && !values.replay.contains(name)) {
                fields.set(name, item);
            }
        }
        return fields;
    }

    void diff_component(
      document &changes,
      std::string_view name,
      const ecs::component_info *info,
      const prefab_values &part,
      reference_table table,
      bool whole
    ) {
        document current = {};
        document inner = {};
        document replay = {};
        const bool repeated = part.inner == part.replay;
        if (info == nullptr || !part.now.is_object() || !component_reading(*info, part.now, current)
            || !component_reading(*info, part.inner, inner)
            || (!repeated && !component_reading(*info, part.replay, replay))) {
            if (whole || part.now != part.inner) {
                changes.set(name, json::object({{"add", part.now}}));
            }
            return;
        }
        const prefab_values read{
          current.root(), inner.root(), part.old[whole ? "add" : "set"], repeated ? inner.root() : replay.root()
        };
        if (same_component(read, info->reflection, table)) {
            if (part.old.is_valid()) {
                changes.set(name, part.old);
            }
            return;
        }
        const auto fields = changed_fields(read, part.now, info->reflection, table, whole);
        if (whole || fields.root().size() != 0) {
            changes.set(name, json::object({{whole ? "add" : "set", fields}}));
        }
    }

    [[nodiscard]] document effective(const ecs::keyed_list_hook &hook, value entry) {
        document filled = {};
        if (hook.fillDefaults != nullptr && hook.fillDefaults(entry, filled)) {
            return filled;
        }
        return document::from_value(entry);
    }

    [[nodiscard]] bool enabled(const ecs::keyed_list_hook &hook, value entry) {
        return hook.enabledMember.empty() || entry[hook.enabledMember].as_bool(true);
    }

    // Only the class (or the saved field names for a missing class) can identify references.
    // A change of kind matters even if the bits happen to agree.
    [[nodiscard]] bool names_entity(const ecs::keyed_list_hook &hook, value entry, std::string_view key) {
        return !hook.entityFieldsMember.empty() && listed(entry[hook.entityFieldsMember], key);
    }

    [[nodiscard]] bool same_entry_field(
      const ecs::keyed_list_hook &hook,
      value left,
      value right,
      std::string_view key,
      reference_table table
    ) {
        const bool entity = names_entity(hook, left, key);
        return entity == names_entity(hook, right, key)
          && same(left[hook.fieldsMember][key], right[hook.fieldsMember][key], table, nullptr, entity);
    }

    [[nodiscard]] bool same_entry(const ecs::keyed_list_hook &hook, value a, value b, reference_table table) {
        if (enabled(hook, a) != enabled(hook, b)) {
            return false;
        }
        const auto left = effective(hook, a);
        const auto right = effective(hook, b);
        const auto fields = left.root()[hook.fieldsMember];
        const auto other = right.root()[hook.fieldsMember];
        if (fields.size() != other.size()) {
            return false;
        }
        for (const auto member : fields.members()) {
            if (!same_entry_field(hook, left.root(), right.root(), member.key, table)) {
                return false;
            }
        }
        return true;
    }

    // Even a whole addition can contain a link whose part is waiting. An edit to a sibling must
    // not replace the saved number by the empty value seen in the current instance.
    [[nodiscard]] document added_entry(
      const ecs::keyed_list_hook &hook,
      value entry,
      value previous,
      reference_table table
    ) {
        auto copy = document::from_value(entry);
        copy.erase("started");
        copy.erase("created");
        if (!hook.enabledMember.empty() && enabled(hook, entry)) {
            copy.erase(hook.enabledMember);
        }
        if (!previous.is_valid()) {
            return copy;
        }
        const auto now = effective(hook, entry);
        const auto before = effective(hook, previous);
        auto fields = document::from_value(entry[hook.fieldsMember]);
        std::set<std::string_view> names = {};
        for (const auto name : entry[hook.entityFieldsMember]) {
            if (names_entity(hook, now.root(), name.as_string())) {
                names.insert(name.as_string());
            }
        }
        for (const auto [key, item] : previous[hook.fieldsMember].members()) {
            if (same_entry_field(hook, now.root(), before.root(), key, table)) {
                fields.set(key, item);
                if (names_entity(hook, previous, key) && names_entity(hook, before.root(), key)) {
                    names.insert(key);
                }
            }
        }
        if (fields.root().is_object()) {
            copy.set(hook.fieldsMember, fields);
        }
        if (!names.empty()) {
            copy.set(hook.entityFieldsMember, names_array(names));
        } else if (!hook.entityFieldsMember.empty()) {
            copy.erase(hook.entityFieldsMember);
        }
        return copy;
    }

    [[nodiscard]] document changed_entry(
      const ecs::keyed_list_hook &hook,
      const prefab_values &entry,
      reference_table table
    ) {
        const auto now = effective(hook, entry.now);
        const auto inner = effective(hook, entry.inner);
        const auto replay = effective(hook, entry.replay);
        const auto fields = entry.now[hook.fieldsMember];
        const auto base = entry.inner[hook.fieldsMember];
        const auto old = entry.old;
        std::set<std::string_view> keys = {};
        for (const auto object : {fields, base, old["set"]}) {
            for (const auto member : object.members()) {
                keys.insert(member.key);
            }
        }
        for (const auto key : old["clear"]) {
            keys.insert(key.as_string());
        }
        auto set = document::object();
        auto clear = document::array();
        auto names = document::array();
        for (const auto key : keys) {
            const bool fits = same_entry_field(hook, now.root(), replay.root(), key, table);
            if (fits && listed(old["clear"], key)) {
                clear.push_back(key);
                continue;
            }
            const bool keep = fits && old["set"].contains(key);
            if (!keep && same_entry_field(hook, now.root(), inner.root(), key, table)) {
                continue;
            }
            if (!keep && !fields.contains(key)) {
                clear.push_back(key);
                continue;
            }
            const auto item = keep ? old["set"][key] : fields[key];
            set.set(key, item);
            if (names_entity(hook, now.root(), key)) {
                names.push_back(key);
            }
        }
        auto change = document::object();
        if (set.root().size() != 0) {
            change.set("set", set);
        }
        if (names.root().size() != 0) {
            change.set(hook.entityFieldsMember, names);
        }
        if (clear.root().size() != 0) {
            change.set("clear", clear);
        }
        const bool on = enabled(hook, entry.now);
        if (!hook.enabledMember.empty() && (on != enabled(hook, entry.inner)
            || (old.contains(hook.enabledMember) && on == enabled(hook, old)))) {
            change.set(hook.enabledMember, on);
        }
        return change;
    }

    using entry_groups = std::map<std::string, std::vector<value>>;

    [[nodiscard]] entry_groups group_entries(const ecs::keyed_list_hook &hook, value list) {
        entry_groups groups = {};
        for (const auto entry : list) {
            groups[entry_key(hook, entry)].push_back(entry);
        }
        return groups;
    }

    [[nodiscard]] bool same_list(const ecs::keyed_list_hook &hook, value now, value replay, reference_table table) {
        if (now.size() != replay.size()) {
            return false;
        }
        const auto entries = group_entries(hook, replay);
        std::map<std::string, usize> counts = {};
        for (const auto entry : now) {
            const auto key = entry_key(hook, entry);
            const auto it = entries.find(key);
            const usize nth = counts[key]++;
            if (it == entries.end() || nth >= it->second.size()
                || !same_entry(hook, entry, it->second[nth], table)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] document added_list(
      const ecs::keyed_list_hook &hook,
      const prefab_values &part,
      reference_table table
    ) {
        const auto prior = group_entries(hook, part.old["add"][hook.listMember]);
        std::map<std::string, usize> counts = {};
        auto list = document::array();
        for (const auto entry : part.now[hook.listMember]) {
            const auto key = entry_key(hook, entry);
            const auto found = prior.find(key);
            const auto nth = counts[key]++;
            value previous = {};
            if (found != prior.end() && nth < found->second.size()) {
                previous = found->second[nth];
                if (same_entry(hook, entry, previous, table)) {
                    list.push_back(previous);
                    continue;
                }
            }
            list.push_back(added_entry(hook, entry, previous, table));
        }
        auto all = document::from_value(part.now);
        all.set(hook.listMember, list);
        return all;
    }

    // Undo can take away the inherited class again. Keep the original identity but only the fields the copy
    // owns. An omitted switch on an addition means on, even if the prefab currently has it off.
    [[nodiscard]] document local_entry(const ecs::keyed_list_hook &hook, value original, value now, value change) {
        auto entry = document::from_value(original);
        entry.set(hook.fieldsMember, document::object());
        if (!hook.entityFieldsMember.empty()) {
            entry.erase(hook.entityFieldsMember);
        }
        if (!hook.enabledMember.empty()) {
            if (enabled(hook, now)) {
                entry.erase(hook.enabledMember);
            } else {
                entry.set(hook.enabledMember, false);
            }
        }
        return apply_entry(hook, entry.root(), change);
    }

    [[nodiscard]] document diff_list(
      const ecs::keyed_list_hook &hook,
      const prefab_values &part,
      reference_table table,
      const list_changes &local
    ) {
        const auto list = hook.listMember;
        auto current = group_entries(hook, part.now[list]);
        auto prior = group_entries(hook, part.replay[list]);
        auto edits = index_changes(hook, part.old["list"]);
        auto output = document::array();
        std::map<std::string, usize> counts = {};
        std::map<std::string, usize> used = {};
        for (const auto entry : part.inner[list]) {
            const auto key = entry_key(hook, entry);
            const auto nth = counts[key]++;
            const auto previous = edits.extract(prefab_list_key{key, nth});
            const value old = previous.empty() ? value{} : previous.mapped();
            const auto &group = current[key];
            auto &index = used[key];
            // When a previous removal still fits, later entries keep their places in the inner list.
            if (old.contains("removed") && group.size() <= prior[key].size()) {
                output.push_back(old);
                continue;
            }
            auto change = document::object();
            if (index == group.size()) {
                change.set("removed", true);
            } else {
                const auto now = group[index++];
                const auto replay = old.is_valid() ? apply_entry(hook, entry, old) : document::from_value(entry);
                const auto added = local.find({key, nth});
                if (same_entry(hook, now, replay.root(), table)) {
                    if (added != local.end()) {
                        output.push_back(json::object({{"add", added->second}}));
                    } else if (old.is_valid() && !old.contains("removed")) {
                        output.push_back(old);
                    }
                    continue;
                }
                change = changed_entry(hook, {now, entry, old, replay.root()}, table);
                if (added != local.end()) {
                    const auto own = local_entry(hook, added->second, now, change.root());
                    output.push_back(json::object({{"add", own}}));
                    continue;
                }
            }
            if (change.root().size() != 0) {
                change.set(hook.keyMember, entry[hook.keyMember]);
                change.set("nth", static_cast<u64>(nth));
                output.push_back(change);
            }
        }
        // Rows waiting for a class or occurrence that is absent survive unrelated edits.
        for (const auto &[key, edit] : edits) {
            output.push_back(edit);
        }
        entry_groups additions = {};
        for (const auto row : part.old["list"]) {
            if (row.contains("add")) {
                additions[entry_key(hook, row["add"])].push_back(row);
            }
        }
        std::map<std::string, usize> added = {};
        for (const auto entry : part.now[list]) {
            const auto key = entry_key(hook, entry);
            if (used[key] != 0) {
                --used[key];
                continue;
            }
            value previous = {};
            const auto index = additions.find(key);
            if (index != additions.end() && added[key] < index->second.size()) {
                const auto before = index->second[added[key]++];
                if (same_entry(hook, entry, before["add"], table)) {
                    output.push_back(before);
                    continue;
                }
                previous = before["add"];
            }
            output.push_back(json::object({{"add", added_entry(hook, entry, previous, table)}}));
        }
        return output;
    }
}

core::result<core::json::document> conjure::scene::diff_part(
  const value &now,
  const value &inner,
  const value &old,
  std::span<const numbered_reference> references,
  const ecs::component_registry &registry
) {
    if (!now.is_object()) {
        return core::make_error(scene_error::BAD_FORMAT, "the current part must be an object");
    }
    if (old.is_object() && old.size() == 0 && now == inner) {
        return document::object();
    }
    CONJURE_TRY_ASSIGN(const auto replay, apply_part(inner, old, registry));
    const prefab_values values{now, inner, old, replay.root()};
    std::set<std::string_view> names = {};
    for (const auto object : {now, inner, old}) {
        for (const auto member : object.members()) {
            names.insert(member.key);
        }
    }
    auto changes = document::object();
    for (const auto name : names) {
        const auto part = values.member(name);
        const auto owner = switched(name);
        if (!owner.empty()) {
            if (!can_switch(now, owner, registry)) {
                if (part.old.is_valid() && !can_switch(replay.root(), owner, registry)) {
                    changes.set(name, part.old);
                }
            } else if (part.old.is_valid() && part.old.contains("add") == part.now.is_valid()) {
                changes.set(name, part.old);
            } else if (part.now.is_valid() != part.inner.is_valid()) {
                changes.set(name, part.now.is_valid() ? json::object({{"add", document::object()}})
                                                     : json::object({{"removed", true}}));
            }
            continue;
        }
        const auto *info = component(registry, name);
        const auto *hook = info == nullptr ? nullptr : info->serializer.keyedList;
        const bool keyed = hook != nullptr && part.now[hook->listMember].is_array();
        const bool fits = part.now == part.replay || (keyed && part.replay.is_valid()
          && same_list(*hook, part.now[hook->listMember], part.replay[hook->listMember], references));
        if (fits) {
            if (part.old.is_valid()) {
                changes.set(name, part.old);
            }
            continue;
        }
        if (!part.now.is_valid()) {
            if (part.inner.is_valid()) {
                changes.set(name, json::object({{"removed", true}}));
            }
            continue;
        }
        const bool whole = !part.inner.is_valid() || part.old.contains("add");
        if (keyed) {
            // The merged list is only a comparison basis. Preserve the form that also works without the prefab.
            list_changes local = {};
            const auto merged = inherited_additions(hook, part.inner, part.old, &local);
            if (whole && !merged) {
                changes.set(name, json::object({{"add", added_list(*hook, part, references)}}));
                continue;
            }
            const prefab_values compare{part.now, part.inner, merged ? merged->root() : part.old, part.replay};
            const auto list = diff_list(*hook, compare, references, local);
            if (whole) {
                auto additions = document::array();
                for (const auto row : list.root()) {
                    if (row.contains("add")) {
                        additions.push_back(row["add"]);
                    }
                }
                if (additions.root().size() == list.root().size()) {
                    auto componentText = document::from_value(part.old["add"]);
                    componentText.set(hook->listMember, additions);
                    changes.set(name, json::object({{"add", componentText}}));
                    continue;
                }
            }
            if (list.root().size() != 0) {
                changes.set(name, json::object({{"list", list}}));
            }
        } else {
            const bool readable = info != nullptr && registry.is_available(info->id) && hook == nullptr;
            diff_component(changes, name, readable ? info : nullptr, part, references, whole);
        }
    }
    return changes;
}
