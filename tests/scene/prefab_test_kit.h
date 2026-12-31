#pragma once

// What the tests of connected prefabs share (docs/design/13_scene.md): files built in memory under short ids, a
// shelf the join looks prefabs up on, with the registry all of them are joined with, and readers for the parts
// of a joined tree.
//
// The ids that come back in most cases: a wheel (root 1) with a rim (2) and a nut (3) below the rim, a car (root 10)
// with the wheel as its instance 11, a garage or level with the car as its instance 20 and own parts from 30 on.

#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include "scene/prefab_capture.h"
#include "scene/prefab_join.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <format>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>


namespace prefab_kit {

    namespace json = conjure::core::json;
    using json::document;
    using conjure::scene::NO_ENTRY;
    using conjure::scene::prefab_path;
    using scene_test::test_entity_holder;
    using scene_test::test_speed;
    namespace assets = conjure::assets;
    namespace core = conjure::core;
    namespace ecs = conjure::ecs;
    namespace scene = conjure::scene;
    using conjure::f32;
    using conjure::isize;
    using conjure::u32;
    using conjure::u64;
    using conjure::usize;

    /// <summary>
    /// A list of entries with fields, kept as the JSON text of the list: a made-up stand-in for the script component,
    /// with other member names. Trivially copyable, so the archive can copy it as bytes.
    /// </summary>
    struct join_actions {
        std::array<char, 512> items = {};
    };

    /// <summary>
    /// Which real part an entry is. A test gives every part it makes a number of its own, the copies of a prefab
    /// show the number of the prefab's part, and the engine never reads it. So a test can tell whether a name
    /// still names the part it named before.
    /// </summary>
    struct truth {
        u64 value = 0;

        [[nodiscard]] bool operator==(const truth &) const = default;
    };
}

CONJURE_REFLECT_STRUCT(prefab_kit::truth, "test.truth", CONJURE_FIELD(value));

CONJURE_COMPONENT(prefab_kit::join_actions, "test.join_actions");
CONJURE_COMPONENT(prefab_kit::truth, "test.truth");

namespace prefab_kit {

