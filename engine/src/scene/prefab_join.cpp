#include "scene/prefab_join.h"

#include "scene/archive_tools.h"

#include "conjure/scene/components.h"
#include "conjure/scene/log_category.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::scene;

// A file is joined in six steps (docs/design/13_scene.md):
//
//   1. every part gets a node: the file's own parts, and a copy of each inner prefab's tree
//   2. the "prefab" entries, shortest path first, as they decide whose names the rest is asked of
//   3. every other path of the text is led through the old names of the prefabs on its way
//   4. own parts and moves are hung up, removed parts go, and what hung on them goes up or along
//   5. siblings are put in order, and every part that is left gets its entry and its guid
//   6. values: a part the text says nothing about is copied as it is, every other one goes through JSON
//
// Nodes are numbered as they are made and never move, so everything up to step 5 can name them. An entity field
// passes through three kinds of numbers: the entries of an inner tree, the entries of the result, and, where a part
// goes through JSON, "slots": a short list of the entries that text names, which an archive read from it can check.

namespace {

    namespace json = core::json;
    using json::document;
    using json::value;
    using conjure::scene::detail::number_map;
    using conjure::scene::detail::path_text;

    constexpr u32 NONE = conjure::scene::NO_ENTRY;
    constexpr u32 TOP = 0;                  // the node everything without a parent hangs on
    constexpr u32 LEAD_LIMIT = 64;          // rows a name is led through before the file counts as going in a circle

    /*=======================================================================*/
    /*=======================================================================*/
    // Paths

    using detail::path_hash;

    using path_index = std::unordered_map<prefab_path, u32, path_hash>;

    /// <summary>
    /// The first 'count' ids of a path.
    /// </summary>
    [[nodiscard]] prefab_path head(const prefab_path &name, usize count) {
        prefab_path out = {};
        out.ids.assign(name.ids.begin(), name.ids.begin() + static_cast<isize>(count));
        return out;
    }

    /// <summary>
    /// 'start' followed by the ids of 'name' from 'from' on.
    /// </summary>
    [[nodiscard]] prefab_path join_paths(const prefab_path &start, const prefab_path &name, usize from = 0) {
        prefab_path out = start;
        out.ids.insert(out.ids.end(), name.ids.begin() + static_cast<isize>(from), name.ids.end());
        return out;
    }

    /// <summary>
    /// Rows sorted by new name, and among equal ones the greatest old name first: the order a name is led back in.
    /// </summary>
    [[nodiscard]] std::vector<old_name> rows_by_new_name(std::span<const old_name> rows) {
        std::vector<old_name> back(rows.begin(), rows.end());
        std::sort(back.begin(), back.end(), [](const old_name &left, const old_name &right) {
            if (left.now != right.now) {
                return left.now < right.now;
            }
            return right.was < left.was;
        });
        return back;
    }

    /// <summary>
    /// The row that leads to 'now', or nullptr.
    /// </summary>
    [[nodiscard]] const old_name *row_leading_to(std::span<const old_name> back, const prefab_path &now) {
        const auto found = std::lower_bound(
          back.begin(),
          back.end(),
          now,
          [](const old_name &row, const prefab_path &key) {
              return row.now < key;
          }
        );
        return found != back.end() && found->now == now ? &*found : nullptr;
    }

    /// <summary>
    /// The names a prefab gives its parts below a copy of it, for the two functions that are asked one path at a
    /// time. The root has no name there: it is the copy itself.
    /// </summary>
    struct prefab_names {
        const joined_tree *prefab = nullptr;
        std::vector<std::pair<prefab_path, u32>> parts = {};

        explicit prefab_names(const joined_tree &tree) :
            prefab(&tree) {
            parts.reserve(tree.table.size());
            for (u32 entry = 1; entry < tree.table.size(); ++entry) {
                parts.emplace_back(tree.table[entry].path, entry);
            }
            std::sort(parts.begin(), parts.end());
        }

        [[nodiscard]] u32 find(const prefab_path &name) const {
            const auto found = std::lower_bound(
              parts.begin(),
              parts.end(),
              name,
              [](const std::pair<prefab_path, u32> &part, const prefab_path &key) {
                  return part.first < key;
              }
            );
            return found != parts.end() && found->first == name ? found->second : NONE;
        }

        /// <summary>
        /// True when 'name' names no part, and that is known: below a part that stands for a missing prefab
        /// nobody knows the names.
        /// </summary>
        [[nodiscard]] bool names_nothing(const prefab_path &name) const {
            u32 at = NONE;
            for (usize count = 1; count <= name.size(); ++count) {
                const u32 entry = find(head(name, count));
                if (entry == NONE) {
                    return at == NONE || !prefab->table[at].placeholder;
                }
                at = entry;
            }
            return false;
        }
    };

    /*=======================================================================*/
    /*=======================================================================*/
    // Entity fields in a part's JSON

    /// <summary>
    /// What one entity field becomes.
    /// </summary>
    struct mapped_number {
        enum class kind : u8 {
            SAME,       // not a number of the text: left as it is
            NUMBER,
            EMPTY
        };

        kind what = kind::SAME;
        u64 number = 0;
    };

    /// <summary>
    /// A field of a reflected component: the number itself, as ecs::write_archive_json writes an entity.
    /// </summary>
    [[nodiscard]] mapped_number map_plain(value item, std::string_view field, const number_map &map) {
        if (!item.is_integer()) {
            return {};
        }
        const u64 number = item.as_u64(0xFFFFFFFFFFFFFFFFull);
        if (number >= ecs::ARCHIVE_LOCAL_GENERATION) {
            return {};
        }
        const std::optional<u32> target = map(static_cast<u32>(number), field);
        if (!target.has_value()) {
            return {mapped_number::kind::EMPTY, 0};
        }
        return {mapped_number::kind::NUMBER, *target};
    }

    /// <summary>
    /// A field of an entry of a keyed list: an archive-local entity packed in 64 bits, and 0 for none.
    /// </summary>
    [[nodiscard]] mapped_number map_packed(value item, std::string_view field, const number_map &map) {
        if (!item.is_integer()) {
            return {};
        }
        const ecs::entity link = ecs::entity::from_u64(item.as_u64());
        if (!link.is_archive_local()) {
            return {};
        }
        const std::optional<u32> target = map(link.index, field);
        return {mapped_number::kind::NUMBER, target.has_value() ? ecs::entity::archive_local(*target).to_u64() : 0};
    }

    template <typename MapOne>
    void push_mapped(document &list, value item, const MapOne &one) {
        const mapped_number mapped = one(item);
        if (mapped.what == mapped_number::kind::NUMBER) {
            list.push_back(mapped.number);
        } else if (mapped.what == mapped_number::kind::EMPTY) {
            list.push_back(nullptr);
        } else {
            list.push_back(item);
        }
    }

    /// <summary>
    /// Sets the member 'key' of 'out' to 'item' with its number mapped. A list of entities is mapped one by one.
    /// </summary>
    template <typename MapOne>
    void set_mapped(document &out, std::string_view key, value item, const MapOne &one) {
        if (item.is_array()) {
            document list = document::array();
            for (const value element : item) {
                push_mapped(list, element, one);
            }
            out.set(key, list);
            return;
        }
        const mapped_number mapped = one(item);
        if (mapped.what == mapped_number::kind::NUMBER) {
            out.set(key, mapped.number);
        } else if (mapped.what == mapped_number::kind::EMPTY) {
            out.set_null(key);
        }
    }

    [[nodiscard]] document map_struct(
      value in,
      const core::reflect::type_info &type,
      std::string_view where,
      const number_map &map
    ) {
        document out = document::from_value(in);
        if (!in.is_object()) {
            return out;
        }
        for (const auto [key, item] : in.members()) {
            const core::reflect::field_info *field = type.find_field(key);
            if (field == nullptr) {
                continue;
            }
            const std::string name = std::format("{}.{}", where, key);
            if (field->value_kind() == core::reflect::field_kind::ENTITY) {
                set_mapped(out, key, item, [&](value one) {
                    return map_plain(one, name, map);
                });
            } else if (field->structType != nullptr && item.is_object()) {
                out.set(key, map_struct(item, *field->structType, name, map));
            } else if (field->structType != nullptr && item.is_array()) {
                document list = document::array();
                for (const value element : item) {
                    if (element.is_object()) {
                        list.push_back(map_struct(element, *field->structType, name, map));
                    } else {
                        list.push_back(element);
                    }
                }
                out.set(key, list);
            }
        }
        return out;
    }

    /// <summary>
    /// True for a number that has the form of an archive's entity, or a list that holds one.
    /// </summary>
    [[nodiscard]] bool holds_archive_entity(value item) {
        const auto is_one = [](value one) {
            return one.is_integer() && ecs::entity::from_u64(one.as_u64()).is_archive_local();
        };
        if (item.is_array()) {
            return std::any_of(item.begin(), item.end(), is_one);
        }
        return is_one(item);
    }

    /// <summary>
    /// The names of an entry's entity fields: what its class says, or the entry itself for a class nobody knows.
    /// Such an entry lists them, and a text that was written while the class was loaded lists none: there every
    /// field that holds an archive's entity is one, as the entry's own reader takes it.
    /// </summary>
    [[nodiscard]] std::set<std::string> entity_fields(const ecs::keyed_list_hook &hook, value entry) {
        std::set<std::string> names = {};
        if (hook.entityFieldsMember.empty()) {
            return names;
        }
        document filled = {};
        const bool known = hook.fillDefaults != nullptr && hook.fillDefaults(entry, filled);
        const value source = known ? filled.root() : entry;
        for (const value name : source[hook.entityFieldsMember]) {
            names.emplace(name.as_string());
        }
        const value fields = entry[hook.fieldsMember];
        if (!known && fields.is_object()) {
            for (const auto [name, item] : fields.members()) {
                if (holds_archive_entity(item)) {
                    names.emplace(name);
                }
            }
        }
        return names;
    }

    /// <summary>
    /// The object 'fields' with the fields 'names' lists mapped.
    /// </summary>
    [[nodiscard]] document map_fields(
      value fields,
      const std::set<std::string> &names,
      std::string_view where,
      const number_map &map
    ) {
        document out = document::from_value(fields);
        for (const auto [key, item] : fields.members()) {
            if (!names.contains(std::string(key))) {
                continue;
            }
            const std::string name = std::format("{}.{}", where, key);
            usize index = 0;
            set_mapped(out, key, item, [&](value one) {
                if (item.is_array()) {
                    return map_packed(one, std::format("{}[{}]", name, index++), map);
                }
                return map_packed(one, name, map);
            });
        }
        return out;
    }

    [[nodiscard]] document map_entry(
      const ecs::keyed_list_hook &hook,
      value entry,
      std::string_view where,
      const number_map &map
    ) {
        document out = document::from_value(entry);
        const value fields = entry[hook.fieldsMember];
        if (!fields.is_object()) {
            return out;
        }
        const std::set<std::string> names = entity_fields(hook, entry);
        if (!names.empty()) {
            out.set(hook.fieldsMember, map_fields(fields, names, where, map));
        }
        return out;
    }

    /// <summary>
    /// One row of a "list": the fields it sets are entity fields when the class of its key says so, or the row.
    /// </summary>
    [[nodiscard]] document map_row(
      const ecs::keyed_list_hook &hook,
      value row,
      std::string_view where,
      const number_map &map
    ) {
        document out = document::from_value(row);
        if (row["add"].is_object()) {
            out.set("add", map_entry(hook, row["add"], where, map));
            return out;
        }
        const value fields = row["set"];
        if (!fields.is_object()) {
            return out;
        }
        document like = document::object();
        if (row[hook.keyMember].is_valid()) {
            like.set(hook.keyMember, row[hook.keyMember]);
        }
        like.set(hook.fieldsMember, fields);
        if (!hook.entityFieldsMember.empty() && row[hook.entityFieldsMember].is_valid()) {
            like.set(hook.entityFieldsMember, row[hook.entityFieldsMember]);
        }
        const std::set<std::string> names = entity_fields(hook, like.root());
        if (!names.empty()) {
            out.set("set", map_fields(fields, names, where, map));
        }
        return out;
    }

