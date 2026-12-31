#include "prefab_test_kit.h"
#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "scene/prefab_join.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/math/transform.h"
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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <format>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

// The join of connected prefabs (docs/design/13_scene.md): every case builds its files in memory, publishes the
// inner ones on a shelf the join looks them up on, and reads the joined tree back entry by entry.
//
// The ids that come back in most cases: a wheel (root 1) with a rim (2) and a nut (3) below the rim, a car (root 10)
// with the wheel as its instance 11, a garage or level with the car as its instance 20 and own parts from 30 on.

namespace {

    namespace json = core::json;
    using json::document;
    using scene::NO_ENTRY;
    using scene::prefab_path;
    using scene_test::test_entity_holder;
    using scene_test::test_speed;
    using namespace prefab_kit;

    // The counters live in these containers and the shelf callback, never in a join or a scene.
    struct counted_slot {
        u32 part = NO_ENTRY;
        usize *steps = nullptr;

        counted_slot &operator=(u32 next) {
            ++*steps;
            part = next;
            return *this;
        }

        [[nodiscard]] bool operator==(u32 wanted) const {
            ++*steps;
            return part == wanted;
        }
    };

    [[nodiscard]] usize sibling_steps(u32 count, u32 target) {
        struct family {
            u32 parent = NO_ENTRY;
            u32 sibling = 0;
            std::vector<counted_slot> children = {};
        };
        usize steps = 0;
        std::vector<family> nodes(count + 2);
        for (u32 index = 0; index < count; ++index) {
            nodes[0].children.push_back({index + 2, &steps});
            nodes[index + 2].sibling = index;
            nodes[index + 2].parent = 0;
        }
        for (u32 index = 0; index < count; ++index) {
            scene::detail::rehang(nodes, index + 2, target);
        }
        REQUIRE(nodes[1].children.size() == (target == 1 ? count : 0u));
        for (u32 index = 0; index < count; ++index) {
            CHECK((nodes[0].children[index] == NO_ENTRY));
            CHECK(nodes[index + 2].parent == target);
            if (target == 1) {
                CHECK(nodes[1].children[index].part == index + 2);
                CHECK(nodes[index + 2].sibling == index);
            }
        }
        CHECK(steps >= count);
        return steps;
    }

    struct counted_path {
        prefab_path name = {};
        usize *steps = nullptr;

        [[nodiscard]] bool operator<(const counted_path &other) const {
            ++*steps;
            return name < other.name;
        }

        [[nodiscard]] bool starts_with(const counted_path &prefix) const {
            ++*steps;
            return name.starts_with(prefix.name);
        }
    };

    [[nodiscard]] usize kind_steps(u32 count) {
        usize steps = 0;
        std::map<counted_path, u32> parts = {};
        for (u32 car = 0; car < count; ++car) {
            parts.emplace(counted_path{at({car, 11}), &steps}, car);
            parts.emplace(counted_path{at({car, 11, 3}), &steps}, car + count);
        }
        for (u32 car = 0; car < count; ++car) {
            const counted_path wheelName = {at({car, 11}), &steps};
            const auto ended = scene::detail::parts_under(parts, wheelName);
            REQUIRE(ended == std::vector<u32>{car, car + count});
            parts.erase(counted_path{at({car, 11, 3}), &steps});
            parts.emplace(counted_path{at({car, 11, 4}), &steps}, car + 2 * count);
        }
        CHECK(steps >= count);
        return steps;
    }

    [[nodiscard]] usize stand_in_steps(u32 count) {
        usize steps = 0;
        scene::detail::stand_ins<counted_path> rows = {};
        std::map<counted_path, u32> wanted = {};
        for (u32 car = 0; car < count; ++car) {
            rows.leaving({at({car, 1}), &steps}, car);
            wanted.emplace(counted_path{at({car, 20}), &steps}, car);
            wanted.emplace(counted_path{at({car, 20, 2}), &steps}, car + count);
        }
        for (u32 car = count; car > 0; --car) {
            rows.arriving({at({car - 1, 1}), &steps}, car - 1);
        }
        REQUIRE(rows.pairs().size() == count);
        for (u32 car = 0; car < count; ++car) {
            const auto &row = rows.pairs()[car];
            REQUIRE(row.unique());
            CHECK(row.goes == car);
            CHECK(row.comes == car);
            const counted_path from = {at({row.comes, 20}), &steps};
            CHECK(scene::detail::parts_under(wanted, from) == std::vector<u32>{car, car + count});
        }
        CHECK(steps >= count);
        return steps;
    }

    [[nodiscard]] usize depth_steps(u32 count, bool longName) {
        struct requests {
            usize steps = 0;
            std::shared_ptr<const scene::joined_tree> tree = nullptr;
        };
        shelf prefabs = {};
        scene::joined_tree towerTree = prefabs.join(tower(20)).tree;
        if (longName) {
            towerTree.table.back().path.ids.resize(scene::MAX_PREFAB_PATH_LENGTH, id(10));
        }
        requests seen = {0, std::make_shared<const scene::joined_tree>(std::move(towerTree))};
        const auto find = [](void *user, const assets::asset_id &) {
            auto &calls = *static_cast<requests *>(user);
            ++calls.steps;
            return calls.tree;
        };
        scene::prefab_file file = new_level();
        for (u32 floor = 0; floor < 20; ++floor) {
            file.entities.push_back(own(200 + floor, "{}", floor == 0 ? under({}) : under({200 + floor - 1})));
        }
        for (u32 index = 0; index < count; ++index) {
            file.instances.push_back(copy_of(500 + index, 800 + index, under({219})));
        }
        testing::log_capture logs = {};
        logs.allow_errors();
        const auto joined = scene::join(file, {find, &seen}, prefabs.registry);
        CONJURE_REQUIRE_OK(joined);
        CHECK(logs.count(core::log_level::ERR) == count);
        REQUIRE(joined.value().tree.table.size() == 20 + count);
        for (u32 index = 0; index < count; ++index) {
            CHECK(joined.value().tree.table[20 + index].placeholder);
        }
        CHECK(seen.steps >= count);
        return seen.steps;
    }
}