    [[nodiscard]] inline document text(std::string_view source) {
        auto parsed = document::parse(source);
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed).value();
    }

    [[nodiscard]] inline std::string_view items_of(const join_actions &actions) {
        const std::string_view all(actions.items.data(), actions.items.size());
        const usize end = all.find('\0');
        return end == 0 ? std::string_view("[]") : all.substr(0, end);
    }

    inline void set_items(join_actions &actions, std::string_view list) {
        REQUIRE(list.size() < actions.items.size());
        actions.items = {};
        std::memcpy(actions.items.data(), list.data(), list.size());
    }

    inline core::result<void> write_actions(const void *component, json::writer &out) {
        out.begin_object();
        out.key("items");
        out.write_raw_json(items_of(*static_cast<const join_actions *>(component)));
        out.end_object();
        return core::result<void>::success();
    }

    inline core::result<void> read_actions(void *component, const json::value &in) {
        const std::string list = in["items"].is_array() ? json::to_string(in["items"]) : std::string("[]");
        if (list.size() >= sizeof(join_actions)) {
            return core::make_error(ecs::ecs_error::SERIALIZATION_FAILED, "the list is too long for the test");
        }
        set_items(*static_cast<join_actions *>(component), list);
        return core::result<void>::success();
    }

    // Kind 7 is the one class the test knows: a speed with the default 3, and the entity field "target".
    inline bool fill_action(const json::value &entry, document &out) {
        if (entry["kind"].as_u64() != 7) {
            return false;
        }
        out = document::from_value(entry);
        auto data = document::from_value(entry["data"]);
        if (!data.root().contains("speed")) {
            data.set("speed", 3);
        }
        out.set("data", data);
        out.set("links", json::array({"target"}));
        return true;
    }

    inline void remap_actions(void *component, const ecs::entity_remap &map) {
        join_actions &actions = *static_cast<join_actions *>(component);
        const document list = text(items_of(actions));
        document mapped = document::array();
        for (const json::value entry : list.root()) {
            document item = document::from_value(entry);
            document data = document::from_value(entry["data"]);
            for (const json::value name : entry["links"]) {
                const json::value field = entry["data"][name.as_string()];
                if (field.is_integer()) {
                    data.set(name.as_string(), map.resolve(ecs::entity::from_u64(field.as_u64())).to_u64());
                }
            }
            // An entry of a class nobody knows that lists no fields: a number that has the form of an archive's
            // entity is one, as a script's own reader takes it.
            if (!entry["links"].is_valid() && entry["kind"].as_u64() != 7 && entry["data"].is_object()) {
                for (const auto [name, field] : entry["data"].members()) {
                    if (field.is_integer() && ecs::entity::from_u64(field.as_u64()).is_archive_local()) {
                        data.set(name, map.resolve(ecs::entity::from_u64(field.as_u64())).to_u64());
                    }
                }
            }
            item.set("data", data);
            mapped.push_back(item);
        }
        set_items(actions, mapped.to_string());
    }

    [[nodiscard]] inline core::uuid id(u64 number) {
        return core::uuid(0x1D00000000000000ull, number);
    }

    [[nodiscard]] inline assets::asset_id asset(u64 number) {
        return core::uuid(0xA55E700000000000ull, number);
    }

    [[nodiscard]] inline prefab_path at(std::initializer_list<u64> ids) {
        prefab_path path = {};
        for (const u64 number : ids) {
            path.ids.push_back(id(number));
        }
        return path;
    }

    [[nodiscard]] inline scene::part_place under(
      std::initializer_list<u64> parent,
      u32 order = 0,
      std::initializer_list<u64> after = {}
    ) {
        return {at(parent), at(after), order};
    }

    [[nodiscard]] inline scene::file_entity own(
      u64 number,
      std::string_view components = "{}",
      scene::part_place place = {}
    ) {
        scene::file_entity entity = {};
        entity.guid = id(number);
        entity.place = std::move(place);
        entity.components = text(components);
        return entity;
    }

    [[nodiscard]] inline scene::file_instance copy_of(
      u64 number,
      u64 prefab,
      scene::part_place place = {},
      std::string_view name = {}
    ) {
        scene::file_instance instance = {};
        instance.guid = id(number);
        instance.prefab = asset(prefab);
        instance.name = std::string(name);
        instance.place = std::move(place);
        return instance;
    }

    [[nodiscard]] inline scene::file_change values(std::initializer_list<u64> part, std::string_view components) {
        scene::file_change change = {};
        change.part = at(part);
        change.components = text(components);
        return change;
    }

    [[nodiscard]] inline scene::file_change removed(std::initializer_list<u64> part) {
        scene::file_change change = {};
        change.part = at(part);
        change.removed = true;
        return change;
    }

    [[nodiscard]] inline scene::file_change moved(std::initializer_list<u64> part, scene::part_place place) {
        scene::file_change change = {};
        change.part = at(part);
        change.place = std::move(place);
        return change;
    }

    [[nodiscard]] inline scene::file_change kind(std::initializer_list<u64> part, const assets::asset_id &prefab) {
        scene::file_change change = {};
        change.part = at(part);
        change.prefab = prefab;
        return change;
    }

    [[nodiscard]] inline scene::prefab_file new_prefab(std::string_view name) {
        scene::prefab_file file = {};
        file.kind = scene::prefab_file_kind::PREFAB;
        file.name = std::string(name);
        return file;
    }

    [[nodiscard]] inline scene::prefab_file new_level(std::string_view name = "level") {
        scene::prefab_file file = {};
        file.kind = scene::prefab_file_kind::SCENE;
        file.name = std::string(name);
        return file;
    }

    inline constexpr u32 FIRST = scene::FIRST_REFERENCE_NUMBER;

    [[nodiscard]] inline std::string speed(f32 value) {
        return std::format(R"({{"test.speed":{{"value":{:.1f}}}}})", value);
    }

    [[nodiscard]] inline std::string set_speed(f32 value) {
        return std::format(R"({{"test.speed":{{"set":{{"value":{:.1f}}}}}}})", value);
    }

    [[nodiscard]] inline std::string link(u32 number) {
        return std::format(R"({{"test.entity_holder":{{"other":{},"weight":1}}}})", number);
    }

    [[nodiscard]] inline std::string named(std::string_view name) {
        return std::format(R"({{"conjure.scene.name":{{"value":"{}"}}}})", name);
    }

    [[nodiscard]] inline u64 packed(u32 number) {
        return ecs::entity::archive_local(number).to_u64();
    }

    /// <summary>
    /// The prefabs a join can look up, and the registry all of them are joined with.
    /// </summary>
    struct shelf {
        ecs::component_registry registry = {};
        scene::scene_component_ids ids = {};
        ecs::component_id speedId = {};
        ecs::component_id holderId = {};
        ecs::component_id actionsId = {};
        std::map<assets::asset_id, std::shared_ptr<const scene::joined_tree>> trees = {};

        shelf() {
            scene_test::register_scene_test_components(registry);
            static constexpr ecs::keyed_list_hook ACTIONS = {"items", "kind", "data", "on", "links", &fill_action};
            auto actions = ecs::describe_component<join_actions>();
            actions.serializer.writeJson = &write_actions;
            actions.serializer.readJson = &read_actions;
            actions.serializer.remapEntities = &remap_actions;
            actions.serializer.keyedList = &ACTIONS;
            CONJURE_REQUIRE_OK(registry.register_described(actions));
            CONJURE_REQUIRE_OK(registry.register_component<truth>());
            ids = scene::scene_component_ids::resolve(registry);
            speedId = registry.id_of<test_speed>();
            holderId = registry.id_of<test_entity_holder>();
            actionsId = registry.id_of<join_actions>();
        }

        [[nodiscard]] static std::shared_ptr<const scene::joined_tree> find(
          void *user,
          const assets::asset_id &wanted
        ) {
            const shelf &self = *static_cast<const shelf *>(user);
            const auto found = self.trees.find(wanted);
            return found == self.trees.end() ? nullptr : found->second;
        }

        [[nodiscard]] core::result<scene::join_result> try_join(const scene::prefab_file &file) {
            return scene::join(file, scene::prefab_lookup{&shelf::find, this}, registry);
        }

        [[nodiscard]] scene::join_result join(const scene::prefab_file &file) {
            core::result<scene::join_result> joined = try_join(file);
            CONJURE_REQUIRE_OK(joined);
            return std::move(joined).value();
        }

        void publish(u64 number, const scene::prefab_file &file) {
            trees[asset(number)] = std::make_shared<const scene::joined_tree>(join(file).tree);
        }

        template <typename ComponentType>
        [[nodiscard]] std::optional<ComponentType> held(
          const scene::joined_tree &tree,
          u32 entry,
          ecs::component_id component
        ) const {
            const std::span<const std::byte> bytes = tree.archive->component_bytes(entry, component);
            if (bytes.size() != sizeof(ComponentType)) {
                return std::nullopt;
            }
            ComponentType value = {};
            std::memcpy(&value, bytes.data(), sizeof(ComponentType));
            return value;
        }

        /// <summary>
        /// The entry a part hangs on, or NO_ENTRY for a root.
        /// </summary>
        [[nodiscard]] u32 parent_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<scene::parent> above = held<scene::parent>(tree, entry, ids.parent);
            return above.has_value() ? above->value.index : NO_ENTRY;
        }

        /// <summary>
        /// The last ids of the children of an entry (of the roots for NO_ENTRY), in their order. Also checks that
        /// each child says the place among its siblings that it has.
        /// </summary>
        [[nodiscard]] std::vector<u64> children_of(const scene::joined_tree &tree, u32 above) const {
            std::vector<u64> children = {};
            for (u32 entry = 0; entry < tree.table.size(); ++entry) {
                if (parent_of(tree, entry) != above) {
                    continue;
                }
                const std::optional<scene::parent> hung = held<scene::parent>(tree, entry, ids.parent);
                if (hung.has_value()) {
                    CHECK(hung->siblingIndex == children.size());
                }
                children.push_back(tree.table[entry].path.ids.back().low());
            }
            return children;
        }

        [[nodiscard]] f32 speed_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<test_speed> value = held<test_speed>(tree, entry, speedId);
            REQUIRE(value.has_value());
            return value->value;
        }

        /// <summary>
        /// The entry the part's entity field names, or NO_ENTRY for an empty one.
        /// </summary>
        [[nodiscard]] u32 link_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<test_entity_holder> holder = held<test_entity_holder>(tree, entry, holderId);
            REQUIRE(holder.has_value());
            if (holder->other.is_null()) {
                return NO_ENTRY;
            }
            REQUIRE(holder->other.is_archive_local());
            return holder->other.index;
        }

        [[nodiscard]] core::uuid guid_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<scene::guid> value = held<scene::guid>(tree, entry, ids.guid);
            REQUIRE(value.has_value());
            return value->value;
        }

        [[nodiscard]] std::string name_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<scene::name> value = held<scene::name>(tree, entry, ids.name);
            return value.has_value() ? value->value.to_string() : std::string();
        }

        /// <summary>
        /// The prefab an entry is marked as an instance of, or the null id.
        /// </summary>
        [[nodiscard]] assets::asset_id marker_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<scene::prefab_instance> marker =
              held<scene::prefab_instance>(tree, entry, ids.prefabInstance);
            return marker.has_value() ? marker->prefab.id() : assets::asset_id{};
        }

        /// <summary>
        /// The list of actions of an entry, as JSON.
        /// </summary>
        [[nodiscard]] document actions_of(const scene::joined_tree &tree, u32 entry) const {
            const std::optional<join_actions> actions = held<join_actions>(tree, entry, actionsId);
            REQUIRE(actions.has_value());
            return text(items_of(*actions));
        }
    };

    /// <summary>
    /// A shown tree that a test changes the way an editor changes an open scene: the components of every entry as
    /// JSON, and the table kept up to date as the writer asks for it. A part somebody adds gets a path of one id
    /// and no owner, a part somebody moves keeps its path and waits for nothing any more, and the entries of a
    /// part that is removed are gone. The roots stand in the order of their entries.
    /// </summary>
    struct stage {
        shelf *on = nullptr;
        std::vector<document> parts = {};                  // the components of each entry
        std::vector<scene::joined_entry> table = {};
        std::vector<scene::waiting_part> waiting = {};

        stage(shelf &shelf, const scene::joined_tree &tree) : on(&shelf), table(tree.table), waiting(tree.waiting) {
            json::writer out = {};
            CONJURE_REQUIRE_OK(ecs::write_archive_json(*tree.archive, out));
            const document all = text(out.finish());
            for (const json::value entity : all.root()["entities"]) {
                parts.push_back(document::from_value(entity["components"]));
            }
            REQUIRE(parts.size() == table.size());
        }

        /// <summary>
        /// The tree as a writer gets it.
        /// </summary>
        [[nodiscard]] scene::joined_tree tree() const {
            document list = document::array();
            for (const document &part : parts) {
                document item = document::object();
                item.set("components", part);
                list.push_back(item);
            }
            document all = document::object();
            all.set("entities", list);
            auto read = ecs::read_archive_json(all.root(), on->registry, ecs::archive_source::PERSISTED);
            CONJURE_REQUIRE_OK(read);
            scene::joined_tree out = {};
            out.archive = std::make_shared<const ecs::entity_archive>(std::move(read).value());
            out.table = table;
            out.waiting = waiting;
            return out;
        }

        [[nodiscard]] u32 count() const {
            return static_cast<u32>(parts.size());
        }

        [[nodiscard]] u32 find(const prefab_path &path) const {
            for (u32 entry = 0; entry < count(); ++entry) {
                if (table[entry].path == path) {
                    return entry;
                }
            }
            return NO_ENTRY;
        }

        [[nodiscard]] u32 entry(std::initializer_list<u64> ids) const {
            const u32 found = find(at(ids));
            REQUIRE(found != NO_ENTRY);
            return found;
        }

        [[nodiscard]] u32 parent_of(u32 part) const {
            const json::value above = parts[part].root()["conjure.scene.parent"]["value"];
            return above.is_integer() ? static_cast<u32>(above.as_u64()) : NO_ENTRY;
        }

        /// <summary>
        /// The children of an entry in their order, or the roots for NO_ENTRY.
        /// </summary>
        [[nodiscard]] std::vector<u32> children_of(u32 above) const {
            std::vector<std::pair<u64, u32>> placed = {};
            for (u32 part = 0; part < count(); ++part) {
                if (parent_of(part) == above) {
                    placed.emplace_back(parts[part].root()["conjure.scene.parent"]["siblingIndex"].as_u64(), part);
                }
            }
            std::stable_sort(placed.begin(), placed.end(), [](const auto &left, const auto &right) {
                return left.first < right.first;
            });
            std::vector<u32> children = {};
            for (const auto &[place, part] : placed) {
                children.push_back(part);
            }
            return children;
        }

        [[nodiscard]] bool is_below(u32 part, u32 above) const {
            for (u32 at_ = part; at_ != NO_ENTRY; at_ = parent_of(at_)) {
                if (at_ == above) {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// Gives a part a component, or another value for it.
        /// </summary>
        void set(u32 part, std::string_view component, std::string_view value) {
            parts[part].set(component, text(value));
        }

        void drop(u32 part, std::string_view component) {
            parts[part].erase(component);
        }

        /// <summary>
        /// Hangs a part on 'above' as its child number 'index', or at the end when there are fewer. A root can be
        /// hung, nothing becomes a root.
        /// </summary>
        void hang(u32 part, u32 above, usize index) {
            REQUIRE(above != NO_ENTRY);
            REQUIRE(!is_below(above, part));
            const u32 before = parent_of(part);
            std::vector<u32> siblings = children_of(above);
            std::erase(siblings, part);
            siblings.insert(siblings.begin() + static_cast<isize>(std::min(index, siblings.size())), part);
            document hung = document::object();
            hung.set("value", above);
            hung.set("siblingIndex", u32{0});
            parts[part].set("conjure.scene.parent", hung);
            number(siblings);
            if (before != NO_ENTRY && before != above) {
                number(children_of(before));
            }
            std::erase_if(waiting, [&](const scene::waiting_part &waits) {
                return waits.entry == part;
            });
        }

        /// <summary>
        /// A new part of the scene's own, below 'above' or as a root.
        /// </summary>
        u32 add(u64 number_, std::string_view components, u32 above = NO_ENTRY, usize index = 0) {
            scene::prefab_file one = new_level("one");
            one.entities.push_back(own(number_, components));
            return take(on->join(one).tree, above, index);
        }

        /// <summary>
        /// A copy of a published prefab, below 'above' or as a root.
        /// </summary>
        u32 place(u64 number_, u64 prefab, u32 above = NO_ENTRY, usize index = 0) {
            scene::prefab_file one = new_level("one");
            one.instances.push_back(copy_of(number_, prefab));
            return take(on->join(one).tree, above, index);
        }

        /// <summary>
        /// Removes a part with everything below it, and with the parts of each copy that goes, wherever they
        /// hang.
        /// </summary>
        void remove(u32 part) {
            std::vector<bool> gone(count(), false);
            gone[part] = true;
            for (bool more = true; more;) {
                more = false;
                for (u32 other = 0; other < count(); ++other) {
                    if (gone[other]) {
                        continue;
                    }
                    const u32 above = parent_of(other);
                    const u32 owner = table[other].owner;
                    const bool goes = (above != NO_ENTRY && gone[above]) ||
                      (owner != NO_ENTRY && owner != other && gone[owner]);
                    if (goes) {
                        gone[other] = true;
                        more = true;
                    }
                }
            }
            const u32 before = parent_of(part);
            std::vector<std::optional<u32>> to(count());
            u32 kept = 0;
            for (u32 other = 0; other < count(); ++other) {
                if (!gone[other]) {
                    to[other] = kept++;
                }
            }
            const scene::detail::number_map map = [&](u32 number_, std::string_view) -> std::optional<u32> {
                return number_ < to.size() ? to[number_] : std::nullopt;
            };
            std::vector<document> left = {};
            std::vector<scene::joined_entry> rows = {};
            for (u32 other = 0; other < count(); ++other) {
                if (gone[other]) {
                    continue;
                }
                left.push_back(scene::detail::map_part_numbers(parts[other].root(), on->registry, map));
                scene::joined_entry row = table[other];
                if (row.owner != NO_ENTRY) {
                    row.owner = to[row.owner].value_or(NO_ENTRY);
                }
                rows.push_back(std::move(row));
            }
            std::erase_if(waiting, [&](const scene::waiting_part &waits) {
                return gone[waits.entry];
            });
            for (scene::waiting_part &waits : waiting) {
                waits.entry = *to[waits.entry];
            }
            parts = std::move(left);
            table = std::move(rows);
            if (before != NO_ENTRY && to[before].has_value()) {
                number(children_of(*to[before]));
            }
        }

        private:
            void number(const std::vector<u32> &siblings) {
                for (u32 place_ = 0; place_ < siblings.size(); ++place_) {
                    document hung = document::from_value(parts[siblings[place_]].root()["conjure.scene.parent"]);
                    hung.set("siblingIndex", place_);
                    parts[siblings[place_]].set("conjure.scene.parent", hung);
                }
            }

            /// <summary>
            /// Takes the entries of another tree in, behind its own, and hangs the first of them.
            /// </summary>
            u32 take(const scene::joined_tree &other, u32 above, usize index) {
                const u32 offset = count();
                const stage added(*on, other);
                const scene::detail::number_map map = [&](u32 number_, std::string_view) -> std::optional<u32> {
                    return number_ + offset;
                };
                for (u32 part = 0; part < added.count(); ++part) {
                    parts.push_back(scene::detail::map_part_numbers(added.parts[part].root(), on->registry, map));
                    scene::joined_entry row = added.table[part];
                    if (row.owner != NO_ENTRY) {
                        row.owner += offset;
                    }
                    table.push_back(std::move(row));
                }
                for (scene::waiting_part waits : added.waiting) {
                    waits.entry += offset;
                    waiting.push_back(std::move(waits));
                }
                if (above != NO_ENTRY) {
                    hang(offset, above, index);
                }
                return offset;
            }
    };

    /// <summary>
    /// The files behind the prefabs on a shelf, for the plans: a plan reads the text of a prefab, not only its tree.
    /// </summary>
    struct library {
        shelf on = {};
        std::map<assets::asset_id, scene::prefab_file> files = {};
        u64 nextId = 900;

        void publish(u64 number, const scene::prefab_file &file) {
            files[asset(number)] = file;
            on.publish(number, file);
        }

        /// <summary>
        /// Joins every file again, the prefabs inside a file before the file itself: what a changed, missing or
        /// new file means for the trees on the shelf.
        /// </summary>
        void rebuild() {
            on.trees.clear();
            std::set<assets::asset_id> open = {};
            for (const auto &[prefab, file] : files) {
                build(prefab, open);
            }
        }

        [[nodiscard]] static const scene::prefab_file *find(void *user, const assets::asset_id &wanted) {
            const library &self = *static_cast<const library *>(user);
            const auto found = self.files.find(wanted);
            return found == self.files.end() ? nullptr : &found->second;
        }

        [[nodiscard]] scene::detail::file_lookup lookup() {
            return {&library::find, this};
        }

        [[nodiscard]] scene::prefab_lookup trees() {
            return {&shelf::find, &on};
        }

        /// <summary>
        /// What a plan is asked with: the scene as it is shown, the text it was read from, and the part.
        /// </summary>
        [[nodiscard]] scene::detail::plan_request request(
          const scene::joined_tree &tree,
          const scene::prefab_file &old,
          u32 part
        ) {
            scene::detail::plan_request asked = {};
            asked.scene.kind = scene::prefab_file_kind::SCENE;
            asked.scene.name = old.name;
            asked.scene.tree = &tree;
            asked.scene.old = &old;
            asked.part = part;
            asked.newId = [this] {
                return id(nextId++);
            };
            return asked;
        }
        private:
            void build(const assets::asset_id &prefab, std::set<assets::asset_id> &open) {
                const auto file = files.find(prefab);
                if (file == files.end() || on.trees.contains(prefab) || !open.insert(prefab).second) {
                    return;
                }
                for (const scene::file_instance &instance : file->second.instances) {
                    build(instance.prefab, open);
                }
                for (const scene::file_change &change : file->second.changes) {
                    if (change.prefab.has_value()) {
                        build(*change.prefab, open);
                    }
                }
                on.trees[prefab] = std::make_shared<const scene::joined_tree>(on.join(file->second).tree);
            }
    };

    /// <summary>
    /// The text of a tree, with 'old' as the text it was read from (nullptr: none).
    /// </summary>
    [[nodiscard]] inline scene::prefab_file capture(
      shelf &on,
      const scene::joined_tree &tree,
      scene::prefab_file_kind kind,
      const scene::prefab_file *old,
      std::span<const prefab_path> went = {}
    ) {
        scene::detail::shown_file shown = {};
        shown.kind = kind;
        shown.name = old != nullptr ? std::string_view(old->name) : std::string_view("captured");
        shown.tree = &tree;
        shown.wentWithRemoved = went;
        shown.old = old;
        if (old != nullptr) {
            shown.rows = old->oldIds;
        }
        auto file = scene::detail::capture_file(shown, scene::prefab_lookup{&shelf::find, &on}, on.registry);
        CONJURE_REQUIRE_OK(file);
        return std::move(file).value();
    }

    [[nodiscard]] inline std::string bytes_of(const scene::prefab_file &file) {
        auto written = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(written);
        return std::move(written).value();
    }

    /// <summary>
    /// The number a look shows for an entity field that names the part 'called': made of the name alone, so that
    /// the look of a part does not depend on which other parts there are.
    /// </summary>
    [[nodiscard]] inline u32 number_of_name(const prefab_path &called) {
        u32 hash = 2166136261u;
        for (const char letter : scene::detail::path_text(called)) {
            hash = (hash ^ static_cast<unsigned char>(letter)) * 16777619u;
        }
        return hash;
    }

    /// <summary>
    /// What a tree shows, part by part, under the names 'called' gives its entries: where it hangs, its place there
    /// (left out without 'withOrder'), and its components with every entity field as the name of the part it
    /// names. Two trees of one file show the same when these are equal.
    /// </summary>
    [[nodiscard]] inline std::map<prefab_path, std::string> look_of(
      shelf &on,
      const stage &shown,
      const std::vector<prefab_path> &called,
      bool withOrder
    ) {
        const scene::detail::number_map byName = [&](u32 number, std::string_view) -> std::optional<u32> {
            if (number >= shown.count()) {
                return std::nullopt;
            }
            return number_of_name(called[number]);
        };
        std::map<prefab_path, std::string> look = {};
        for (u32 entry = 0; entry < shown.count(); ++entry) {
            document parts = scene::detail::map_part_numbers(shown.parts[entry].root(), on.registry, byName);
            if (!withOrder && parts.root()["conjure.scene.parent"].is_object()) {
                document hung = document::from_value(parts.root()["conjure.scene.parent"]);
                hung.erase("siblingIndex");
                parts.set("conjure.scene.parent", hung);
            }
            look[called[entry]] = parts.to_canonical_string();
        }
        return look;
    }

    /// <summary>
    /// The same for a tree as it was joined.
    /// </summary>
    [[nodiscard]] inline std::map<prefab_path, std::string> look_of(shelf &on, const scene::joined_tree &tree) {
        const stage shown(on, tree);
        std::vector<prefab_path> names = {};
        for (const scene::joined_entry &row : shown.table) {
            names.push_back(row.path);
        }
        return look_of(on, shown, names, true);
    }

    /// <summary>
    /// What a tree shows, as look_of gives it, without the place among the siblings wherever one of them waits there
    /// for its parent: the file keeps the place such a part has at home, not the one it has while it waits.
    /// </summary>
    [[nodiscard]] inline std::map<prefab_path, std::string> look_without_waiting(
      shelf &on,
      const scene::joined_tree &tree
    ) {
        const stage shown(on, tree);
        std::vector<prefab_path> names = {};
        for (const scene::joined_entry &row : shown.table) {
            names.push_back(row.path);
        }
        std::map<prefab_path, std::string> look = look_of(on, shown, names, true);
        const std::string_view field = "\"siblingIndex\":";
        for (const scene::waiting_part &waits : shown.waiting) {
            const u32 above = shown.parent_of(waits.entry);
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                std::string &text = look[names[entry]];
                const usize from = text.find(field);
                if (shown.parent_of(entry) != above || from == std::string::npos) {
                    continue;
                }
                const usize to = text.find_first_of(",}", from);
                text.erase(from, to - from + (text[to] == ',' ? 1u : 0u));
            }
        }
        return look;
    }

    /// <summary>
    /// The entry with a path, or NO_ENTRY.
    /// </summary>
    [[nodiscard]] inline u32 find_entry(const scene::joined_tree &tree, std::initializer_list<u64> ids) {
        const prefab_path path = at(ids);
        for (u32 entry = 0; entry < tree.table.size(); ++entry) {
            if (tree.table[entry].path == path) {
                return entry;
            }
        }
        return NO_ENTRY;
    }

    [[nodiscard]] inline u32 entry_of(const scene::joined_tree &tree, std::initializer_list<u64> ids) {
        const u32 entry = find_entry(tree, ids);
        REQUIRE(entry != NO_ENTRY);
        return entry;
    }

    // In a prefab's file only the root is without a parent: every other part names one, the root's id included.

    // The wheel: a rim that turns at speed 2, and below it a nut that names the rim.
    [[nodiscard]] inline scene::prefab_file wheel() {
        scene::prefab_file file = new_prefab("wheel");
        file.entities.push_back(own(1, named("wheel")));
        file.entities.push_back(
          own(2, R"({"conjure.scene.name":{"value":"rim"},"test.speed":{"value":2.0}})", under({1}))
        );
        file.entities.push_back(own(3, link(FIRST), under({2})));
        file.references.push_back({FIRST, at({2})});
        return file;
    }

    // A wheel with three children in a row below its root: 2, 3 and 4.
    [[nodiscard]] inline scene::prefab_file spoked_wheel() {
        scene::prefab_file file = new_prefab("spoked");
        file.entities.push_back(own(1));
        file.entities.push_back(own(2, speed(2.0f), under({1}, 1024)));
        file.entities.push_back(own(3, speed(3.0f), under({1}, 2048)));
        file.entities.push_back(own(4, speed(4.0f), under({1}, 3072)));
        return file;
    }

    // The car: its root, and the wheel as the instance 11 with the name "front".
    [[nodiscard]] inline scene::prefab_file car(u64 wheelPrefab = 1) {
        scene::prefab_file file = new_prefab("car");
        file.entities.push_back(own(10, named("car")));
        file.instances.push_back(copy_of(11, wheelPrefab, under({10}), "front"));
        return file;
    }

    // A wide wheel: its root turns at speed 5, and it has a hub (41) instead of a rim.
    [[nodiscard]] inline scene::prefab_file wide_wheel() {
        scene::prefab_file file = new_prefab("wide");
        file.entities.push_back(own(40, R"({"conjure.scene.name":{"value":"wide"},"test.speed":{"value":5.0}})"));
        file.entities.push_back(own(41, speed(7.0f), under({40})));
        return file;
    }

    // The car with an own part (13) that hangs on the rim of its wheel.
    [[nodiscard]] inline scene::prefab_file car_with_cap() {
        scene::prefab_file file = car();
        file.entities.push_back(own(13, "{}", under({11, 2})));
        return file;
    }

    // A tower: 'height' parts below the root, each hung on the one before.
    [[nodiscard]] inline scene::prefab_file tower(u32 height) {
        scene::prefab_file file = new_prefab("tower");
        file.entities.push_back(own(1));
        for (u32 floor = 0; floor < height; ++floor) {
            file.entities.push_back(own(100 + floor, "{}", floor == 0 ? under({1}) : under({100 + floor - 1})));
        }
        return file;
    }

    // A wheel whose part 2 is the part 6 now.
    [[nodiscard]] inline scene::prefab_file renamed_wheel() {
        scene::prefab_file file = new_prefab("wheel");
        file.entities.push_back(own(1));
        file.entities.push_back(own(6, speed(2.0f), under({1})));
        file.oldIds.push_back({at({2}), at({6})});
        return file;
    }
}