    [[nodiscard]] document map_component(
      const ecs::component_info &info,
      value component,
      std::string_view where,
      const number_map &map
    ) {
        const ecs::keyed_list_hook *hook = info.serializer.keyedList;
        if (hook != nullptr) {
            document out = document::from_value(component);
            const value entries = component[hook->listMember];
            if (!entries.is_array()) {
                return out;
            }
            document list = document::array();
            for (const value entry : entries) {
                if (entry.is_object()) {
                    list.push_back(map_entry(*hook, entry, where, map));
                } else {
                    list.push_back(entry);
                }
            }
            out.set(hook->listMember, list);
            return out;
        }
        if (info.reflection != nullptr) {
            return map_struct(component, *info.reflection, where, map);
        }
        return document::from_value(component);
    }

    /// <summary>
    /// The type of the component a key of a part names, when it can be read at the moment. The key that switches a
    /// component off holds nothing, and a type whose module is not loaded is text.
    /// </summary>
    [[nodiscard]] const ecs::component_info *readable_component(
      const ecs::component_registry &registry,
      std::string_view name
    ) {
        if (name.ends_with(ecs::OFF_TAG_SUFFIX)) {
            return nullptr;
        }
        const ecs::component_id id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(name)));
        if (!id.is_valid() || id.value == 0 || registry.info(id).name.view() != name || !registry.is_available(id)) {
            return nullptr;
        }
        return &registry.info(id);
    }
}

std::string conjure::scene::detail::path_text(const prefab_path &path) {
    std::string text = {};
    for (const core::uuid &id : path.ids) {
        if (!text.empty()) {
            text.push_back(OLD_NAME_SEPARATOR);
        }
        text += id.to_string();
    }
    return text;
}

namespace {

    /// <summary>
    /// The type of a component whose text can hold the number of an entity; null for every other one.
    /// </summary>
    [[nodiscard]] const ecs::component_info *numbered_component(
      const ecs::component_registry &registry,
      std::string_view name,
      value component
    ) {
        const ecs::component_info *info = component.is_object() ? readable_component(registry, name) : nullptr;
        const bool numbered =
          info != nullptr && (info->serializer.keyedList != nullptr || !info->entityFieldOffsets.empty());
        return numbered ? info : nullptr;
    }
}

bool conjure::scene::detail::holds_part_numbers(
  const core::json::value &components,
  const ecs::component_registry &registry
) {
    for (const auto [name, component] : components.members()) {
        if (numbered_component(registry, name, component) != nullptr) {
            return true;
        }
    }
    return false;
}

core::json::document conjure::scene::detail::map_part_numbers(
  const core::json::value &components,
  const ecs::component_registry &registry,
  const number_map &map
) {
    document out = document::from_value(components);
    if (!components.is_object()) {
        return out;
    }
    for (const auto [name, component] : components.members()) {
        if (const ecs::component_info *info = numbered_component(registry, name, component)) {
            out.set(name, map_component(*info, component, name, map));
        }
    }
    return out;
}

core::json::document conjure::scene::detail::map_change_numbers(
  const core::json::value &change,
  const ecs::component_registry &registry,
  const number_map &map
) {
    document out = document::from_value(change);
    if (!change.is_object()) {
        return out;
    }
    for (const auto [name, edit] : change.members()) {
        const ecs::component_info *info = readable_component(registry, name);
        if (info == nullptr || !edit.is_object()) {
            continue;
        }
        const ecs::keyed_list_hook *hook = info->serializer.keyedList;
        document mapped = document::from_value(edit);
        if (edit["add"].is_object()) {
            mapped.set("add", map_component(*info, edit["add"], name, map));
        } else if (edit["set"].is_object() && hook == nullptr && info->reflection != nullptr) {
            mapped.set("set", map_struct(edit["set"], *info->reflection, name, map));
        } else if (hook != nullptr && edit["list"].is_array()) {
            document rows = document::array();
            for (const value row : edit["list"]) {
                if (row.is_object()) {
                    rows.push_back(map_row(*hook, row, name, map));
                } else {
                    rows.push_back(row);
                }
            }
            mapped.set("list", rows);
        } else {
            continue;
        }
        out.set(name, mapped);
    }
    return out;
}

void conjure::scene::map_file_links(
  prefab_file &file,
  const ecs::component_registry &registry,
  const std::function<std::optional<u32>(const prefab_path &, u32, std::string_view)> &map
) {
    prefab_path part = {};
    const detail::number_map translate = [&](u32 number, std::string_view field) {
        return map(part, number, field);
    };
    for (auto &entry : file.entities) {
        part.ids.assign(1, entry.guid);
        entry.components = detail::map_part_numbers(entry.components.root(), registry, translate);
    }
    for (auto &entry : file.changes) {
        part = entry.part;
        entry.components = detail::map_change_numbers(entry.components.root(), registry, translate);
    }
}