TEST_SUITE("scene/prefab_join") {

    /*=======================================================================*/
    // The tree

    TEST_CASE("join - moving siblings touches at most two and a half times the slots at twice the size") {
        CHECK(2 * sibling_steps(512, 1) <= 5 * sibling_steps(256, 1));
    }

    TEST_CASE("join - removing siblings touches at most two and a half times the slots at twice the size") {
        CHECK(2 * sibling_steps(512, NO_ENTRY) <= 5 * sibling_steps(256, NO_ENTRY));
    }

    TEST_CASE("join - changing inner kinds visits only each affected range of names") {
        CHECK(2 * kind_steps(512) <= 5 * kind_steps(256));
    }

    TEST_CASE("join - replacing one wheel per car groups copies and searches only their parts") {
        CHECK(2 * stand_in_steps(512) <= 5 * stand_in_steps(256));
    }

    TEST_CASE("join - independent overdeep copies become placeholders together") {
        CHECK(2 * depth_steps(24, false) <= 5 * depth_steps(12, false));
    }

    TEST_CASE("join - overlong copy paths become placeholders together") {
        CHECK(2 * depth_steps(24, true) <= 5 * depth_steps(12, true));
    }

    TEST_CASE("join - a prefab's own parts hang where their places say, parents before children") {
        shelf prefabs = {};
        const scene::join_result joined = prefabs.join(wheel());
        const scene::joined_tree &tree = joined.tree;

        REQUIRE(tree.table.size() == 3);
        REQUIRE(tree.archive != nullptr);
        CHECK(tree.archive->entity_count() == 3);
        CHECK(tree.archive->source() == ecs::archive_source::PERSISTED);
        CHECK(tree.table[0].path == at({1}));
        CHECK(tree.table[1].path == at({2}));
        CHECK(tree.table[2].path == at({3}));
        CHECK(prefabs.parent_of(tree, 0) == NO_ENTRY);
        CHECK(prefabs.parent_of(tree, 1) == 0);
        CHECK(prefabs.parent_of(tree, 2) == 1);
        for (u32 entry = 0; entry < 3; ++entry) {
            CHECK(tree.table[entry].owner == NO_ENTRY);
            CHECK(tree.table[entry].originPrefab.is_null());
            CHECK_FALSE(tree.table[entry].placeholder);
            CHECK(prefabs.guid_of(tree, entry) == tree.table[entry].path.ids.back());
        }
        CHECK(prefabs.name_of(tree, 1) == "rim");
        CHECK(prefabs.speed_of(tree, 1) == 2.0f);
        // The nut's number stood for the rim's path, and names the rim's entry now.
        CHECK(prefabs.link_of(tree, 2) == 1);
        CHECK(joined.unapplied.empty());
        CHECK(joined.wentWithRemoved.empty());
        CHECK(joined.missing.empty());
        CHECK_FALSE(joined.led);
        CHECK(tree.waiting.empty());
    }

    TEST_CASE("join - a copy brings the inner prefab's parts, named below the instance") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        const scene::joined_tree tree = prefabs.join(car()).tree;

        REQUIRE(tree.table.size() == 4);
        CHECK(tree.table[0].path == at({10}));
        CHECK(tree.table[1].path == at({11}));
        CHECK(tree.table[2].path == at({11, 2}));
        CHECK(tree.table[3].path == at({11, 3}));
        CHECK(prefabs.parent_of(tree, 1) == 0);
        CHECK(prefabs.parent_of(tree, 2) == 1);
        CHECK(prefabs.parent_of(tree, 3) == 2);

        // The root of a copy is its own owner, and every part below belongs to it.
        CHECK(tree.table[0].owner == NO_ENTRY);
        CHECK(tree.table[1].owner == 1);
        CHECK(tree.table[2].owner == 1);
        CHECK(tree.table[3].owner == 1);
        CHECK(tree.table[1].originPrefab == asset(1));
        CHECK(tree.table[1].originPath == at({1}));
        CHECK(tree.table[3].originPrefab == asset(1));
        CHECK(tree.table[3].originPath == at({3}));

        // The instance carries the guid, the name and the prefab the file gives it. A deeper part of a prefab's
        // tree has the guid that its path derives.
        CHECK(prefabs.guid_of(tree, 1) == id(11));
        CHECK(prefabs.name_of(tree, 1) == "front");
        CHECK(prefabs.marker_of(tree, 1) == asset(1));
        CHECK(prefabs.marker_of(tree, 2).is_null());
        CHECK(prefabs.name_of(tree, 2) == "rim");
        CHECK(prefabs.guid_of(tree, 2) == scene::derived_member_guid(id(11), at({2})));
        CHECK(prefabs.speed_of(tree, 2) == 2.0f);
        CHECK(prefabs.link_of(tree, 3) == 2);
    }

    TEST_CASE("join - the transform of an instance is the one its file gives it") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::local_transform placed = {};
        placed.position = math::vec3(1.0f, 2.0f, 3.0f);
        json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::write_component_json(prefabs.registry.info(prefabs.ids.localTransform), &placed, out));
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.instances.back().transform = text(out.finish());

        const scene::joined_tree tree = prefabs.join(file).tree;
        const std::optional<scene::local_transform> read =
          prefabs.held<scene::local_transform>(tree, 0, prefabs.ids.localTransform);
        REQUIRE(read.has_value());
        CHECK(*read == placed);
    }

    TEST_CASE("join - every copy's entity fields name the parts of that copy") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1, under({}, 1024)));
        file.instances.push_back(copy_of(21, 1, under({}, 2048)));
        file.entities.push_back(own(30, link(FIRST + 5), under({}, 3072)));
        file.references.push_back({FIRST + 5, at({21, 2})});

        const scene::joined_tree tree = prefabs.join(file).tree;
        REQUIRE(tree.table.size() == 7);
        CHECK(prefabs.children_of(tree, NO_ENTRY) == std::vector<u64>{11, 21, 30});
        CHECK(prefabs.link_of(tree, entry_of(tree, {11, 3})) == entry_of(tree, {11, 2}));
        CHECK(prefabs.link_of(tree, entry_of(tree, {21, 3})) == entry_of(tree, {21, 2}));
        // The level's own part names the second copy's rim through the file's references.
        CHECK(prefabs.link_of(tree, entry_of(tree, {30})) == entry_of(tree, {21, 2}));
    }

    TEST_CASE("join - a number the references do not know is empty, with one WARN") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.entities.push_back(own(30, link(FIRST + 7)));
        file.entities.push_back(own(31, link(FIRST + 8)));
        // 31 names a part that is not there, which is no mistake: the reference waits in the file.
        file.references.push_back({FIRST + 8, at({11, 99})});

        testing::log_capture logs = {};
        const scene::joined_tree tree = prefabs.join(file).tree;
        CHECK(prefabs.link_of(tree, entry_of(tree, {30})) == NO_ENTRY);
        CHECK(prefabs.link_of(tree, entry_of(tree, {31})) == NO_ENTRY);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "references"));
    }

    TEST_CASE("join - a guid that two parts or instances of a file share is refused") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.entities.push_back(own(30));
        file.instances.push_back(copy_of(30, 1));
        CONJURE_CHECK_ERROR(prefabs.try_join(file), scene::scene_error::DUPLICATE_GUID);
    }

    /*=======================================================================*/
    // Values

    TEST_CASE("join - a change gives a part of one copy a value, and the other copy keeps the prefab's") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1, under({}, 1024)));
        file.instances.push_back(copy_of(21, 1, under({}, 2048)));
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));

        const scene::join_result joined = prefabs.join(file);
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {11, 2})) == 9.0f);
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {21, 2})) == 2.0f);
        CHECK(prefabs.name_of(joined.tree, entry_of(joined.tree, {11, 2})) == "rim");
        CHECK(joined.unapplied.empty());
    }

    TEST_CASE("join - an entity field a change sets goes through the file's references") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.entities.push_back(own(30, "{}", under({}, 1024)));
        file.instances.push_back(copy_of(11, 1, under({}, 2048)));
        file.changes.push_back(
          values({11, 3}, std::format(R"({{"test.entity_holder":{{"set":{{"other":{}}}}}}})", FIRST + 1))
        );
        file.references.push_back({FIRST + 1, at({30})});

        const scene::joined_tree tree = prefabs.join(file).tree;
        const u32 nut = entry_of(tree, {11, 3});
        CHECK(prefabs.link_of(tree, nut) == entry_of(tree, {30}));
        // A field the change does not name keeps the prefab's value.
        CHECK(prefabs.held<test_entity_holder>(tree, nut, prefabs.holderId)->weight == 1);
    }

    TEST_CASE("join - a change cannot rename an instance of the file: its name stands in 'instances'") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1, {}, "front"));
        file.changes.push_back(values({11}, R"({"conjure.scene.name":{"set":{"value":"renamed"}}})"));

        testing::log_capture logs = {};
        const scene::joined_tree tree = prefabs.join(file).tree;
        CHECK(prefabs.name_of(tree, 0) == "front");
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "instances"));
    }

    TEST_CASE("join - an entity field of a list entry follows its part, through bytes and through text") {
        shelf prefabs = {};
        scene::prefab_file lamp = new_prefab("lamp");
        lamp.entities.push_back(own(1));
        lamp.entities.push_back(own(2));
        lamp.entities.push_back(own(
          3,
          std::format(
            R"({{"test.join_actions":{{"items":[{{"kind":7,"data":{{"speed":4,"target":{}}},"links":["target"]}}]}}}})",
            packed(FIRST)
          ),
          under({2})
        ));
        lamp.references.push_back({FIRST, at({2})});
        prefabs.publish(1, lamp);
        CHECK(prefabs.actions_of(*prefabs.trees[asset(1)], 2).root()[0]["data"]["target"].as_u64() == packed(1));

        // Untouched, the entry is copied as bytes, and its field is moved by the type's own function.
        scene::prefab_file file = new_level();
        file.entities.push_back(own(30, "{}", under({}, 1024)));
        file.instances.push_back(copy_of(11, 1, under({}, 2048)));
        const scene::joined_tree plain = prefabs.join(file).tree;
        CHECK(prefabs.actions_of(plain, entry_of(plain, {11, 3})).root()[0]["data"]["target"].as_u64() ==
          packed(entry_of(plain, {11, 2})));

        // With a change the part goes through text: the row's field is a number of the file's references.
        file.changes.push_back(values(
          {11, 3},
          std::format(
            R"({{"test.join_actions":{{"list":[{{"kind":7,"nth":0,"set":{{"target":{}}},"links":["target"]}}]}}}})",
            packed(FIRST + 2)
          )
        ));
        file.references.push_back({FIRST + 2, at({30})});
        const scene::joined_tree changed = prefabs.join(file).tree;
        const document actions = prefabs.actions_of(changed, entry_of(changed, {11, 3}));
        CHECK(actions.root()[0]["data"]["target"].as_u64() == packed(entry_of(changed, {30})));
        CHECK(actions.root()[0]["data"]["speed"].as_u64() == 4);
    }

    TEST_CASE("join - a list entry of a class nobody knows that lists no entity fields still follows its part") {
        // A file that was written while the class was loaded doesn't list the entry's entity fields: the class said
        // which they are. Read without the class, a field that holds an archive's entity is one.
        shelf prefabs = {};
        scene::prefab_file lamp = new_prefab("lamp");
        lamp.entities.push_back(own(1));
        lamp.entities.push_back(own(2));
        lamp.entities.push_back(own(
          3,
          std::format(
            R"({{"test.join_actions":{{"items":[{{"kind":9,"data":{{"x":4,"target":{}}}}}]}}}})",
            packed(FIRST)
          ),
          under({2})
        ));
        lamp.references.push_back({FIRST, at({2})});
        prefabs.publish(1, lamp);
        const document actions = prefabs.actions_of(*prefabs.trees[asset(1)], 2);
        CHECK(actions.root()[0]["data"]["target"].as_u64() == packed(1));
        // A number that is no entity of an archive stays the number it is.
        CHECK(actions.root()[0]["data"]["x"].as_u64() == 4);
    }

    TEST_CASE("join - a list entry of a class nobody knows keeps what it says, switched off included") {
        shelf prefabs = {};
        scene::prefab_file lamp = new_prefab("lamp");
        lamp.entities.push_back(own(1));
        lamp.entities.push_back(own(
          2,
          R"({"test.join_actions":{"items":[{"kind":9,"data":{"x":1},"on":false}]},"test.speed":{"value":2.0}})"
        ));
        prefabs.publish(1, lamp);
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        // The change is about another component, and takes the whole part through text.
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));

        const scene::joined_tree tree = prefabs.join(file).tree;
        const u32 part = entry_of(tree, {11, 2});
        CHECK(prefabs.speed_of(tree, part) == 9.0f);
        const document actions = prefabs.actions_of(tree, part);
        REQUIRE(actions.root().size() == 1);
        CHECK(actions.root()[0]["kind"].as_u64() == 9);
        CHECK(actions.root()[0]["data"]["x"].as_u64() == 1);
        REQUIRE(actions.root()[0]["on"].is_bool());
        CHECK_FALSE(actions.root()[0]["on"].as_bool(true));
    }

    /*=======================================================================*/
    // Places and order

    TEST_CASE("join - an own part hangs on a part of a copy, at the start or behind the sibling it follows") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.entities.push_back(own(30, "{}", under({11, 2})));
        file.entities.push_back(own(31, "{}", under({11, 2}, 0, {11, 3})));

        const scene::joined_tree tree = prefabs.join(file).tree;
        const u32 rim = entry_of(tree, {11, 2});
        CHECK(prefabs.children_of(tree, rim) == std::vector<u64>{30, 3, 31});
        // Parents stand before their children, and a part's children before its next sibling.
        CHECK(entry_of(tree, {30}) == rim + 1);
        CHECK(entry_of(tree, {11, 3}) == rim + 2);
        CHECK(entry_of(tree, {31}) == rim + 3);
        CHECK(tree.table[entry_of(tree, {30})].owner == NO_ENTRY);
    }

    TEST_CASE("join - siblings stand by anchor, then by order, then by id") {
        shelf prefabs = {};
        prefabs.publish(1, spoked_wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.entities.push_back(own(30, "{}", under({11}, 2048, {11, 3})));
        file.entities.push_back(own(31, "{}", under({11}, 1024, {11, 3})));
        file.entities.push_back(own(32, "{}", under({11}, 5)));                 // at the start
        file.entities.push_back(own(33, "{}", under({11}, 1, {11, 99})));       // its anchor is not there
        file.entities.push_back(own(34, "{}", under({11}, 1024, {11, 3})));     // the order of 31: the id decides
        file.entities.push_back(own(35, "{}", under({11}, 2, {30})));           // its anchor is placed itself
        file.entities.push_back(own(36, "{}", under({11, 98})));                // its parent is not there

        scene::joined_tree tree = prefabs.join(file).tree;
        // Children nobody placed keep the prefab's order (2, 3, 4). A part without an anchor that stands there
        // goes to the end, and one that waits for its parent stands behind everything.
        CHECK(prefabs.children_of(tree, 0) == std::vector<u64>{32, 2, 3, 31, 34, 30, 4, 33, 35, 36});

        // The wheel gains a part between 3 and 4: what follows 3 stays right behind it.
        scene::prefab_file wider = spoked_wheel();
        wider.entities.push_back(own(5, "{}", under({}, 2500)));
        prefabs.publish(1, wider);
        tree = prefabs.join(file).tree;
        CHECK(prefabs.children_of(tree, 0) == std::vector<u64>{32, 2, 3, 31, 34, 30, 5, 4, 33, 35, 36});
    }

    TEST_CASE("join - a part whose parent is missing waits at the nearest place, and goes home when it is back") {
        shelf prefabs = {};
        prefabs.publish(1, spoked_wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.entities.push_back(own(30, "{}", under({11, 98})));

        scene::join_result joined = prefabs.join(file);
        u32 part = entry_of(joined.tree, {30});
        CHECK(prefabs.parent_of(joined.tree, part) == entry_of(joined.tree, {11}));
        REQUIRE(joined.tree.waiting.size() == 1);
        CHECK(joined.tree.waiting[0].entry == part);
        CHECK(joined.tree.waiting[0].place == at({11, 98}));
        CHECK(joined.tree.waiting[0].frame == 0);
        CHECK(joined.unapplied.empty());

        scene::prefab_file back = spoked_wheel();
        back.entities.push_back(own(98, "{}", under({}, 4096)));
        prefabs.publish(1, back);
        joined = prefabs.join(file);
        part = entry_of(joined.tree, {30});
        CHECK(prefabs.parent_of(joined.tree, part) == entry_of(joined.tree, {11, 98}));
        CHECK(joined.tree.waiting.empty());
    }

    TEST_CASE("join - a move inside the instance is applied, one out of it is not") {
        shelf prefabs = {};
        prefabs.publish(1, spoked_wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.changes.push_back(moved({11, 4}, under({11, 2})));

        scene::join_result joined = prefabs.join(file);
        CHECK(prefabs.parent_of(joined.tree, entry_of(joined.tree, {11, 4})) == entry_of(joined.tree, {11, 2}));
        CHECK(prefabs.children_of(joined.tree, 0) == std::vector<u64>{2, 3});
        CHECK(joined.unapplied.empty());

        // A part of the wheel cannot hang outside the wheel: it stays where it is, and the entry stays text.
        file.changes.clear();
        file.changes.push_back(moved({11, 4}, under({})));
        testing::log_capture logs = {};
        joined = prefabs.join(file);
        CHECK(prefabs.children_of(joined.tree, 0) == std::vector<u64>{2, 3, 4});
        CHECK(joined.unapplied == std::vector<prefab_path>{at({11, 4})});
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("join - removed: an own part below goes one up and waits, the rest goes with it") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.entities.push_back(own(30, "{}", under({11, 2})));
        file.entities.push_back(own(31, "{}", under({30})));
        file.changes.push_back(removed({11, 2}));

        const scene::join_result joined = prefabs.join(file);
        const scene::joined_tree &tree = joined.tree;
        REQUIRE(tree.table.size() == 3);
        CHECK(find_entry(tree, {11, 2}) == NO_ENTRY);
        CHECK(find_entry(tree, {11, 3}) == NO_ENTRY);
        // The own part hangs where the rim hung, with what hangs on it, and waits for the rim.
        CHECK(prefabs.parent_of(tree, entry_of(tree, {30})) == entry_of(tree, {11}));
        CHECK(prefabs.parent_of(tree, entry_of(tree, {31})) == entry_of(tree, {30}));
        REQUIRE(tree.waiting.size() == 1);
        CHECK(tree.waiting[0].entry == entry_of(tree, {30}));
        CHECK(tree.waiting[0].place == at({11, 2}));
        // The nut went with the rim, and no entry of the file says so by itself.
        CHECK(joined.wentWithRemoved == std::vector<prefab_path>{at({11, 3})});
        CHECK(joined.unapplied.empty());
    }

    TEST_CASE("join - parts of a removed instance go with it, wherever they hang") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        prefabs.publish(2, car());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(20, 2));
        // The nut is to hang on a part the wheel does not have, so it waits right below the wheel, and a part that
        // waits is not taken along by what it hangs on. The level's own part 31 hangs on the nut.
        file.changes.push_back(removed({20, 11}));
        file.changes.push_back(moved({20, 11, 3}, under({20, 11, 99})));
        file.entities.push_back(own(31, "{}", under({20, 11, 3})));

        const scene::join_result joined = prefabs.join(file);
        const scene::joined_tree &tree = joined.tree;
        // The nut is a part of the wheel that is gone: it has no name any more, and is gone as well.
        CHECK(find_entry(tree, {20, 11}) == NO_ENTRY);
        CHECK(find_entry(tree, {20, 11, 2}) == NO_ENTRY);
        CHECK(find_entry(tree, {20, 11, 3}) == NO_ENTRY);
        REQUIRE(tree.table.size() == 2);
        CHECK(prefabs.parent_of(tree, entry_of(tree, {31})) == entry_of(tree, {20}));
        CHECK(joined.wentWithRemoved == std::vector<prefab_path>{at({20, 11, 2}), at({20, 11, 3})});
        CHECK(joined.unapplied == std::vector<prefab_path>{at({20, 11, 3})});
    }

    /*=======================================================================*/
    // A part that is an instance of another prefab from here on

    TEST_CASE("join - a 'prefab' entry puts another prefab in a part's place") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        prefabs.publish(4, wide_wheel());
        prefabs.publish(2, car_with_cap());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(20, 2));
        file.changes.push_back(kind({20, 11}, asset(4)));

        const scene::join_result joined = prefabs.join(file);
        const scene::joined_tree &tree = joined.tree;
        const u32 front = entry_of(tree, {20, 11});
        // The part keeps its name, its place and where it comes from; all else is the wide wheel's.
        CHECK(prefabs.marker_of(tree, front) == asset(4));
        CHECK(prefabs.name_of(tree, front) == "front");
        CHECK(prefabs.speed_of(tree, front) == 5.0f);
        CHECK(prefabs.parent_of(tree, front) == entry_of(tree, {20}));
        CHECK(tree.table[front].owner == front);
        CHECK(tree.table[front].originPrefab == asset(2));
        CHECK(tree.table[front].originPath == at({11}));
        CHECK(prefabs.guid_of(tree, front) == scene::derived_member_guid(id(20), at({11})));

        // The old wheel's parts ended, the new one's stand in front, and what the car hung there stays.
        CHECK(find_entry(tree, {20, 11, 2}) == NO_ENTRY);
        CHECK(find_entry(tree, {20, 11, 3}) == NO_ENTRY);
        CHECK(prefabs.children_of(tree, front) == std::vector<u64>{41, 13});
        const u32 hub = entry_of(tree, {20, 11, 41});
        CHECK(prefabs.speed_of(tree, hub) == 7.0f);
        CHECK(tree.table[hub].owner == front);
        CHECK(tree.table[hub].originPrefab == asset(4));
        CHECK(tree.table[hub].originPath == at({41}));
        CHECK(joined.missing.empty());
    }

    TEST_CASE("join - a 'prefab' entry for no prefab leaves a plain part, one for a missing prefab a placeholder") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        prefabs.publish(2, car_with_cap());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(20, 2));

        SUBCASE("no prefab") {
            file.changes.push_back(kind({20, 11}, assets::asset_id{}));
            const scene::join_result joined = prefabs.join(file);
            const u32 front = entry_of(joined.tree, {20, 11});
            CHECK(prefabs.marker_of(joined.tree, front).is_null());
            CHECK(prefabs.name_of(joined.tree, front) == "front");
            CHECK_FALSE(joined.tree.table[front].placeholder);
            CHECK(joined.tree.table[front].owner == entry_of(joined.tree, {20}));
            CHECK(prefabs.children_of(joined.tree, front) == std::vector<u64>{13});
            CHECK(joined.missing.empty());
        }

        SUBCASE("a missing prefab") {
            file.changes.push_back(kind({20, 11}, asset(99)));
            const scene::join_result joined = prefabs.join(file);
            const u32 front = entry_of(joined.tree, {20, 11});
            CHECK(prefabs.marker_of(joined.tree, front) == asset(99));
            CHECK(prefabs.name_of(joined.tree, front) == "front");
            CHECK(joined.tree.table[front].placeholder);
            CHECK(prefabs.children_of(joined.tree, front) == std::vector<u64>{13});
            CHECK(joined.missing == std::vector<assets::asset_id>{asset(99)});
        }
    }

    TEST_CASE("join - a part that waited inside a prefab goes home when another prefab brings its place") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        prefabs.publish(4, wide_wheel());
        // The car's own part 13 is to hang on a hub, which the car's wheel does not have: it waits on the wheel.
        scene::prefab_file waitingCar = car();
        waitingCar.entities.push_back(own(13, "{}", under({11, 41})));
        prefabs.publish(2, waitingCar);
        const scene::joined_tree &carTree = *prefabs.trees[asset(2)];
        CHECK(prefabs.parent_of(carTree, entry_of(carTree, {13})) == entry_of(carTree, {11}));
        REQUIRE(carTree.waiting.size() == 1);
        CHECK(carTree.waiting[0].frame == 0);

        // In a level the part still waits, and the place says that the car's file gave it: its first id names the car.
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(20, 2));
        const scene::joined_tree before = prefabs.join(file).tree;
        REQUIRE(before.waiting.size() == 1);
        CHECK(before.waiting[0].entry == entry_of(before, {20, 13}));
        CHECK(before.waiting[0].place == at({20, 11, 41}));
        CHECK(before.waiting[0].frame == 1);

        file.changes.push_back(kind({20, 11}, asset(4)));
        const scene::joined_tree tree = prefabs.join(file).tree;
        CHECK(prefabs.parent_of(tree, entry_of(tree, {20, 13})) == entry_of(tree, {20, 11, 41}));
        CHECK(tree.waiting.empty());
    }

    TEST_CASE("join - an instance of a missing prefab is a placeholder, and what the file says below it is kept") {
        shelf prefabs = {};
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 77, {}, "ghost"));
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));

        const scene::join_result joined = prefabs.join(file);
        REQUIRE(joined.tree.table.size() == 1);
        CHECK(joined.tree.table[0].placeholder);
        CHECK(joined.tree.table[0].owner == 0);
        CHECK(joined.tree.table[0].originPrefab == asset(77));
        CHECK(prefabs.marker_of(joined.tree, 0) == asset(77));
        CHECK(prefabs.name_of(joined.tree, 0) == "ghost");
        CHECK(prefabs.guid_of(joined.tree, 0) == id(11));
        CHECK(joined.missing == std::vector<assets::asset_id>{asset(77)});
        CHECK(joined.unapplied == std::vector<prefab_path>{at({11, 2})});
    }

    /*=======================================================================*/
    // Limits

    TEST_CASE("join - a prefab whose parts would lie too deep is refused") {
        shelf prefabs = {};
        prefabs.publish(5, tower(20));
        scene::prefab_file tall = tower(20);
        tall.instances.push_back(copy_of(11, 5, under({119})));
        CONJURE_CHECK_ERROR(prefabs.try_join(tall), scene::scene_error::HIERARCHY_TOO_DEEP);
    }

    TEST_CASE("join - in a scene a copy that would lie too deep becomes a placeholder, and the rest is joined") {
        shelf prefabs = {};
        prefabs.publish(5, tower(20));
        scene::prefab_file file = new_level();
        for (u32 floor = 0; floor < 20; ++floor) {
            file.entities.push_back(own(200 + floor, "{}", floor == 0 ? under({}) : under({200 + floor - 1})));
        }
        file.instances.push_back(copy_of(11, 5, under({219})));
        file.changes.push_back(values({11, 100}, set_speed(1.0f)));

        testing::log_capture logs = {};
        logs.allow_errors();
        const scene::join_result joined = prefabs.join(file);
        CHECK(logs.count(core::log_level::ERR) == 1);
        REQUIRE(joined.tree.table.size() == 21);
        const u32 copy = entry_of(joined.tree, {11});
        CHECK(joined.tree.table[copy].placeholder);
        CHECK(prefabs.marker_of(joined.tree, copy) == asset(5));
        CHECK(prefabs.parent_of(joined.tree, copy) == entry_of(joined.tree, {219}));
        // The prefab is there, only its copy is not shown: what the scene says about it stays text.
        CHECK(joined.missing.empty());
        CHECK(joined.unapplied == std::vector<prefab_path>{at({11, 100})});
    }

    TEST_CASE("join - hiding a deep parent can give a later copy enough room") {
        shelf prefabs = {};
        prefabs.publish(5, tower(20));
        prefabs.publish(6, tower(5));
        scene::prefab_file file = new_level();
        for (u32 floor = 0; floor < 20; ++floor) {
            file.entities.push_back(own(200 + floor, "{}", floor == 0 ? under({}) : under({200 + floor - 1})));
        }
        file.instances.push_back(copy_of(11, 5, under({219})));
        file.instances.push_back(copy_of(12, 6, under({11, 108}, 0, {11, 109})));
        testing::log_capture logs = {};
        logs.allow_errors();
        const scene::join_result joined = prefabs.join(file);
        CHECK(logs.count(core::log_level::ERR) == 1);
        REQUIRE(joined.tree.table.size() == 27);
        CHECK(joined.tree.table[entry_of(joined.tree, {11})].placeholder);
        CHECK_FALSE(joined.tree.table[entry_of(joined.tree, {12})].placeholder);
        CHECK(prefabs.parent_of(joined.tree, entry_of(joined.tree, {12})) == entry_of(joined.tree, {11}));
    }

    TEST_CASE("join - a scene whose own parts lie too deep is refused") {
        shelf prefabs = {};
        scene::prefab_file file = new_level();
        for (u32 floor = 0; floor < scene::MAX_HIERARCHY_DEPTH + 1; ++floor) {
            file.entities.push_back(own(200 + floor, "{}", floor == 0 ? under({}) : under({200 + floor - 1})));
        }
        CONJURE_CHECK_ERROR(prefabs.try_join(file), scene::scene_error::HIERARCHY_TOO_DEEP);
    }

    TEST_CASE("join - the prefab limit includes own parts and roots of missing copies before expansion") {
        shelf prefabs = {};
        scene::prefab_file file = new_prefab("crowd");
        file.entities.push_back(own(1));
        SUBCASE("all own parts") {
            file.entities.reserve(scene::MAX_PREFAB_PARTS + 1);
            for (u32 part = 0; part < scene::MAX_PREFAB_PARTS; ++part) {
                auto &next = file.entities.emplace_back();
                next.guid = id(part + 2);
                next.place = under({1});
            }
        }
        SUBCASE("one root and only missing copies") {
            file.instances.reserve(scene::MAX_PREFAB_PARTS);
            for (u32 part = 0; part < scene::MAX_PREFAB_PARTS; ++part) {
                file.instances.push_back(copy_of(part + 2, 6, under({1})));
            }
        }
        CONJURE_CHECK_ERROR(prefabs.try_join(file), scene::scene_error::PREFAB_TOO_LARGE);
    }

    TEST_CASE("join - a prefab with more parts than MAX_PREFAB_PARTS is refused before anything is copied") {
        shelf prefabs = {};
        scene::joined_tree huge = {};
        ecs::entity_archive archive(prefabs.registry);
        for (u32 part = 0; part < scene::MAX_PREFAB_PARTS; ++part) {
            archive.push_entry({});
        }
        huge.table.resize(scene::MAX_PREFAB_PARTS);
        huge.archive = std::make_shared<const ecs::entity_archive>(std::move(archive));
        prefabs.trees[asset(6)] = std::make_shared<const scene::joined_tree>(std::move(huge));

        scene::prefab_file file = new_prefab("crowd");
        file.entities.push_back(own(10));
        file.instances.push_back(copy_of(11, 6));
        CONJURE_CHECK_ERROR(prefabs.try_join(file), scene::scene_error::PREFAB_TOO_LARGE);
    }

    /*=======================================================================*/
    // Guids

    TEST_CASE("join - in a scene a deeper part has the guid its path derives, unless 'guids' lists another") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));

        scene::joined_tree tree = prefabs.join(file).tree;
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11})) == id(11));
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 2})) == scene::derived_member_guid(id(11), at({2})));
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 3})) == scene::derived_member_guid(id(11), at({3})));

        file.guids.push_back({at({11, 2}), id(900)});
        tree = prefabs.join(file).tree;
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 2})) == id(900));
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 3})) == scene::derived_member_guid(id(11), at({3})));
    }

    TEST_CASE("join - a derived guid that an own part has takes the next one of its chain") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        const core::uuid derived = scene::derived_member_guid(id(11), at({2}));
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        scene::file_entity taken = {};
        taken.guid = derived;
        file.entities.push_back(std::move(taken));

        const scene::joined_tree tree = prefabs.join(file).tree;
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 2})) == scene::instance_member_guid(derived, id(2), 0));
    }

    TEST_CASE("join - the guid follows the first name of a part that got a new path") {
        shelf prefabs = {};
        // The rim was the part 5 once, and the wheel's file says so.
        scene::prefab_file renamed = wheel();
        renamed.oldIds.push_back({at({5}), at({2})});
        prefabs.publish(1, renamed);
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));

        const scene::joined_tree tree = prefabs.join(file).tree;
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 2})) == scene::derived_member_guid(id(11), at({5})));
        CHECK(prefabs.guid_of(tree, entry_of(tree, {11, 3})) == scene::derived_member_guid(id(11), at({3})));
    }

    /*=======================================================================*/
    // Names that a prefab gave up

    TEST_CASE("join - a name the prefab gave up is led to the part's new name") {
        shelf prefabs = {};
        prefabs.publish(1, renamed_wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.entities.push_back(own(30, link(FIRST)));
        file.entities.push_back(own(31, "{}", under({11, 2})));
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));
        file.references.push_back({FIRST, at({11, 2})});

        const scene::join_result joined = prefabs.join(file);
        const u32 part = entry_of(joined.tree, {11, 6});
        // The change, the reference and the place all name the part by its old name.
        CHECK(prefabs.speed_of(joined.tree, part) == 9.0f);
        CHECK(prefabs.link_of(joined.tree, entry_of(joined.tree, {30})) == part);
        CHECK(prefabs.parent_of(joined.tree, entry_of(joined.tree, {31})) == part);
        CHECK(joined.led);
        CHECK(joined.unapplied.empty());
        CHECK(joined.tree.waiting.empty());
    }

    TEST_CASE("join - a row does not lead a name that names a part in the copy at hand") {
        shelf prefabs = {};
        scene::prefab_file both = renamed_wheel();
        both.entities.push_back(own(2, speed(1.0f)));
        prefabs.publish(1, both);
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));

        const scene::join_result joined = prefabs.join(file);
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {11, 2})) == 9.0f);
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {11, 6})) == 2.0f);
        CHECK_FALSE(joined.led);
    }

    TEST_CASE("join - a name is led from row to row of one file") {
        shelf prefabs = {};
        // The cushion (2) went into a seat (7) and came out again as the part 8: two rows, none rewritten.
        scene::prefab_file seat = new_prefab("car");
        seat.entities.push_back(own(1));
        seat.entities.push_back(own(8, speed(2.0f)));
        seat.oldIds.push_back({at({2}), at({7, 2})});
        seat.oldIds.push_back({at({7, 2}), at({8})});
        prefabs.publish(1, seat);
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));

        const scene::join_result joined = prefabs.join(file);
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {11, 8})) == 9.0f);
        CHECK(joined.unapplied.empty());
    }

    TEST_CASE("join - a name is led from the outside in, and again from the top until nothing changes") {
        shelf prefabs = {};
        // The wheel's nut (3) is its part 6 now. The car dragged that part out of the wheel as its own part 14.
        scene::prefab_file innerWheel = new_prefab("wheel");
        innerWheel.entities.push_back(own(1));
        innerWheel.entities.push_back(own(6, speed(1.0f)));
        innerWheel.oldIds.push_back({at({3}), at({6})});
        prefabs.publish(1, innerWheel);
        scene::prefab_file outerCar = car();
        outerCar.entities.push_back(own(14, speed(5.0f)));
        outerCar.changes.push_back(removed({11, 6}));
        outerCar.oldIds.push_back({at({11, 6}), at({14})});
        prefabs.publish(2, outerCar);

        // The garage still names the nut as the wheel had it first: the wheel's row leads to a name that only the
        // car's row leads on from.
        scene::prefab_file file = new_level("garage");
        file.instances.push_back(copy_of(20, 2));
        file.changes.push_back(values({20, 11, 3}, set_speed(9.0f)));
        file.entities.push_back(own(30, "{}", under({20, 11, 3})));

        const scene::join_result joined = prefabs.join(file);
        const u32 part = entry_of(joined.tree, {20, 14});
        CHECK(prefabs.speed_of(joined.tree, part) == 9.0f);
        // The garage's own bolt hangs there too, and does not wait for a place that never comes back.
        CHECK(prefabs.parent_of(joined.tree, entry_of(joined.tree, {30})) == part);
        CHECK(joined.tree.waiting.empty());
        CHECK(joined.unapplied.empty());
        CHECK(joined.led);
    }

    TEST_CASE("join - below a copy whose prefab is missing no name is led") {
        shelf prefabs = {};
        // The car's wheel is missing, and the car's file has a row for a part of it.
        scene::prefab_file brokenCar = car(77);
        brokenCar.entities.push_back(own(14, speed(5.0f)));
        brokenCar.oldIds.push_back({at({11, 2}), at({14})});
        prefabs.publish(2, brokenCar);
        scene::prefab_file file = new_level("garage");
        file.instances.push_back(copy_of(20, 2));
        file.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));

        const scene::join_result joined = prefabs.join(file);
        // Nobody knows whether the wheel has a part 2 today, so the entry waits as it is until the file is back.
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {20, 14})) == 5.0f);
        CHECK(joined.unapplied == std::vector<prefab_path>{at({20, 11, 2})});
        CHECK_FALSE(joined.led);
    }

    TEST_CASE("join - an entry that already has the new name wins over one that is led to it") {
        shelf prefabs = {};
        prefabs.publish(1, renamed_wheel());
        scene::prefab_file file = new_level();
        file.instances.push_back(copy_of(11, 1));
        file.changes.push_back(values({11, 2}, set_speed(9.0f)));
        file.changes.push_back(values({11, 6}, set_speed(4.0f)));

        const scene::join_result joined = prefabs.join(file);
        CHECK(prefabs.speed_of(joined.tree, entry_of(joined.tree, {11, 6})) == 4.0f);
        CHECK(joined.unapplied.empty());
    }

    TEST_CASE("lead_path and first_path - one prefab's rows, forwards and backwards") {
        shelf prefabs = {};
        scene::prefab_file seat = new_prefab("car");
        seat.entities.push_back(own(1));
        seat.entities.push_back(own(8));
        seat.entities.push_back(own(9));
        seat.oldIds.push_back({at({2}), at({7, 2})});
        seat.oldIds.push_back({at({7, 2}), at({8})});
        // A row a copy left behind when it ended: its new name names no part of the prefab today.
        seat.oldIds.push_back({at({4}), at({5})});
        const scene::joined_tree tree = prefabs.join(seat).tree;

        CHECK(scene::lead_path(at({2}), tree) == at({8}));
        CHECK(scene::lead_path(at({2, 50}), tree) == at({8, 50}));
        // A name that names a part is nobody's old name.
        CHECK(scene::lead_path(at({8}), tree) == at({8}));
        CHECK(scene::lead_path(at({9}), tree) == at({9}));
        CHECK(scene::lead_path(at({3}), tree) == at({3}));

        CHECK(scene::first_path(at({8}), tree) == at({2}));
        CHECK(scene::first_path(at({9}), tree) == at({9}));
        // Today's name is led back only by a row whose new name the prefab gives a part today.
        CHECK(scene::first_path(at({5}), tree) == at({5}));
    }

    TEST_CASE("lead_rows - the rows a scene holds are led on both sides, and one that says nothing more is dropped") {
        shelf prefabs = {};
        prefabs.publish(1, wheel());
        // The car after the wheel in it was unpacked and applied: its root and rim are the car's own 61 and 62.
        scene::prefab_file ownWheel = new_prefab("car");
        ownWheel.entities.push_back(own(10, named("car")));
        ownWheel.entities.push_back(own(61, named("front"), under({10})));
        ownWheel.entities.push_back(own(62, named("rim"), under({61})));
        ownWheel.oldIds.push_back({at({11}), at({61})});
        ownWheel.oldIds.push_back({at({11, 2}), at({62})});
        prefabs.publish(2, ownWheel);
        // A seat whose cushion 5 is its part 85 by now.
        scene::prefab_file seat = new_prefab("seat");
        seat.entities.push_back(own(80, named("seat")));
        seat.entities.push_back(own(85, named("cushion"), under({80})));
        seat.oldIds.push_back({at({5}), at({85})});
        prefabs.publish(3, seat);

        scene::prefab_file names = new_level("level");
        names.entities.push_back(own(70, "{}", under({}, 1024)));
        names.instances.push_back(copy_of(20, 2, under({}, 2048), "car"));
        names.instances.push_back(copy_of(76, 3, under({}, 3072), "seat"));
        const std::vector<scene::old_name> held = {
            {at({20, 11, 2}), at({70})},           // the scene made the car's rim its own part
            {at({75}), at({76, 5})},               // and its own cushion a part of the seat
            {at({20, 11}), at({20, 61})},          // the car says this itself by now
            {at({90}), at({91})},                  // nothing of a prefab is on its way
            {at({20, 62}), at({71})},              // a second row for the rim, by its new name: the first one stands
        };
        const core::result<std::vector<scene::old_name>> led = scene::detail::lead_rows(
          held,
          names,
          scene::prefab_lookup{&shelf::find, &prefabs},
          prefabs.registry
        );
        CONJURE_REQUIRE_OK(led);
        std::vector<std::pair<prefab_path, prefab_path>> rows = {};
        for (const scene::old_name &row : led.value()) {
            rows.emplace_back(row.was, row.now);
        }
        std::vector<std::pair<prefab_path, prefab_path>> expected = {
            {at({20, 62}), at({70})},
            {at({75}), at({76, 85})},
            {at({90}), at({91})},
        };
        std::sort(expected.begin(), expected.end());
        CHECK(rows == expected);
    }
}