core::result<void> conjure::scene::detail::check_file_values(
  const prefab_file &file,
  const ecs::component_registry &registry
) {
    // No part is known here, so every entity field reads as empty. Only the values are looked at.
    const number_map none = [](u32, std::string_view) {
        return std::optional<u32>();
    };
    document entities = document::array();
    std::vector<std::string> places = {};
    const auto take = [&](const document &components, std::string place) {
        document item = document::object();
        item.set("components", components);
        entities.push_back(item);
        places.push_back(std::move(place));
    };
    for (const file_entity &entity : file.entities) {
        const document mapped = map_part_numbers(entity.components.root(), registry, none);
        document readable = document::object();
        for (const auto [name, component] : mapped.root().members()) {
            if (readable_component(registry, name) != nullptr) {
                readable.set(name, component);
            }
        }
        take(readable, std::format("the part {}", entity.guid));
    }
    for (const file_change &change : file.changes) {
        const document mapped = map_change_numbers(change.components.root(), registry, none);
        document readable = document::object();
        for (const auto [name, edit] : mapped.root().members()) {
            const ecs::component_info *info = readable_component(registry, name);
            if (info == nullptr || !edit.is_object()) {
                continue;
            }
            if (edit["add"].is_object()) {
                readable.set(name, edit["add"]);
            } else if (edit["set"].is_object() && info->reflection != nullptr &&
                       info->serializer.keyedList == nullptr) {
                readable.set(name, edit["set"]);
            }
        }
        take(readable, std::format("the change for the part {}", path_text(change.part)));
    }
    document all = document::object();
    all.set("entities", entities);
    const core::result<ecs::entity_archive> read =
      ecs::read_archive_json(all.root(), registry, ecs::archive_source::PERSISTED);
    if (!read.has_value()) {
        // The reader names the entry by its number, which nobody can find in the file.
        const std::string_view message = read.get_error().message();
        const usize slash = message.find('/');
        const std::optional<u32> index =
          core::str::parse_integer<u32>(message.substr(0, slash == std::string_view::npos ? 0 : slash));
        if (!index.has_value() || *index >= places.size()) {
            return read.get_error();
        }
        return core::make_error(
          ecs::ecs_error::SERIALIZATION_FAILED,
          "'{}': {}: {}",
          file.name,
          places[*index],
          message.substr(slash + 1)
        );
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    const ecs::component_info &transformInfo = registry.info(ids.localTransform);
    for (const file_instance &instance : file.instances) {
        local_transform transform = {};
        const core::result<void> placed =
          ecs::read_component_json(transformInfo, &transform, instance.transform.root());
        if (!placed.has_value()) {
            return core::make_error(
              ecs::ecs_error::SERIALIZATION_FAILED,
              "'{}': the transform of the instance {}: {}",
              file.name,
              instance.guid,
              placed.get_error().message()
            );
        }
    }
    return core::status::success();
}

namespace {

    /// <summary>
    /// Adds every asset a value of 'type' names: an asset field holds the uuid as text, or a list of them.
    /// </summary>
    void collect_assets(value in, const core::reflect::type_info &type, std::vector<assets::asset_id> &out) {
        if (!in.is_object()) {
            return;
        }
        const auto take = [&](value one) {
            if (!one.is_string()) {
                return;
            }
            const std::optional<core::uuid> id = core::uuid::parse(one.as_string());
            if (id.has_value() && !id->is_null()) {
                out.push_back(*id);
            }
        };
        for (const auto [key, item] : in.members()) {
            const core::reflect::field_info *field = type.find_field(key);
            if (field == nullptr) {
                continue;
            }
            if (field->value_kind() == core::reflect::field_kind::ASSET_REF) {
                if (item.is_array()) {
                    for (const value element : item) {
                        take(element);
                    }
                } else {
                    take(item);
                }
            } else if (field->structType != nullptr && item.is_object()) {
                collect_assets(item, *field->structType, out);
            } else if (field->structType != nullptr && item.is_array()) {
                for (const value element : item) {
                    collect_assets(element, *field->structType, out);
                }
            }
        }
    }
}

std::vector<assets::asset_id> conjure::scene::file_asset_ids(
  const prefab_file &file,
  const ecs::component_registry &registry
) {
    std::vector<assets::asset_id> ids = {};
    const auto component = [&](std::string_view name, value text) {
        const ecs::component_info *info = readable_component(registry, name);
        if (info != nullptr && info->reflection != nullptr && info->serializer.keyedList == nullptr) {
            collect_assets(text, *info->reflection, ids);
        }
    };
    for (const file_entity &entity : file.entities) {
        for (const auto [name, text] : entity.components.root().members()) {
            component(name, text);
        }
    }
    for (const file_instance &instance : file.instances) {
        if (!instance.prefab.is_null()) {
            ids.push_back(instance.prefab);
        }
    }
    for (const file_change &change : file.changes) {
        if (change.prefab.has_value() && !change.prefab->is_null()) {
            ids.push_back(*change.prefab);
        }
        for (const auto [name, edit] : change.components.root().members()) {
            if (edit["set"].is_object()) {
                component(name, edit["set"]);
            } else if (edit["add"].is_object()) {
                component(name, edit["add"]);
            }
        }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

std::shared_ptr<const joined_tree> conjure::scene::detail::plain_tree(
  std::shared_ptr<const ecs::entity_archive> flat,
  const ecs::component_registry &registry
) {
    if (flat == nullptr) {
        return nullptr;
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    std::shared_ptr<joined_tree> tree = std::make_shared<joined_tree>();
    std::set<core::uuid> seen = {};
    tree->table.reserve(flat->entity_count());
    for (u32 entry = 0; entry < flat->entity_count(); ++entry) {
        const std::optional<core::uuid> id = detail::entry_guid(*flat, entry, ids);
        if (!id.has_value() || id->is_null() || !seen.insert(*id).second) {
            return nullptr;
        }
        joined_entry row = {};
        row.path.ids.push_back(*id);
        tree->table.push_back(std::move(row));
    }
    tree->archive = std::move(flat);
    return tree;
}

ecs::entity_archive conjure::scene::detail::tied_archive(
  const joined_tree &tree,
  const ecs::component_registry &registry
) {
    if (tree.archive == nullptr) {
        return ecs::entity_archive(registry);
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    const std::vector<joined_entry> &table = tree.table;
    const u32 count = static_cast<u32>(std::min<usize>(table.size(), tree.archive->entity_count()));
    // The table names the copy of every part but one kind: the root of a copy inside a copy is its own owner there,
    // and belongs to the copy whose root has its path without the last id.
    std::map<prefab_path, u32> roots = {};
    for (u32 entry = 0; entry < count; ++entry) {
        if (table[entry].owner == entry) {
            roots.emplace(table[entry].path, entry);
        }
    }
    // What a file from before version 2 holds flat: an entry with a marker that is no root of a copy of this
    // tree, and what hangs below it up to the next root of a copy, which starts parts of its own again. The order
    // of the entries is not relied on.
    const std::vector<u32> parents = detail::archive_parents(*tree.archive, ids);
    const std::span<const ecs::archive_entry> entries = tree.archive->entries();
    std::vector<u8> flat(count, 0);                        // 1: held flat, 2: not, 0: not asked yet
    const auto held_flat = [&](u32 entry) {
        std::vector<u32> way = {};
        u8 answer = 2;
        for (u32 at = entry; at != NO_ENTRY && at < count; at = parents[at]) {
            if (flat[at] != 0) {
                answer = flat[at];
                break;
            }
            way.push_back(at);
            if (table[at].owner == at) {
                break;
            }
            if (entries[at].mask.test(ids.prefabInstance)) {
                answer = 1;
                break;
            }
            if (way.size() > count) {
                break;                                     // a circle: the check of the archive reports it
            }
        }
        for (const u32 at : way) {
            flat[at] = answer;
        }
        return answer == 1;
    };
    return detail::clone_archive(*tree.archive, [&](u32 entry, ecs::archive_entry &out) {
        if (entry >= count || held_flat(entry)) {
            return;
        }
        const joined_entry &row = table[entry];
        prefab_link link = {};
        u32 owner = NO_ENTRY;
        if (row.placeholder || row.path.empty()) {
            owner = NO_ENTRY;
        } else if (row.path.size() == 1) {
            if (row.owner == entry && !row.originPath.empty()) {
                link.assetGuid = row.originPath.ids.front();
                owner = entry;
            }
        } else if (row.owner != entry) {
            link.assetGuid = row.path.ids.back();
            owner = row.owner < count ? row.owner : NO_ENTRY;
        } else {
            prefab_path above = row.path;
            above.ids.pop_back();
            const auto found = roots.find(above);
            if (found != roots.end()) {
                link.assetGuid = row.path.ids.back();
                owner = found->second;
            }
        }
        if (owner == NO_ENTRY) {
            detail::remove_entry_component(registry, out, ids.prefabLink);
            return;
        }
        link.owner = ecs::entity::archive_local(owner);
        detail::set_entry_component(out, ids.prefabLink, link);
    });
}


/*===========================================================================*/
/*===========================================================================*/
// Names, one path at a time

prefab_path conjure::scene::lead_path(const prefab_path &path, const joined_tree &prefab) {
    if (prefab.oldIds.empty() || path.empty()) {
        return path;
    }
    const prefab_names names(prefab);
    std::map<prefab_path, prefab_path> rows = {};
    for (const old_name &row : prefab.oldIds) {
        rows.emplace(row.was, row.now);
    }
    prefab_path rest = path;
    for (u32 step = 0; step < LEAD_LIMIT; ++step) {
        bool moved = false;
        for (usize count = rest.size(); count > 0 && !moved; --count) {
            const prefab_path start = head(rest, count);
            const auto row = rows.find(start);
            if (row != rows.end() && names.names_nothing(start)) {
                rest = join_paths(row->second, rest, count);
                moved = true;
            }
        }
        if (!moved) {
            break;
        }
    }
    return rest;
}

prefab_path conjure::scene::first_path(const prefab_path &path, const joined_tree &prefab) {
    if (prefab.oldIds.empty() || path.empty()) {
        return path;
    }
    const prefab_names names(prefab);
    const std::vector<old_name> back = rows_by_new_name(prefab.oldIds);
    prefab_path name = path;
    for (u32 step = 0; step < LEAD_LIMIT; ++step) {
        bool moved = false;
        // The longest start a row leads to is the one that reaches furthest, and the whole name the one that is
        // about the part itself, so one prefab's rows need no other order.
        for (usize count = name.size(); count > 0 && !moved; --count) {
            const prefab_path start = head(name, count);
            if (name == path && names.find(start) == NONE) {
                continue;
            }
            const old_name *row = row_leading_to(back, start);
            if (row != nullptr) {
                name = join_paths(row->was, name, count);
                moved = true;
            }
        }
        if (!moved) {
            break;
        }
    }
    return name;
}


/*===========================================================================*/
/*===========================================================================*/
// The join

namespace {

    /// <summary>
    /// An inner prefab's tree, with what is looked up in it.
    /// </summary>
    struct tree_use {
        assets::asset_id prefab = {};
        std::shared_ptr<const joined_tree> tree = nullptr;
        std::vector<u32> parents = {};                  // the parent entry of every entry, once a copy was made
        std::map<prefab_path, prefab_path> rows = {};                 // old name -> new
        std::vector<old_name> back = {};                // the rows by new name
        path_index names = {};                          // the names it gives its parts, without its root
        bool named = false;

        /// <summary>
        /// True when the prefab gives 'name' to a part today.
        /// </summary>
        [[nodiscard]] bool gives(const prefab_path &name) {
            if (!named) {
                names.reserve(tree->table.size());
                for (u32 entry = 1; entry < tree->table.size(); ++entry) {
                    names.emplace(tree->table[entry].path, entry);
                }
                named = true;
            }
            return names.contains(name);
        }
    };

    /// <summary>
    /// Where the components of a part come from.
    /// </summary>
    enum class recipe : u8 {
        OWN,            // the text of an own part of the file
        INNER,          // an entry of an inner prefab's tree
        BODY,           // the root of another prefab, put in the place of a part: name and transform stay the part's
        BARE,           // a part that is no instance any more, or one of a prefab that is missing: name and transform
        PLACEHOLDER     // an instance of the file whose prefab is missing: name and transform from the file
    };

    struct node {
        prefab_path name = {};
        u32 parent = NONE;
        std::vector<u32> children = {};
        recipe from = recipe::OWN;
        u32 use = NONE;             // INNER, BODY, BARE: the tree the part is a part of
        u32 entry = 0;              // its entry there. OWN: its place among the file's entities
        u32 copy = NONE;            // INNER: the copy it came with. BODY: the copy put in its place
        u32 instance = NONE;        // the root of an instance of the file: its place among the file's instances
        u32 rows = NONE;            // the root of a copy: the tree of its prefab, when the join asked for it
        u32 change = NONE;          // what the text says about its components
        u32 outEntry = NONE;           // its entry in the result
        u32 sibling = 0;            // its place among its parent's children there
        assets::asset_id prefab = {};
        core::uuid guid = {};
        bool root = false;          // the root of a copy
        bool placeholder = false;
        bool alive = true;          // it has its name
        bool placed = false;
        bool waits = false;         // it stands behind its siblings
        bool safe = false;          // it stays when what it hangs on is removed
        bool text = false;          // its components go through JSON
    };

    /// <summary>
    /// One copy of a tree among the nodes: the node of entry 0, and the first of the nodes of all others, which
    /// follow each other in the tree's order.
    /// </summary>
    struct copy_record {
        u32 use = NONE;
        u32 root = NONE;
        u32 first = NONE;

        [[nodiscard]] u32 node_of(u32 entry) const noexcept {
            return entry == 0 ? root : first + entry - 1;
        }
    };

    struct placing {
        prefab_path after = {};
        u32 order = 0;
    };

    /// <summary>
    /// What the text says about one part, with every path led. Several entries of the text can meet in one.
    /// </summary>
    struct part_change {
        std::vector<prefab_path> text = {};             // the names the text has for the part
        bool removed = false;
        std::optional<part_place> place = {};
        document components = document::object();
        u32 part = NONE;                                // the part, when it was there before the text's own removals
        bool stuck = false;                             // its place is not there, or cannot take it
    };

    class joiner {
        private:
            const prefab_file &mFile;
            const prefab_lookup &mLookup;
            const ecs::component_registry &mRegistry;
            const std::unordered_set<u32> *mTooDeep = nullptr;   // scene instances already hidden
            bool mAnyDepth = false;                   // the tree is asked for its names only, and is never shown
            std::unordered_set<u32> mPending = {};              // instances to hide on the next pass
            std::optional<core::error> mDepthError = {};
            scene_component_ids mIds = {};

            std::vector<node> mNodes = {};
            path_index mByPath = {};
            std::map<prefab_path, u32> mByPrefix = {};     // only during changes of kind
            std::deque<tree_use> mUses = {};
            std::unordered_map<assets::asset_id, u32> mUseOf = {};
            std::vector<copy_record> mCopies = {};
            std::unordered_map<u32, placing> mPlaces = {};
            std::map<u32, prefab_path> mWants = {};
            std::map<u32, u32> mWantFrames = {};    // a place an inner file gave: the ids of it that name its copy
            std::vector<local_transform> mTransforms = {};      // of the file's instances
            std::vector<part_change> mChanges = {};
            std::unordered_map<u32, prefab_path> mReferences = {};
            std::unordered_map<prefab_path, core::uuid, path_hash> mListed = {};
            std::vector<old_name> mOwnBack = {};                // the file's own rows by new name
            std::set<prefab_path> mUnapplied = {};
            std::set<kept_switch> mSwitches = {};               // off keys that wait for a type that can be switched
            std::set<prefab_path> mHidden = {};
            std::vector<u32> mEnded = {};                       // parts that ended when another part got a new kind
            std::unordered_map<u32, prefab_path> mAgain = {};   // what their names name now
            std::vector<assets::asset_id> mMissing = {};
            std::vector<u32> mOrder = {};                       // the node of every entry of the result
            std::vector<u32> mSlots = {};                       // the entries that text names
            std::unordered_map<u32, u32> mSlotOf = {};
            u32 mAnchor = TOP;                                  // what a part without a place hangs on
            u64 mParts = 0;
            u64 mLimit = 0;
            bool mLed = false;
            bool mDisturbed = false;

        public:
            std::vector<u32> deepInstances = {};      // in encounter order for diagnostics

        public:
            joiner(
              const prefab_file &file,
              const prefab_lookup &lookup,
              const ecs::component_registry &registry,
              const std::unordered_set<u32> *tooDeep,
              bool anyDepth = false
            ) :
                mFile(file),
                mLookup(lookup),
                mRegistry(registry),
                mTooDeep(tooDeep),
                mAnyDepth(anyDepth),
                mIds(scene_component_ids::resolve(registry)) {}

            [[nodiscard]] core::status shape(u64 limit) {
                mLimit = limit;
                CONJURE_TRY(make_nodes());
                CONJURE_TRY(apply_kinds());
                lead_text();
                hang_parts();
                move_parts();
                remove_parts();
                return order_parts();
            }

            [[nodiscard]] core::result<join_result> run() {
                CONJURE_TRY(shape(mFile.kind == prefab_file_kind::PREFAB ? MAX_PREFAB_PARTS : 0));
                give_guids();
                return write_result();
            }

            /// <summary>
            /// Another text of the file with every path led: the names come from this file's parts and the kinds
            /// it gives them, with nothing moved or removed.
            /// </summary>
            [[nodiscard]] core::result<prefab_file> led(const prefab_file &text) {
                CONJURE_TRY(make_nodes());
                CONJURE_TRY(apply_kinds());
                prefab_file out = text;
                const auto lead_place = [&](part_place &place) {
                    place.parent = lead(place.parent);
                    place.after = lead(place.after);
                };
                for (file_entity &entity : out.entities) {
                    lead_place(entity.place);
                }
                for (file_instance &instance : out.instances) {
                    lead_place(instance.place);
                }
                // The entries that were led first, so that one that has the new name already wins.
                std::map<prefab_path, file_change> changes = {};
                for (const bool wantLed : {true, false}) {
                    for (const file_change &entry : text.changes) {
                        const prefab_path name = lead(entry.part);
                        if ((name != entry.part) != wantLed) {
                            continue;
                        }
                        file_change &change = changes[name];
                        change.part = name;
                        change.removed = change.removed || entry.removed;
                        if (entry.place.has_value()) {
                            change.place = entry.place;
                            lead_place(*change.place);
                        }
                        if (entry.prefab.has_value()) {
                            change.prefab = entry.prefab;
                        }
                        merge_components(change.components, entry.components.root());
                    }
                }
                out.changes.clear();
                for (auto &[name, change] : changes) {
                    out.changes.push_back(std::move(change));
                }
                for (file_reference &row : out.references) {
                    row.part = lead(row.part);
                }
                std::map<prefab_path, core::uuid> guids = {};
                for (const bool wantLed : {true, false}) {
                    for (const listed_guid &row : text.guids) {
                        const prefab_path name = lead(row.part);
                        if ((name != row.part) == wantLed) {
                            guids[name] = row.guid;
                        }
                    }
                }
                out.guids.clear();
                for (const auto &[name, guid] : guids) {
                    out.guids.push_back({name, guid});
                }
                return out;
            }

            [[nodiscard]] core::result<std::vector<old_name>> led_rows(std::span<const old_name> rows) {
                CONJURE_TRY(make_nodes());
                CONJURE_TRY(apply_kinds());
                std::vector<old_name> out = {};
                for (const old_name &row : rows) {
                    old_name next = {lead(row.was), lead(row.now)};
                    if (next.was != next.now) {
                        out.push_back(std::move(next));
                    }
                }
                std::stable_sort(out.begin(), out.end(), [](const old_name &left, const old_name &right) {
                    return left.was < right.was;
                });
                out.erase(
                  std::unique(out.begin(), out.end(), [](const old_name &left, const old_name &right) {
                      return left.was == right.was;
                  }),
                  out.end()
                );
                return out;
            }

        private:
            /*===============================================================*/
            // The tree

            [[nodiscard]] u32 resolve(const prefab_path &name) const {
                const auto found = mByPath.find(name);
                return found == mByPath.end() ? NONE : found->second;
            }

            /// <summary>
            /// True when 'part' is 'above' or hangs somewhere below it.
            /// </summary>
            [[nodiscard]] bool is_below(u32 part, u32 above) const noexcept {
                for (u32 at = part; at != NONE; at = mNodes[at].parent) {
                    if (at == above) {
                        return true;
                    }
                }
                return false;
            }

            void detach(u32 part) {
                detail::rehang(mNodes, part, NONE);
            }

            void attach(u32 part, u32 to) {
                detail::rehang(mNodes, part, to);
            }

            [[nodiscard]] std::vector<u32> pre_order(u32 from) const {
                std::vector<u32> out = {};
                std::vector<u32> stack = {from};
                while (!stack.empty()) {
                    const u32 at = stack.back();
                    stack.pop_back();
                    out.push_back(at);
                    const std::vector<u32> &children = mNodes[at].children;
                    for (auto it = children.rbegin(); it != children.rend(); ++it) {
                        if (*it != NONE) {
                            stack.push_back(*it);
                        }
                    }
                }
                return out;
            }

            /// <summary>
            /// The instance a part belongs to: the node its name is asked of. An own part belongs to the file.
            /// </summary>
            [[nodiscard]] u32 owner_of(u32 part) const {
                const prefab_path &name = mNodes[part].name;
                return name.size() < 2 ? mAnchor : resolve(head(name, name.size() - 1));
            }

            /// <summary>
            /// What is left of a place whose end is gone.
            /// </summary>
            [[nodiscard]] u32 nearest(const prefab_path &place) const {
                for (usize count = place.size(); count > 1; --count) {
                    const u32 found = resolve(head(place, count - 1));
                    if (found != NONE) {
                        return found;
                    }
                }
                return mAnchor;
            }

            void end_part(u32 part) {
                node &ended = mNodes[part];
                const auto named = mByPath.find(ended.name);
                if (named != mByPath.end() && named->second == part) {
                    if (!mByPrefix.empty()) {
                        mByPrefix.erase(named->first);
                    }
                    mByPath.erase(named);
                }
                ended.alive = false;
                mWants.erase(part);
                mWantFrames.erase(part);
            }

            void set_want(u32 part, const std::optional<prefab_path> &place) {
                if (place.has_value()) {
                    mWants[part] = *place;
                    mWantFrames.erase(part);
                } else {
                    mWants.erase(part);
                    mWantFrames.erase(part);
                }
            }

            /*===============================================================*/
            // Inner prefabs

            /// <summary>
            /// The tree of a prefab among mUses, or NONE while the prefab is missing.
            /// </summary>
            [[nodiscard]] core::result<u32> find_use(const assets::asset_id &prefab) {
                const auto known = mUseOf.find(prefab);
                if (known != mUseOf.end()) {
                    return known->second;
                }
                std::shared_ptr<const joined_tree> tree = nullptr;
                if (mLookup.find != nullptr && !prefab.is_null()) {
                    tree = mLookup.find(mLookup.user, prefab);
                }
                u32 index = NONE;
                if (tree == nullptr) {
                    mMissing.push_back(prefab);
                } else {
                    if (tree->archive == nullptr || tree->table.empty() ||
                      tree->table.size() != tree->archive->entity_count()) {
                        return core::make_error(
                          scene_error::BAD_FORMAT,
                          "'{}': the tree of the prefab {} does not have one row for each of its parts",
                          mFile.name,
                          prefab
                        );
                    }
                    tree_use use = {};
                    use.prefab = prefab;
                    for (const old_name &row : tree->oldIds) {
                        use.rows.emplace(row.was, row.now);
                    }
                    use.back = rows_by_new_name(tree->oldIds);
                    use.tree = std::move(tree);
                    index = static_cast<u32>(mUses.size());
                    mUses.push_back(std::move(use));
                }
                mUseOf.emplace(prefab, index);
                return index;
            }

            /// <summary>
            /// The tree whose rows lead the names below the copy 'root', or nullptr: for a part that is no copy,
            /// and for a copy whose prefab is missing.
            /// </summary>
            [[nodiscard]] tree_use *tree_of(u32 root) {
                node &copy = mNodes[root];
                if (!copy.root || copy.placeholder) {
                    return nullptr;
                }
                if (copy.rows == NONE) {
                    // A copy that came inside another prefab's tree: its own prefab is only asked for when a name
                    // goes through it. A tree that is no tree counts as missing here; the instance that names it
                    // directly reports it.
                    const core::result<u32> found = find_use(copy.prefab);
                    if (!found.has_value() || found.value() == NONE) {
                        return nullptr;
                    }
                    copy.rows = found.value();
                }
                return &mUses[copy.rows];
            }

            /// <summary>
            /// Makes the nodes of every part of a tree but its root, below the node 'root' that stands for it,
            /// and returns the copy's place in mCopies. The root's children come to stand in the tree's order.
            /// </summary>
            [[nodiscard]] core::result<u32> copy_tree(u32 useIndex, u32 root) {
                tree_use &use = mUses[useIndex];
                const joined_tree &tree = *use.tree;
                const u32 count = static_cast<u32>(tree.table.size());
                if (mLimit != 0) {
                    mParts += count - 1;
                    if (mParts > mLimit) {
                        return core::make_error(
                          scene_error::PREFAB_TOO_LARGE,
                          "'{}': with the prefab {} it has more than {} parts",
                          mFile.name,
                          use.prefab,
                          MAX_PREFAB_PARTS
                        );
                    }
                }
                if (use.parents.empty()) {
                    use.parents = detail::archive_parents(*tree.archive, mIds);
                }
                const prefab_path rootName = mNodes[root].name;
                copy_record record = {};
                record.use = useIndex;
                record.root = root;
                record.first = static_cast<u32>(mNodes.size());
                // No reserve here: it would set the list's room to exactly what this copy needs, so every copy
                // of a level with thousands of them would move all the nodes before it.
                for (u32 entry = 1; entry < count; ++entry) {
                    node part = {};
                    part.name = join_paths(rootName, tree.table[entry].path);
                    if (part.name.size() > MAX_PREFAB_PATH_LENGTH) {
                        // No links or names of this copy have been installed yet. Drop its unfinished nodes.
                        mNodes.resize(record.first);
                        note_depth(root, use.prefab);
                        if (deepInstances.empty()) {
                            return *mDepthError;
                        }
                        return NONE;
                    }
                    part.from = recipe::INNER;
                    part.use = useIndex;
                    part.entry = entry;
                    part.copy = static_cast<u32>(mCopies.size());
                    part.root = tree.table[entry].owner == entry;
                    part.placeholder = tree.table[entry].placeholder;
                    if (part.root) {
                        const std::optional<prefab_instance> marker =
                          detail::read_component<prefab_instance>(*tree.archive, entry, mIds.prefabInstance);
                        if (marker.has_value()) {
                            part.prefab = marker->prefab.id();
                        }
                    }
                    mNodes.push_back(std::move(part));
                }
                for (u32 entry = 1; entry < count; ++entry) {
                    const u32 above = use.parents[entry];
                    if (above == NO_ENTRY || above >= count) {
                        return core::make_error(
                          scene_error::BAD_FORMAT,
                          "'{}': the prefab {} has a second part without a parent",
                          mFile.name,
                          use.prefab
                        );
                    }
                    const u32 part = record.node_of(entry);
                    attach(part, record.node_of(above));
                    mByPath[mNodes[part].name] = part;
                    if (!mByPrefix.empty()) {
                        mByPrefix[mNodes[part].name] = part;
                    }
                }
                for (const waiting_part &waiting : tree.waiting) {
                    if (waiting.entry == 0 || waiting.entry >= count) {
                        continue;
                    }
                    const u32 waits = record.node_of(waiting.entry);
                    mWants[waits] =
                      waiting.place == tree.table[0].path ? rootName : join_paths(rootName, waiting.place);
                    mWantFrames[waits] = static_cast<u32>(rootName.size()) + waiting.frame;
                }
                mCopies.push_back(record);
                return static_cast<u32>(mCopies.size() - 1);
            }

            /// <summary>
            /// Remember the first failure. A scene can retry with a placeholder for each independent offending
            /// copy. If its ancestor is already going away, wait for the new depth before hiding this one too.
            /// </summary>
            void note_depth(u32 part, const assets::asset_id &prefab) {
                u32 instance = NONE;
                for (u32 at = part; at != NONE && at != TOP; at = mNodes[at].parent) {
                    const u32 top = resolve(head(mNodes[at].name, 1));
                    if (top == NONE || mNodes[top].instance == NONE) {
                        continue;
                    }
                    if (mPending.contains(mNodes[top].instance)) {
                        return;
                    }
                    if (instance == NONE) {
                        instance = mNodes[top].instance;
                    }
                    if (mPending.empty()) {
                        break;
                    }
                }
                if (!mDepthError.has_value()) {
                    const assets::asset_id named = instance == NONE ? prefab : mFile.instances[instance].prefab;
                    mDepthError = too_deep(part, named);
                }
                if (mTooDeep != nullptr && instance != NONE && !mTooDeep->contains(instance)) {
                    mPending.insert(instance);
                    deepInstances.push_back(instance);
                }
            }

            [[nodiscard]] core::error too_deep(u32 part, const assets::asset_id &named) const {
                if (named.is_null()) {
                    return core::make_error(
                      scene_error::HIERARCHY_TOO_DEEP,
                      "'{}': the part {} would lie deeper than {} levels",
                      mFile.name,
                      path_text(mNodes[part].name),
                      MAX_HIERARCHY_DEPTH
                    );
                }
                return core::make_error(
                  scene_error::HIERARCHY_TOO_DEEP,
                  "'{}': with the prefab {} a part would lie deeper than {} levels",
                  mFile.name,
                  named,
                  MAX_HIERARCHY_DEPTH
                );
            }

            /*===============================================================*/
            // Step 1: a node for every part

            [[nodiscard]] core::result<void> make_nodes() {
                const bool prefab = mFile.kind == prefab_file_kind::PREFAB;
                if (prefab && mFile.entities.empty()) {
                    return core::make_error(scene_error::BAD_FORMAT, "'{}': a prefab needs a root", mFile.name);
                }
                // Even an unavailable prefab occupies one root. Such a file may never call copy_tree.
                mParts = static_cast<u64>(mFile.entities.size()) + mFile.instances.size();
                if (mLimit != 0 && mParts > mLimit) {
                    return core::make_error(
                      scene_error::PREFAB_TOO_LARGE,
                      "'{}': the prefab has more than {} parts",
                      mFile.name,
                      MAX_PREFAB_PARTS
                    );
                }
                mNodes.emplace_back();
                for (u32 index = 0; index < mFile.entities.size(); ++index) {
                    node part = {};
                    part.name.ids.push_back(mFile.entities[index].guid);
                    part.from = recipe::OWN;
                    part.entry = index;
                    part.guid = mFile.entities[index].guid;
                    part.text = true;
                    CONJURE_TRY(add_named(std::move(part)));
                }
                if (prefab) {
                    attach(1, TOP);
                    mAnchor = 1;
                }
                const ecs::component_info &transformInfo = mRegistry.info(mIds.localTransform);
                mTransforms.resize(mFile.instances.size());
                for (u32 index = 0; index < mFile.instances.size(); ++index) {
                    const file_instance &instance = mFile.instances[index];
                    const core::result<void> read =
                      ecs::read_component_json(transformInfo, &mTransforms[index], instance.transform.root());
                    if (!read.has_value()) {
                        return core::make_error(
                          ecs::ecs_error::SERIALIZATION_FAILED,
                          "'{}': the transform of the instance {}: {}",
                          mFile.name,
                          instance.guid,
                          read.get_error().message()
                        );
                    }
                    const bool hidden = mTooDeep != nullptr && mTooDeep->contains(index);
                    u32 use = NONE;
                    if (!hidden) {
                        CONJURE_TRY_ASSIGN(use, find_use(instance.prefab));
                    }
                    node part = {};
                    part.name.ids.push_back(instance.guid);
                    part.from = use == NONE ? recipe::PLACEHOLDER : recipe::INNER;
                    part.use = use;
                    part.rows = use;
                    part.instance = index;
                    part.prefab = instance.prefab;
                    part.guid = instance.guid;
                    part.root = true;
                    part.placeholder = use == NONE;
                    const u32 root = static_cast<u32>(mNodes.size());
                    CONJURE_TRY(add_named(std::move(part)));
                    if (use != NONE) {
                        CONJURE_TRY_ASSIGN(const u32 copy, copy_tree(use, root));
                        mNodes[root].copy = copy;
                    }
                }
                if (mDepthError.has_value()) {
                    return *mDepthError;
                }
                return core::result<void>::success();
            }

            [[nodiscard]] core::result<void> add_named(node part) {
                const u32 index = static_cast<u32>(mNodes.size());
                if (!mByPath.emplace(part.name, index).second) {
                    return core::make_error(
                      scene_error::DUPLICATE_GUID,
                      "'{}': the guid {} is there twice among its parts and instances",
                      mFile.name,
                      part.guid
                    );
                }
                mNodes.push_back(std::move(part));
                return core::result<void>::success();
            }

            /*===============================================================*/
            // Names

            /// <summary>
            /// True when 'name' names nothing below the copy 'root', and that is known.
            /// </summary>
            [[nodiscard]] bool names_nothing(u32 root, const prefab_path &name) {
                u32 at = root;
                prefab_path whole = mNodes[root].name;
                for (const core::uuid &id : name.ids) {
                    whole.ids.push_back(id);
                    const u32 found = resolve(whole);
                    if (found == NONE) {
                        // Below a copy whose prefab is missing nobody knows the names.
                        return at == root || !mNodes[at].root || tree_of(at) != nullptr;
                    }
                    at = found;
                }
                return false;
            }

            [[nodiscard]] prefab_path lead_once(const prefab_path &text) {
                u32 at = TOP;
                prefab_path out = {};
                prefab_path rest = text;
                while (!rest.empty()) {
                    tree_use *use = at == TOP ? nullptr : tree_of(at);
                    if (use != nullptr && !use->rows.empty()) {
                        for (u32 step = 0; step < LEAD_LIMIT; ++step) {
                            bool moved = false;
                            for (usize count = rest.size(); count > 0 && !moved; --count) {
                                const prefab_path start = head(rest, count);
                                const auto row = use->rows.find(start);
                                if (row != use->rows.end() && names_nothing(at, start)) {
                                    rest = join_paths(row->second, rest, count);
                                    moved = true;
                                }
                            }
                            if (!moved) {
                                break;
                            }
                        }
                    }
                    prefab_path next = out;
                    next.ids.push_back(rest.ids.front());
                    const u32 found = resolve(next);
                    if (found == NONE) {
                        return join_paths(out, rest);
                    }
                    out = std::move(next);
                    rest.ids.erase(rest.ids.begin());
                    at = found;
                }
                return out;
            }

            /// <summary>
            /// A path as the text has it, as the prefabs on its way call that part now: from the outermost copy
            /// inwards, and again from the top until nothing changes.
            /// </summary>
            [[nodiscard]] prefab_path lead(const prefab_path &text) {
                prefab_path name = text;
                for (u32 round = 0; round < LEAD_LIMIT; ++round) {
                    prefab_path next = lead_once(name);
                    if (next == name) {
                        break;
                    }
                    name = std::move(next);
                }
                if (name != text) {
                    mLed = true;
                }
                return name;
            }

            /// <summary>
            /// The first name of a part: its name led backwards, one step at a time, through the file's own rows
            /// and the rows of the prefabs on its way.
            /// </summary>
            [[nodiscard]] prefab_path first_name(const prefab_path &today) {
                struct candidate {
                    bool whole = false;     // its new name reaches the end of the name
                    usize reach = 0;        // how far along the name its new name reaches
                    u32 rank = 0;           // 2: a row of the file itself. 1: a row of a prefab
                    prefab_path name = {};
                };
                prefab_path name = today;
                for (u32 step = 0; step < LEAD_LIMIT; ++step) {
                    std::vector<candidate> found = {};
                    for (usize count = name.size(); count > 0; --count) {
                        const old_name *row = row_leading_to(mOwnBack, head(name, count));
                        if (row != nullptr) {
                            found.push_back({count == name.size(), count, 2, join_paths(row->was, name, count)});
                            break;
                        }
                    }
                    prefab_path start = {};
                    for (usize depth = 0; depth < name.size(); ++depth) {
                        const u32 at = depth == 0 ? TOP : resolve(start);
                        if (at == NONE) {
                            break;
                        }
                        tree_use *use = at == TOP ? nullptr : tree_of(at);
                        if (use != nullptr && !use->back.empty()) {
                            for (usize count = name.size() - depth; count > 0; --count) {
                                prefab_path below = {};
                                below.ids.assign(
                                  name.ids.begin() + static_cast<isize>(depth),
                                  name.ids.begin() + static_cast<isize>(depth + count)
                                );
                                // Today's name is led back only by a row whose new name the prefab gives a part
                                // today: the rows a copy left behind when it ended name parts that are gone.
                                if (name == today && !use->gives(below)) {
                                    continue;
                                }
                                const old_name *row = row_leading_to(use->back, below);
                                if (row != nullptr) {
                                    prefab_path led = join_paths(start, row->was);
                                    led = join_paths(led, name, depth + count);
                                    found.push_back({count == name.size() - depth, depth + count, 1, std::move(led)});
                                    break;
                                }
                            }
                        }
                        start.ids.push_back(name.ids[depth]);
                    }
                    if (found.empty()) {
                        break;
                    }
                    // A row about the part itself, then the file's own, then the one that reaches furthest, and
                    // among equal ones the innermost prefab's, which is the last that was found.
                    usize best = 0;
                    for (usize index = 1; index < found.size(); ++index) {
                        const candidate &other = found[index];
                        const candidate &kept = found[best];
                        const auto key = [](const candidate &row) {
                            return std::tuple(row.whole, row.whole ? row.reach : usize{0}, row.rank, row.reach);
                        };
                        if (key(other) >= key(kept)) {
                            best = index;
                        }
                    }
                    name = std::move(found[best].name);
                }
                return name;
            }

            /*===============================================================*/
            // Step 2: a part that is an instance of another prefab from here on, or of none

            [[nodiscard]] core::result<void> apply_kinds() {
                std::vector<const file_change *> kinds = {};
                std::set<prefab_path> written = {};
                for (const file_change &change : mFile.changes) {
                    if (change.prefab.has_value()) {
                        kinds.push_back(&change);
                        written.insert(change.part);
                    }
                }
                // From the outside in: what a part is decides which rows lead the names below it.
                std::stable_sort(kinds.begin(), kinds.end(), [](const file_change *left, const file_change *right) {
                    return left->part.size() < right->part.size();
                });
                for (const file_change *change : kinds) {
                    if (!mPending.empty() && !change->part.empty()) {
                        const u32 root = resolve_own(change->part.ids.front());
                        if (root != NONE && mPending.contains(mNodes[root].instance)) {
                            continue;
                        }
                    }
                    const prefab_path name = lead(change->part);
                    // An entry that has the new name already wins over one that is led to it.
                    if (name != change->part && written.contains(name)) {
                        continue;
                    }
                    const u32 part = resolve(name);
                    if (part == NONE) {
                        continue;       // step 3 keeps the entry as text
                    }
                    if (name.size() < 2) {
                        CONJURE_LOG_WARN(
                          LOG_SCENE,
                          "'{}': the entry that gives {} another prefab is ignored: what an instance of the file is "
                          "an instance of stands in its 'instances'",
                          mFile.name,
                          path_text(change->part)
                        );
                        continue;
                    }
                    const assets::asset_id now = mNodes[part].root ? mNodes[part].prefab : assets::asset_id{};
                    if (now != *change->prefab) {
                        if (mByPrefix.empty()) {
                            mByPrefix.insert(mByPath.begin(), mByPath.end());
                        }
                        CONJURE_TRY(change_kind(part, *change->prefab));
                    }
                }
                mByPrefix.clear();
                if (mDepthError.has_value()) {
                    return *mDepthError;
                }
                return core::result<void>::success();
            }

            /// <summary>
            /// 'part' becomes an instance of 'prefab', or a plain part for none. Its name and place stay, all else
            /// starts anew. What others hung below it stays.
            /// </summary>
            [[nodiscard]] core::result<void> change_kind(u32 part, const assets::asset_id &prefab) {
                const prefab_path name = mNodes[part].name;
                const auto mine = [&](u32 other) {
                    const node &candidate = mNodes[other];
                    return other != part && other != TOP && candidate.alive && candidate.name.size() > name.size() &&
                      candidate.name.starts_with(name);
                };
                // Parts of others that hang on it or on one of its parts hang on it from now on, in their order.
                std::vector<u32> kept = {};
                for (const u32 below : pre_order(part)) {
                    if (below == part || mine(below)) {
                        continue;
                    }
                    const u32 above = mNodes[below].parent;
                    if (above == part || mine(above)) {
                        kept.push_back(below);
                    }
                }
                for (const u32 other : kept) {
                    detach(other);
                }
                // Its own parts end, wherever they hang. What others hung on one of them outside goes up to the
                // nearest part that stays.
                std::vector<u32> ended = detail::parts_under(mByPrefix, name);
                std::erase(ended, part);
                for (const u32 other : ended) {
                    u32 stays = mNodes[other].parent;
                    while (stays != NONE && mine(stays)) {
                        stays = mNodes[stays].parent;
                    }
                    const std::vector<u32> children = mNodes[other].children;
                    for (const u32 child : children) {
                        if (child != NONE && !mine(child)) {
                            if (stays == NONE) {
                                detach(child);
                            } else {
                                attach(child, stays);
                            }
                        }
                    }
                }
                for (const u32 other : ended) {
                    detach(other);
                }
                for (const u32 other : ended) {
                    mNodes[other].children.clear();
                    mNodes[other].parent = NONE;
                    end_part(other);
                    mEnded.push_back(other);
                }
                mNodes[part].children.clear();
                mParts -= std::min<u64>(mParts, ended.size());

                u32 use = NONE;
                if (!prefab.is_null()) {
                    CONJURE_TRY_ASSIGN(use, find_use(prefab));
                }
                mNodes[part].root = !prefab.is_null();
                mNodes[part].prefab = prefab;
                mNodes[part].placeholder = !prefab.is_null() && use == NONE;
                mNodes[part].rows = use;
                if (use == NONE) {
                    mNodes[part].from = recipe::BARE;
                } else {
                    CONJURE_TRY_ASSIGN(const u32 copy, copy_tree(use, part));
                    if (copy == NONE) {
                        // This instance will be a placeholder. Finish checking the other instances first.
                        return core::result<void>::success();
                    }
                    mNodes[part].from = recipe::BODY;
                    mNodes[part].copy = copy;
                }
                for (const u32 other : kept) {
                    attach(other, part);
                }
                // The place a part waits for may be there now. The parts of the file itself hang nowhere yet, so
                // the walk starts at the top of what the part hangs in.
                if (!mWants.empty()) {
                    u32 top = part;
                    while (mNodes[top].parent != NONE) {
                        top = mNodes[top].parent;
                    }
                    for (const u32 waiting : pre_order(top)) {
                        const auto want = mWants.find(waiting);
                        if (want == mWants.end()) {
                            continue;
                        }
                        const u32 to = resolve(want->second);
                        if (to != NONE && !is_below(to, waiting)) {
                            attach(waiting, to);
                            mWantFrames.erase(want->first);
                            mWants.erase(want);
                        }
                    }
                }
                mDisturbed = true;
                return core::result<void>::success();
            }

            /*===============================================================*/
            // Step 3: every other path of the text is led

            void lead_text() {
                std::map<prefab_path, u32> byName = {};
                const auto change_for = [&](const prefab_path &name) -> part_change & {
                    const auto [found, added] = byName.emplace(name, static_cast<u32>(mChanges.size()));
                    if (added) {
                        mChanges.emplace_back();
                    }
                    return mChanges[found->second];
                };
                // The entries that were led first, so that one that has the new name already wins.
                for (const bool wantLed : {true, false}) {
                    for (const file_change &entry : mFile.changes) {
                        const prefab_path name = lead(entry.part);
                        if ((name != entry.part) != wantLed) {
                            continue;
                        }
                        part_change &change = change_for(name);
                        change.text.push_back(entry.part);
                        change.removed = change.removed || entry.removed;
                        if (entry.place.has_value()) {
                            part_place place = *entry.place;
                            place.parent = lead(place.parent);
                            place.after = lead(place.after);
                            change.place = std::move(place);
                        }
                        merge_components(change.components, entry.components.root());
                    }
                }
                for (const auto &[name, index] : byName) {
                    part_change &change = mChanges[index];
                    const u32 part = resolve(name);
                    change.part = part;
                    if (part == NONE) {
                        continue;
                    }
                    if (name.size() < 2) {
                        // An own part says everything in its entry: a change for it does nothing. An instance of
                        // the file takes values, and nothing else.
                        if (mNodes[part].from == recipe::OWN) {
                            continue;
                        }
                        if (change.removed || change.place.has_value()) {
                            CONJURE_LOG_WARN(
                              LOG_SCENE,
                              "'{}': an entry removes or moves the instance {}, which its 'instances' place: ignored",
                              mFile.name,
                              path_text(name)
                            );
                            change.removed = false;
                            change.place.reset();
                        }
                    }
                    mNodes[part].change = index;
                }
                for (const file_reference &row : mFile.references) {
                    mReferences[row.number] = lead(row.part);
                }
                for (const listed_guid &row : mFile.guids) {
                    mListed[lead(row.part)] = row.guid;
                }
                mOwnBack = rows_by_new_name(mFile.oldIds);
                // An entity field of an inner prefab that named a part which ended names the part that has that
                // name now, if there is one: the prefab in that place can use the same names.
                for (const u32 part : mEnded) {
                    mAgain.emplace(part, lead(mNodes[part].name));
                }
            }

            /// <summary>
            /// Adds the components of an entry of the text to what earlier entries said about the same part. A
            /// later entry wins, component by component; in a keyed list, entry by entry.
            /// </summary>
            void merge_components(document &into, value from) const {
                for (const auto [name, edit] : from.members()) {
                    const value before = into.root()[name];
                    const ecs::component_info *info = readable_component(mRegistry, name);
                    const ecs::keyed_list_hook *hook = info == nullptr ? nullptr : info->serializer.keyedList;
                    if (hook == nullptr || !before["list"].is_array() || !edit["list"].is_array()) {
                        into.set(name, edit);
                        continue;
                    }
                    const auto row_key = [&](value row) {
                        return std::pair(
                          document::from_value(row[hook->keyMember]).to_canonical_string(),
                          row["nth"].as_u64()
                        );
                    };
                    std::set<std::pair<std::string, u64>> again = {};
                    for (const value row : edit["list"]) {
                        if (!row.contains("add")) {
                            again.insert(row_key(row));
                        }
                    }
                    document rows = document::array();
                    for (const value row : before["list"]) {
                        if (row.contains("add") || !again.contains(row_key(row))) {
                            rows.push_back(row);
                        }
                    }
                    for (const value row : edit["list"]) {
                        rows.push_back(row);
                    }
                    document merged = document::from_value(edit);
                    merged.set("list", rows);
                    into.set(name, merged);
                }
            }

            /*===============================================================*/
            // Step 4: places

            void hang_parts() {
                const auto hang = [&](u32 part, const part_place &text) {
                    const prefab_path place = lead(text.parent);
                    mPlaces[part] = placing{lead(text.after), text.order};
                    mNodes[part].placed = true;
                    mNodes[part].safe = true;
                    u32 to = place.empty() ? mAnchor : resolve(place);
                    if (to == NONE || is_below(to, part)) {
                        // Its parent is gone: the nearest place that is left, until the parent is back.
                        mWants[part] = place;
                        mWantFrames.erase(part);
                        to = to == NONE ? nearest(place) : mAnchor;
                        mNodes[part].waits = true;
                        mDisturbed = true;
                    }
                    if (is_below(to, part)) {
                        to = mAnchor;
                    }
                    attach(part, to);
                };
                const u32 firstOwn = mFile.kind == prefab_file_kind::PREFAB ? 1 : 0;
                for (u32 index = firstOwn; index < mFile.entities.size(); ++index) {
                    hang(resolve_own(mFile.entities[index].guid), mFile.entities[index].place);
                }
                for (const file_instance &instance : mFile.instances) {
                    hang(resolve_own(instance.guid), instance.place);
                }
            }

            [[nodiscard]] u32 resolve_own(const core::uuid &id) const {
                prefab_path name = {};
                name.ids.push_back(id);
                return resolve(name);
            }

            void move_parts() {
                std::vector<u32> todo = {};
                for (u32 index = 0; index < mChanges.size(); ++index) {
                    const part_change &change = mChanges[index];
                    const u32 part = changed_part(index);
                    if (!change.place.has_value() || part == NONE) {
                        continue;
                    }
                    mPlaces[part] = placing{change.place->after, change.place->order};
                    mNodes[part].placed = true;
                    todo.push_back(index);
                }
                // In rounds: a move can wait for another one that makes room for it.
                while (!todo.empty()) {
                    std::vector<u32> left = {};
                    for (const u32 index : todo) {
                        part_change &change = mChanges[index];
                        const u32 part = change.part;
                        const prefab_path &place = change.place->parent;
                        u32 to = place.empty() ? mAnchor : resolve(place);
                        const u32 owner = owner_of(part);
                        std::optional<prefab_path> want = {};
                        if (to == NONE) {
                            want = place;
                            to = nearest(place);
                            change.stuck = true;
                            if (owner != NONE && is_below(to, owner) && !is_below(to, part)) {
                                mNodes[part].waits = true;
                            }
                        }
                        if (mNodes[part].parent == to) {
                            set_want(part, want);
                            continue;
                        }
                        if (is_below(to, part) || owner == NONE || !is_below(to, owner)) {
                            left.push_back(index);
                            continue;
                        }
                        attach(part, to);
                        set_want(part, want);
                        mDisturbed = true;
                    }
                    if (left.size() == todo.size()) {
                        break;
                    }
                    todo = std::move(left);
                }
                if (!todo.empty()) {
                    // Each would hang on the other, or outside the instance it belongs to. Such a part keeps its
                    // place among its siblings too: the order the entry gives is meant for the other parent.
                    for (const u32 index : todo) {
                        mChanges[index].stuck = true;
                        mNodes[mChanges[index].part].placed = false;
                        mPlaces.erase(mChanges[index].part);
                    }
                    CONJURE_LOG_WARN(
                      LOG_SCENE,
                      "'{}': {} moved parts cannot hang where the file puts them and stay where they are, the first "
                      "is {}",
                      mFile.name,
                      todo.size(),
                      path_text(mChanges[todo.front()].text.front())
                    );
                }
                for (u32 index = 0; index < mChanges.size(); ++index) {
                    const part_change &change = mChanges[index];
                    if (change.part == NONE || change.stuck) {
                        mUnapplied.insert(change.text.begin(), change.text.end());
                    }
                    const u32 part = changed_part(index);
                    if (change.place.has_value() && part != NONE && mWants.contains(part)) {
                        mNodes[part].safe = true;
                    }
                }
            }

            /// <summary>
            /// The part a change of mChanges is applied to, or NONE: for a part that is not there, and for an own
            /// part, which takes no changes.
            /// </summary>
            [[nodiscard]] u32 changed_part(u32 index) const {
                const u32 part = mChanges[index].part;
                return part != NONE && mNodes[part].change == index ? part : NONE;
            }

            void remove_parts() {
                std::set<prefab_path> removedNames = {};
                std::vector<u32> removed = {};
                for (u32 part = 1; part < mNodes.size(); ++part) {
                    const node &candidate = mNodes[part];
                    if (candidate.alive && candidate.change != NONE && mChanges[candidate.change].removed) {
                        removed.push_back(part);
                        removedNames.insert(candidate.name);
                    }
                }
                if (!removed.empty()) {
                    mDisturbed = true;
                }
                // From the outside in.
                std::stable_sort(removed.begin(), removed.end(), [&](u32 left, u32 right) {
                    return mNodes[left].name.size() < mNodes[right].name.size();
                });
                for (const u32 part : removed) {
                    if (!is_below(part, TOP)) {
                        continue;
                    }
                    // The topmost parts below it that stay go one up, with all below them, and wait there.
                    std::vector<u32> staying = {};
                    for (const u32 below : pre_order(part)) {
                        if (below == part || !mNodes[below].safe) {
                            continue;
                        }
                        bool covered = false;
                        for (u32 at = mNodes[below].parent; at != part && at != NONE; at = mNodes[at].parent) {
                            covered = covered || mNodes[at].safe;
                        }
                        if (!covered) {
                            staying.push_back(below);
                        }
                    }
                    for (const u32 below : staying) {
                        const node &above = mNodes[mNodes[below].parent];
                        if (!mWants.contains(below) && above.alive) {
                            mWants[below] = above.name;
                            mWantFrames.erase(below);
                        }
                        attach(below, mNodes[part].parent);
                        mNodes[below].waits = true;
                    }
                    // Everything else goes with it, and nobody removed those by themselves.
                    for (const u32 below : pre_order(part)) {
                        if (!removedNames.contains(mNodes[below].name)) {
                            mHidden.insert(mNodes[below].name);
                        }
                        end_part(below);
                    }
                    detach(part);
                }
                if (!mDisturbed) {
                    return;
                }
                // Parts of a removed instance that hang elsewhere go with it.
                for (const u32 part : pre_order(TOP)) {
                    if (part == TOP || owner_is_there(part)) {
                        continue;
                    }
                    const std::vector<u32> children = mNodes[part].children;
                    for (const u32 child : children) {
                        if (child != NONE) {
                            attach(child, mNodes[part].parent);
                        }
                    }
                    if (!removedNames.contains(mNodes[part].name)) {
                        mHidden.insert(mNodes[part].name);
                    }
                    end_part(part);
                    detach(part);
                }
                // Nobody hangs outside the instance it belongs to.
                for (const u32 part : pre_order(TOP)) {
                    if (part == TOP || mNodes[part].name.size() < 2) {
                        continue;
                    }
                    const u32 owner = owner_of(part);
                    if (owner == NONE || is_below(part, owner)) {
                        continue;
                    }
                    const u32 above = mNodes[part].parent;
                    mWants[part] = above == TOP ? prefab_path{} : mNodes[above].name;
                    mWantFrames.erase(part);
                    attach(part, owner);
                    mNodes[part].waits = true;
                }
            }

            /// <summary>
            /// True while every instance a part's name goes through is there.
            /// </summary>
            [[nodiscard]] bool owner_is_there(u32 part) const {
                const prefab_path &name = mNodes[part].name;
                for (usize count = name.size(); count > 1; --count) {
                    if (resolve(head(name, count - 1)) == NONE) {
                        return false;
                    }
                }
                return true;
            }

            /*===============================================================*/
            // Step 5: order, entries and guids

            void arrange(u32 above) {
                std::vector<u32> &children = mNodes[above].children;
                std::vector<u32> natural = {};
                std::vector<u32> atStart = {};
                std::vector<u32> atEnd = {};
                std::vector<u32> waiting = {};
                std::unordered_map<u32, std::vector<u32>> behind = {};
                for (const u32 child : children) {
                    if (!mNodes[child].placed && !mNodes[child].waits) {
                        natural.push_back(child);
                    }
                }
                const std::unordered_set<u32> anchors(natural.begin(), natural.end());
                for (const u32 child : children) {
                    if (mNodes[child].waits) {
                        waiting.push_back(child);
                    } else if (mNodes[child].placed) {
                        const placing &place = mPlaces[child];
                        const u32 after = place.after.empty() ? NONE : resolve(place.after);
                        if (place.after.empty()) {
                            atStart.push_back(child);
                        } else if (after != NONE && anchors.contains(after)) {
                            behind[after].push_back(child);
                        } else {
                            // Its anchor is gone, moved away, or placed itself: at the end.
                            atEnd.push_back(child);
                        }
                    }
                }
                const auto by_order = [&](std::vector<u32> &group) {
                    std::sort(group.begin(), group.end(), [&](u32 left, u32 right) {
                        const u32 leftOrder = mPlaces[left].order;
                        const u32 rightOrder = mPlaces[right].order;
                        if (leftOrder != rightOrder) {
                            return leftOrder < rightOrder;
                        }
                        return mNodes[left].name.ids.back() < mNodes[right].name.ids.back();
                    });
                };
                std::vector<u32> out = {};
                out.reserve(children.size());
                by_order(atStart);
                out.insert(out.end(), atStart.begin(), atStart.end());
                for (const u32 child : natural) {
                    out.push_back(child);
                    const auto group = behind.find(child);
                    if (group != behind.end()) {
                        by_order(group->second);
                        out.insert(out.end(), group->second.begin(), group->second.end());
                    }
                }
                by_order(atEnd);
                out.insert(out.end(), atEnd.begin(), atEnd.end());
                out.insert(out.end(), waiting.begin(), waiting.end());
                children = std::move(out);
            }

            [[nodiscard]] core::result<void> order_parts() {
                for (node &part : mNodes) {
                    std::erase(part.children, NONE);
                }
                std::set<u32> disordered = {};
                for (u32 part = 1; part < mNodes.size(); ++part) {
                    const node &candidate = mNodes[part];
                    if (candidate.alive && candidate.parent != NONE && (candidate.placed || candidate.waits)) {
                        disordered.insert(candidate.parent);
                    }
                }
                for (const u32 above : disordered) {
                    arrange(above);
                }
                struct visit {
                    u32 part = NONE;
                    u32 depth = 0;
                };
                std::vector<visit> stack = {};
                const std::vector<u32> &roots = mNodes[TOP].children;
                for (usize index = roots.size(); index > 0; --index) {
                    stack.push_back({roots[index - 1], 0});
                    mNodes[roots[index - 1]].sibling = static_cast<u32>(index - 1);
                }
                while (!stack.empty()) {
                    const visit at = stack.back();
                    stack.pop_back();
                    if (!mAnyDepth && at.depth >= MAX_HIERARCHY_DEPTH) {
                        note_depth(at.part, assets::asset_id{});
                        if (deepInstances.empty()) {
                            return *mDepthError;
                        }
                        continue;
                    }
                    mNodes[at.part].outEntry = static_cast<u32>(mOrder.size());
                    mOrder.push_back(at.part);
                    const std::vector<u32> &children = mNodes[at.part].children;
                    for (usize index = children.size(); index > 0; --index) {
                        stack.push_back({children[index - 1], at.depth + 1});
                        mNodes[children[index - 1]].sibling = static_cast<u32>(index - 1);
                    }
                }
                if (mDepthError.has_value()) {
                    return *mDepthError;
                }
                return core::result<void>::success();
            }

            void give_guids() {
                // An own part and an instance of the file carry their guid, a row of "guids" gives one, and every
                // other part derives its own: a scene along the part's first name, so that it is the same before
                // and after a part got a new path, a prefab along the name, which no two of its parts share.
                std::unordered_set<core::uuid> taken = {};
                struct derived {
                    u32 part = NONE;
                    prefab_path first = {};
                };
                std::vector<derived> ledBack = {};
                std::vector<derived> plain = {};
                const bool scene = mFile.kind == prefab_file_kind::SCENE;
                for (const u32 part : mOrder) {
                    node &named = mNodes[part];
                    if (named.name.size() < 2) {
                        taken.insert(named.guid);
                        continue;
                    }
                    const auto listed = mListed.find(named.name);
                    if (listed != mListed.end()) {
                        named.guid = listed->second;
                        taken.insert(named.guid);
                        continue;
                    }
                    prefab_path first = scene ? first_name(named.name) : named.name;
                    const bool led = first != named.name;
                    (led ? ledBack : plain).push_back({part, std::move(first)});
                }
                // A part whose name was led back had its guid first. One that is put in its old place takes the
                // next free one.
                for (const std::vector<derived> *group : {&ledBack, &plain}) {
                    for (const derived &entry : *group) {
                        prefab_path below = {};
                        below.ids.assign(entry.first.ids.begin() + 1, entry.first.ids.end());
                        core::uuid id = derived_member_guid(entry.first.ids.front(), below);
                        for (usize tries = 0; tries <= mOrder.size() && taken.contains(id); ++tries) {
                            id = instance_member_guid(id, entry.first.ids.back(), 0);
                        }
                        taken.insert(id);
                        mNodes[entry.part].guid = id;
                    }
                }
            }

            /*===============================================================*/
            // Step 6: values

            [[nodiscard]] const ecs::archive_entry &source_entry(u32 use, u32 entry) const {
                return mUses[use].tree->archive->entries()[entry];
            }

            /// <summary>
            /// Rewrites every entity field of an entry through 'map'.
            /// </summary>
            void remap_entry(ecs::archive_entry &entry, const ecs::entity_remap &map) const {
                for (ecs::archive_component &component : entry.components) {
                    if (component.bytes.empty() || !mRegistry.is_registered(component.id)) {
                        continue;
                    }
                    const ecs::component_info &info = mRegistry.info(component.id);
                    if (component.layout != nullptr && component.layout != info.reflection) {
                        // A script's struct that was redefined since the bytes were written: the fields are found
                        // in today's layout only.
                        std::vector<std::byte> converted = {};
                        if (!ecs::current_bytes(info, component, converted).has_value()) {
                            continue;       // the check of the finished archive reports it
                        }
                        component.bytes = ecs::component_payload::copy_of(info, converted.data());
                        component.layout = info.reflection;
                    }
                    for (const u32 offset : info.entityFieldOffsets) {
                        if (offset + sizeof(ecs::entity) > component.bytes.size()) {
                            continue;
                        }
                        ecs::entity link = {};
                        std::memcpy(&link, component.bytes.data() + offset, sizeof(ecs::entity));
                        link = map.resolve(link);
                        std::memcpy(component.bytes.data() + offset, &link, sizeof(ecs::entity));
                    }
                    if (info.reflection == nullptr && info.serializer.remapEntities != nullptr) {
                        info.serializer.remapEntities(component.bytes.data(), map);
                    }
                }
            }

            /// <summary>
            /// Puts a copy of the component 'id' of 'source' into 'entry', in place of the one it holds.
            /// </summary>
            void copy_component(
              ecs::archive_entry &entry,
              const ecs::archive_entry &source,
              ecs::component_id id
            ) const {
                detail::remove_entry_component(mRegistry, entry, id);
                for (const ecs::archive_component &component : source.components) {
                    if (component.id != id) {
                        continue;
                    }
                    ecs::archive_component cloned = {};
                    cloned.id = id;
                    cloned.layout = component.layout;
                    if (component.layout != nullptr) {
                        cloned.bytes = component.bytes.plain_copy();
                    } else if (!component.bytes.empty()) {
                        cloned.bytes = ecs::component_payload::copy_of(mRegistry.info(id), component.bytes.data());
                    }
                    usize position = 0;
                    while (position < entry.components.size() && entry.components[position].id.value < id.value) {
                        ++position;
                    }
                    entry.components.insert(entry.components.begin() + static_cast<isize>(position), std::move(cloned));
                    entry.mask.set(id);
                }
            }

            /// <summary>
            /// The entry of a part of an inner prefab as it comes, with its entity fields naming entries of the
            /// result. Empty for an own part and for a placeholder.
            /// </summary>
            [[nodiscard]] ecs::archive_entry inner_entry(u32 part, std::span<const ecs::entity_remap> tables) const {
                const node &from = mNodes[part];
                ecs::archive_entry entry = {};
                if (from.from == recipe::INNER) {
                    entry = detail::clone_entry(mRegistry, source_entry(from.use, from.entry));
                    remap_entry(entry, tables[from.copy]);
                } else if (from.from == recipe::BODY) {
                    entry = detail::clone_entry(mRegistry, source_entry(mCopies[from.copy].use, 0));
                    remap_entry(entry, tables[from.copy]);
                }
                if (from.from == recipe::BODY || from.from == recipe::BARE) {
                    copy_component(entry, source_entry(from.use, from.entry), mIds.name);
                    copy_component(entry, source_entry(from.use, from.entry), mIds.localTransform);
                }
                return entry;
            }

            /// <summary>
            /// What only the join knows about an entry: where it hangs, its guid, and for the root of a copy its
            /// prefab, and name and transform when the file says them.
            /// </summary>
            void finish_entry(u32 part, ecs::archive_entry &entry) const {
                const node &from = mNodes[part];
                if (from.parent == TOP) {
                    detail::remove_entry_component(mRegistry, entry, mIds.parent);
                } else {
                    conjure::scene::parent link = {};
                    link.value = ecs::entity::archive_local(mNodes[from.parent].outEntry);
                    link.siblingIndex = from.sibling;
                    detail::set_entry_component(entry, mIds.parent, link);
                }
                detail::set_entry_component(entry, mIds.guid, conjure::scene::guid{from.guid});
                if (from.from == recipe::OWN) {
                    // The text of an own part has neither. If it does all the same, the file's lists count.
                    detail::remove_entry_component(mRegistry, entry, mIds.prefabInstance);
                    detail::remove_entry_component(mRegistry, entry, mIds.prefabLink);
                }
                if (from.instance != NONE) {
                    const file_instance &instance = mFile.instances[from.instance];
                    if (instance.name.empty()) {
                        detail::remove_entry_component(mRegistry, entry, mIds.name);
                    } else {
                        const conjure::scene::name given{core::string_id(instance.name)};
                        detail::set_entry_component(entry, mIds.name, given);
                    }
                    detail::set_entry_component(entry, mIds.localTransform, mTransforms[from.instance]);
                }
                if (from.root) {
                    const prefab_instance marker{assets::asset_ref<prefab_asset>(from.prefab)};
                    detail::set_entry_component(entry, mIds.prefabInstance, marker);
                }
            }

            [[nodiscard]] u32 slot_of(u32 entry) {
                const auto [found, added] = mSlotOf.emplace(entry, static_cast<u32>(mSlots.size()));
                if (added) {
                    mSlots.push_back(entry);
                }
                return found->second;
            }

            /// <summary>
            /// Notes the off keys 'said' gives a part that holds the component in 'result' while the component's
            /// type cannot be switched: nothing shows such a key, and whoever writes the text again keeps it.
            /// 'said' is the part's own components, or with 'edits' the changes of a part of an inner prefab.
            /// </summary>
            void note_switches(const prefab_path &name, value said, value result, bool edits) {
                for (const auto [key, item] : said.members()) {
                    if (!key.ends_with(ecs::OFF_TAG_SUFFIX) || (edits && !item.contains("add"))) {
                        continue;
                    }
                    const std::string_view owner = key.substr(0, key.size() - ecs::OFF_TAG_SUFFIX.size());
                    const ecs::component_info *info = readable_component(mRegistry, owner);
                    if (info != nullptr && !info->is_switchable() && result.contains(owner)) {
                        mSwitches.insert({name, std::string(key)});
                    }
                }
            }

            /// <summary>
            /// The components the text gives a part of an inner prefab, without what it may not say there: name
            /// and transform of an instance of the file stand in "instances".
            /// </summary>
            [[nodiscard]] document changed_components(u32 part) const {
                const node &from = mNodes[part];
                document change = mChanges[from.change].components;
                if (from.instance == NONE) {
                    return change;
                }
                for (const ecs::component_id id : {mIds.name, mIds.localTransform}) {
                    const std::string key = mRegistry.info(id).name.to_string();
                    if (change.erase(key)) {
                        CONJURE_LOG_WARN(
                          LOG_SCENE,
                          "'{}': the entry for '{}' of the instance {} is ignored: its 'instances' say it",
                          mFile.name,
                          key,
                          path_text(from.name)
                        );
                    }
                }
                return change;
            }

            [[nodiscard]] core::result<join_result> write_result() {
                const u32 count = static_cast<u32>(mOrder.size());

                // An entity field of an inner prefab names an entry of that prefab's tree: one table per copy says
                // which entry of the result that is, and nothing for a part that is gone. A part that ended when
                // another one got a new kind is asked by its name once more.
                std::vector<ecs::entity_remap> tables = {};
                tables.reserve(mCopies.size());
                for (const copy_record &record : mCopies) {
                    const u32 entries = static_cast<u32>(mUses[record.use].tree->table.size());
                    std::vector<ecs::entity> targets(entries, ecs::NULL_ENTITY);
                    for (u32 entry = 0; entry < entries; ++entry) {
                        const u32 made = record.node_of(entry);
                        u32 target = mNodes[made].outEntry;
                        const auto again = mAgain.find(made);
                        if (again != mAgain.end()) {
                            const u32 now = resolve(again->second);
                            target = now == NONE ? NONE : mNodes[now].outEntry;
                        }
                        if (target != NONE) {
                            targets[entry] = ecs::entity::archive_local(target);
                        }
                    }
                    tables.emplace_back(std::move(targets));
                }

                // The parts that go through JSON: every own part, and every part of an inner prefab the text gives
                // values. The second kind is written out first, as apply_part works on text.
                std::vector<u32> viaText = {};
                ecs::entity_archive before(mRegistry);
                for (const u32 part : mOrder) {
                    node &from = mNodes[part];
                    const bool changed = from.change != NONE && !from.placeholder && from.from != recipe::OWN &&
                      mChanges[from.change].components.root().size() != 0;
                    from.text = from.from == recipe::OWN || changed;
                    if (!from.text) {
                        continue;
                    }
                    viaText.push_back(part);
                    if (changed) {
                        before.push_entry(inner_entry(part, tables));
                    }
                }
                document beforeText = document::object();
                if (before.entity_count() != 0) {
                    json::writer out = {};
                    CONJURE_TRY(ecs::write_archive_json(before, out));
                    CONJURE_TRY_ASSIGN(beforeText, document::parse(out.finish()));
                }

                const detail::number_map fromEntry = [&](u32 entry, std::string_view) -> std::optional<u32> {
                    if (entry >= count) {
                        return std::nullopt;
                    }
                    return slot_of(entry);
                };
                document entities = document::array();
                // In step with the loop: an index into a JSON array walks it from its start.
                const value changedRows = std::as_const(beforeText).root()["entities"];
                auto changedRow = changedRows.begin();
                for (const u32 part : viaText) {
                    const node &from = mNodes[part];
                    const detail::number_map fromText = [&](u32 number, std::string_view field) -> std::optional<u32> {
                        const auto row = mReferences.find(number);
                        if (row == mReferences.end()) {
                            CONJURE_LOG_WARN(
                              LOG_SCENE,
                              "'{}': '{}' of the part {} holds the number {}, which 'references' does not know: the "
                              "field is empty",
                              mFile.name,
                              field,
                              path_text(from.name),
                              number
                            );
                            return std::nullopt;
                        }
                        // A reference whose part is not there is empty in memory, and stays in the file.
                        const u32 target = resolve(row->second);
                        if (target == NONE || mNodes[target].outEntry == NONE) {
                            return std::nullopt;
                        }
                        return slot_of(mNodes[target].outEntry);
                    };
                    document components = document::object();
                    if (from.from == recipe::OWN) {
                        components =
                          detail::map_part_numbers(mFile.entities[from.entry].components.root(), mRegistry, fromText);
                        note_switches(from.name, components.root(), components.root(), false);
                    } else {
                        const value written = (*changedRow)["components"];
                        ++changedRow;
                        const document inner = detail::map_part_numbers(written, mRegistry, fromEntry);
                        const document change =
                          detail::map_change_numbers(changed_components(part).root(), mRegistry, fromText);
                        CONJURE_TRY_ASSIGN(components, apply_part(inner.root(), change.root(), mRegistry));
                        note_switches(from.name, change.root(), components.root(), true);
                    }
                    document item = document::object();
                    item.set("components", components);
                    entities.push_back(item);
                }
                // An archive checks that its entity fields name entries of its own, so it gets as many entries as
                // the text names parts.
                for (usize index = viaText.size(); index < mSlots.size(); ++index) {
                    document item = document::object();
                    item.set("components", document::object());
                    entities.push_back(item);
                }
                document all = document::object();
                all.set("entities", entities);
                core::result<ecs::entity_archive> read =
                  ecs::read_archive_json(all.root(), mRegistry, ecs::archive_source::PERSISTED);
                if (!read.has_value()) {
                    return read_error(read.get_error(), viaText);
                }
                std::vector<ecs::entity> slotTargets = {};
                slotTargets.reserve(mSlots.size());
                for (const u32 entry : mSlots) {
                    slotTargets.push_back(ecs::entity::archive_local(entry));
                }
                const ecs::entity_remap fromSlots(std::move(slotTargets));

                join_result result = {};
                ecs::entity_archive archive(mRegistry, ecs::archive_source::PERSISTED);
                result.tree.table.reserve(count);
                archive.reserve(count);
                u32 textAt = 0;
                for (const u32 part : mOrder) {
                    const node &from = mNodes[part];
                    ecs::archive_entry entry = {};
                    if (from.text) {
                        entry = detail::clone_entry(mRegistry, read.value().entries()[textAt]);
                        remap_entry(entry, fromSlots);
                        ++textAt;
                    } else {
                        entry = inner_entry(part, tables);
                    }
                    finish_entry(part, entry);
                    archive.push_entry(std::move(entry));

                    joined_entry row = {};
                    row.path = from.name;
                    row.placeholder = from.placeholder;
                    if (from.root) {
                        row.owner = from.outEntry;
                    } else if (from.name.size() > 1) {
                        const u32 owner = resolve(head(from.name, from.name.size() - 1));
                        row.owner = owner == NONE ? NONE : mNodes[owner].outEntry;
                    }
                    if (from.use != NONE) {
                        row.originPrefab = mUses[from.use].prefab;
                        row.originPath = mUses[from.use].tree->table[from.entry].path;
                    } else if (from.from == recipe::PLACEHOLDER) {
                        row.originPrefab = from.prefab;
                    }
                    result.tree.table.push_back(std::move(row));
                }
                CONJURE_TRY(archive.validate());

                for (const auto &[part, place] : mWants) {
                    if (mNodes[part].outEntry != NONE) {
                        const auto frame = mWantFrames.find(part);
                        const u32 ids = frame == mWantFrames.end() ? 0 : frame->second;
                        result.tree.waiting.push_back({mNodes[part].outEntry, place, ids});
                    }
                }
                std::sort(
                  result.tree.waiting.begin(),
                  result.tree.waiting.end(),
                  [](const waiting_part &left, const waiting_part &right) {
                      return left.entry < right.entry;
                  }
                );
                result.tree.archive = std::make_shared<const ecs::entity_archive>(std::move(archive));
                result.tree.oldIds = mFile.oldIds;
                result.unapplied.assign(mUnapplied.begin(), mUnapplied.end());
                result.switches.assign(mSwitches.begin(), mSwitches.end());
                result.wentWithRemoved.assign(mHidden.begin(), mHidden.end());
                std::sort(mMissing.begin(), mMissing.end());
                mMissing.erase(std::unique(mMissing.begin(), mMissing.end()), mMissing.end());
                result.missing = mMissing;
                result.led = mLed;
                return result;
            }

            /// <summary>
            /// The error of a component that does not read, naming the part where the reader named an index.
            /// </summary>
            [[nodiscard]] core::error read_error(const core::error &failure, std::span<const u32> viaText) const {
                const std::string_view message = failure.message();
                const usize slash = message.find('/');
                const std::optional<u32> index =
                  core::str::parse_integer<u32>(message.substr(0, slash == std::string_view::npos ? 0 : slash));
                if (!index.has_value() || *index >= viaText.size()) {
                    return failure;
                }
                return core::make_error(
                  ecs::ecs_error::SERIALIZATION_FAILED,
                  "'{}': the part {}: {}",
                  mFile.name,
                  path_text(mNodes[viaText[*index]].name),
                  message.substr(slash + 1)
                );
            }
    };
}

core::result<prefab_file> detail::lead_file(
  const prefab_file &text,
  const prefab_file &names,
  const prefab_lookup &inner,
  const ecs::component_registry &registry
) {
    joiner work(names, inner, registry, {});
    return work.led(text);
}

core::result<std::vector<old_name>> detail::lead_rows(
  std::span<const old_name> rows,
  const prefab_file &names,
  const prefab_lookup &inner,
  const ecs::component_registry &registry
) {
    joiner work(names, inner, registry, {});
    return work.led_rows(rows);
}

core::result<join_result> detail::join_names(
  const prefab_file &names,
  const prefab_lookup &inner,
  const ecs::component_registry &registry
) {
    joiner work(names, inner, registry, nullptr, true);
    return work.run();
}

core::result<void> detail::check_copy_depth(
  const prefab_file &file,
  const prefab_lookup &inner,
  const ecs::component_registry &registry,
  std::span<const core::uuid> hidden
) {
    std::unordered_set<u32> known = {};
    const std::set<core::uuid> excluded(hidden.begin(), hidden.end());
    for (u32 index = 0; index < file.instances.size(); ++index) {
        if (excluded.contains(file.instances[index].guid)) {
            known.insert(index);
        }
    }
    joiner work(file, inner, registry, &known);
    const core::result<join_result> joined = work.run();
    if (!joined.has_value() && joined.get_error().is(scene_error::HIERARCHY_TOO_DEEP)) {
        return joined.get_error();
    }
    return core::result<void>::success();
}

core::status conjure::scene::check_scene_addition(
  const prefab_file &file,
  const prefab_lookup &inner,
  const ecs::component_registry &registry,
  usize existing
) {
    joiner work(file, inner, registry, nullptr);
    return work.shape(static_cast<u64>(existing) + MAX_PREFAB_PARTS);
}

core::result<join_result> conjure::scene::join(
  const prefab_file &file,
  const prefab_lookup &inner,
  const ecs::component_registry &registry
) {
    // Retry independent branches together. A placeholder can shorten what hangs below its missing parts.
    std::unordered_set<u32> tooDeep = {};
    for (;;) {
        joiner work(file, inner, registry, file.kind == prefab_file_kind::SCENE ? &tooDeep : nullptr);
        core::result<join_result> result = work.run();
        if (result.has_value() || work.deepInstances.empty()) {
            return result;
        }
        for (const u32 instance : work.deepInstances) {
            CONJURE_LOG_ERROR(
              LOG_SCENE,
              "'{}': the copy {} of the prefab {} would lie deeper than {} levels: it is shown as a missing prefab, "
              "and what the scene says about it is kept",
              file.name,
              file.instances[instance].guid,
              file.instances[instance].prefab,
              MAX_HIERARCHY_DEPTH
            );
            tooDeep.insert(instance);
        }
    }
}
