#include "prefab_test_kit.h"
#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "scene/prefab_capture.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include <algorithm>
#include <format>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

// Writing connected prefabs (docs/design/13_scene.md): a tree as it is shown becomes the text of its file again,
// old text first, and Apply, Create, Revert, Unpack and taking a part out of its copy are planned. Every case joins
// files in memory, changes the joined tree the way an editor would (prefab_kit::stage), and reads the text that
// comes back.
//
// The ids are the ones of the join's tests: a wheel (root 1) with a rim (2) and a nut (3) below the rim, a car
// (root 10) with the wheel as its instance 11, a level with the car as its instance 20, wheels of its own from 50
// on and own parts from 30 on. New ids that a plan asks for count up from 900.

namespace {

    namespace json = core::json;
    using json::document;
    using scene::NO_ENTRY;
    using scene::prefab_path;
    using namespace prefab_kit;

    [[nodiscard]] const scene::file_change *change_named(const scene::prefab_file &file, const prefab_path &path) {
        for (const scene::file_change &change : file.changes) {
            if (change.part == path) {
                return &change;
            }
        }
        return nullptr;
    }

    [[nodiscard]] const scene::file_change *change_at(const scene::prefab_file &file, std::initializer_list<u64> ids) {
        return change_named(file, at(ids));
    }

    [[nodiscard]] const scene::file_instance *instance_at(const scene::prefab_file &file, const core::uuid &guid) {
        for (const scene::file_instance &instance : file.instances) {
            if (instance.guid == guid) {
                return &instance;
            }
        }
        return nullptr;
    }

    [[nodiscard]] u32 entry_named(const scene::joined_tree &tree, const prefab_path &name) {
        for (u32 entry = 0; entry < tree.table.size(); ++entry) {
            if (tree.table[entry].path == name) {
                return entry;
            }
        }
        return NO_ENTRY;
    }

    [[nodiscard]] prefab_path below(prefab_path start, u64 number) {
        start.ids.push_back(id(number));
        return start;
    }

    /// <summary>
    /// 'name' with its first 'count' ids replaced by 'start'.
    /// </summary>
    [[nodiscard]] prefab_path joined_name(prefab_path start, const prefab_path &name, usize count) {
        start.ids.insert(start.ids.end(), name.ids.begin() + static_cast<std::ptrdiff_t>(count), name.ids.end());
        return start;
    }

    [[nodiscard]] const scene::file_entity *entity_at(const scene::prefab_file &file, const core::uuid &guid) {
        for (const scene::file_entity &entity : file.entities) {
            if (entity.guid == guid) {
                return &entity;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::string speed_value(f32 value) {
        return std::format(R"({{"value":{:.1f}}})", value);
    }

    [[nodiscard]] std::string holder(u32 entry) {
        return std::format(R"({{"other":{},"weight":1}})", entry);
    }

    [[nodiscard]] bool same_json(const document &left, std::string_view right) {
        return left.to_canonical_string() == text(right).to_canonical_string();
    }

    [[nodiscard]] u32 parent_in(shelf &on, const scene::joined_tree &tree, u32 entry) {
        return stage(on, tree).parent_of(entry);
    }

    /// <summary>
    /// The name a plan gives an entry, or an empty path when the entry keeps its name.
    /// </summary>
    [[nodiscard]] prefab_path name_after(const scene::detail::prefab_plan &plan, u32 entry) {
        for (const scene::detail::renamed_part &renamed : plan.renamed) {
            if (renamed.entry == entry) {
                return renamed.path;
            }
        }
        return {};
    }

    /// <summary>
    /// Where a row leads an old name, or an empty path when no row has it.
    /// </summary>
    [[nodiscard]] prefab_path row_from(std::span<const scene::old_name> rows, std::initializer_list<u64> was) {
        for (const scene::old_name &row : rows) {
            if (row.was == at(was)) {
                return row.now;
            }
        }
        return {};
    }

    // A level: the car as its instance 20, a wheel of its own as 50, and an own part 30 with a speed.
    [[nodiscard]] scene::prefab_file garage() {
        scene::prefab_file file = new_level("garage");
        file.entities.push_back(own(30, speed(1.0f)));
        file.instances.push_back(copy_of(20, 2, {}, "car"));
        file.instances.push_back(copy_of(50, 1, {}, "spare"));
        return file;
    }

    /// <summary>
    /// A library with the wheel as prefab 1, the car as 2, the spoked wheel as 3 and the wide wheel as 4.
    /// </summary>
    void fill(library &all) {
        all.publish(1, wheel());
        all.publish(2, car());
        all.publish(3, spoked_wheel());
        all.publish(4, wide_wheel());
    }
}

TEST_SUITE("scene/prefab_capture") {

    /*=======================================================================*/
    // The text of a tree

    TEST_CASE("capture - a file nobody changed is written with the same bytes") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.entities.push_back(own(31, link(scene::FIRST_REFERENCE_NUMBER + 7), under({20, 11, 2}, 1024)));
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({50, 3}));
        level.references.push_back({scene::FIRST_REFERENCE_NUMBER + 7, at({50, 2})});

        const std::vector<scene::prefab_file> files = {wheel(), spoked_wheel(), car(), car_with_cap(), level};
        for (const scene::prefab_file &file : files) {
            CAPTURE(file.name);
            const scene::join_result joined = all.on.join(file);
            const scene::prefab_file again = capture(all.on, joined.tree, file.kind, &file, joined.wentWithRemoved);
            CHECK(bytes_of(again) == bytes_of(file));
        }
    }

    TEST_CASE("capture - a text made without the old one joins to the same tree") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.entities.push_back(own(31, link(scene::FIRST_REFERENCE_NUMBER), under({20, 11, 2}, 1024)));
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(moved({50, 3}, under({50})));
        level.changes.push_back(kind({20, 11}, asset(4)));
        level.references.push_back({scene::FIRST_REFERENCE_NUMBER, at({50, 2})});

        const std::vector<scene::prefab_file> files = {wheel(), car_with_cap(), level};
        for (const scene::prefab_file &file : files) {
            CAPTURE(file.name);
            const scene::join_result joined = all.on.join(file);
            const scene::prefab_file fresh = capture(all.on, joined.tree, file.kind, nullptr, joined.wentWithRemoved);
            CHECK(look_of(all.on, all.on.join(fresh).tree) == look_of(all.on, joined.tree));
        }
    }

    TEST_CASE("capture - a changed value is one 'set' with the field that differs") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.set(shown.entry({20, 11, 2}), "test.speed", speed_value(9.0f));

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(written.changes.size() == 1);
        CHECK(written.changes[0].part == at({20, 11, 2}));
        CHECK_FALSE(written.changes[0].removed);
        CHECK_FALSE(written.changes[0].place.has_value());
        CHECK(same_json(written.changes[0].components, set_speed(9.0f)));
        // The spare wheel shows the prefab's value, and nothing is said about it.
        CHECK(change_at(written, {50, 2}) == nullptr);
    }

    TEST_CASE("capture - old text first: a change that equals the inner prefab's value stays a change") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.changes.push_back(values({50, 2}, set_speed(2.0f)));
        const scene::join_result joined = all.on.join(level);

        const scene::prefab_file kept = capture(all.on, joined.tree, level.kind, &level);
        REQUIRE(change_at(kept, {50, 2}) != nullptr);
        CHECK(same_json(change_at(kept, {50, 2})->components, set_speed(2.0f)));
        // Without the old text nobody can tell, and the text says only what differs.
        const scene::prefab_file fresh = capture(all.on, joined.tree, level.kind, nullptr);
        CHECK(fresh.changes.empty());
    }

    TEST_CASE("capture - an own part is written whole, and a component it gains or loses with it") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        const u32 box = shown.entry({30});
        shown.set(box, "conjure.scene.name", R"({"value":"box"})");
        shown.drop(box, "test.speed");

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(entity_at(written, id(30)) != nullptr);
        CHECK(same_json(entity_at(written, id(30))->components, named("box")));
        CHECK(written.changes.empty());
    }

    TEST_CASE("capture - a part somebody removed is said removed, with each part that went with it") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.remove(shown.entry({50, 2}));

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(written.changes.size() == 2);
        CHECK(written.changes[0].part == at({50, 2}));
        CHECK(written.changes[0].removed);
        CHECK(written.changes[1].part == at({50, 3}));
        CHECK(written.changes[1].removed);
        CHECK(look_of(all.on, all.on.join(written).tree) == look_of(all.on, shown.tree()));
    }

    TEST_CASE("capture - a part that went with a removed one gets no entry of its own") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.changes.push_back(removed({50, 2}));
        const scene::join_result joined = all.on.join(level);
        REQUIRE(joined.wentWithRemoved == std::vector<prefab_path>{at({50, 3})});

        const scene::prefab_file written = capture(all.on, joined.tree, level.kind, &level, joined.wentWithRemoved);
        REQUIRE(written.changes.size() == 1);
        CHECK(written.changes[0].part == at({50, 2}));
        // Whoever forgets what went along removes the nut by itself.
        const scene::prefab_file careless = capture(all.on, joined.tree, level.kind, &level);
        CHECK(careless.changes.size() == 2);
    }

    TEST_CASE("capture - a moved part says its new parent and its place there") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.hang(shown.entry({50, 3}), shown.entry({50}), 0);

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(written.changes.size() == 1);
        CHECK(written.changes[0].part == at({50, 3}));
        REQUIRE(written.changes[0].place.has_value());
        CHECK(written.changes[0].place->parent == at({50}));
        CHECK(written.changes[0].place->after.empty());
        CHECK(look_of(all.on, all.on.join(written).tree) == look_of(all.on, shown.tree()));
    }

    TEST_CASE("capture - a move onto a part that this text removes is not kept") {
        library all = {};
        all.publish(3, spoked_wheel());
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(11, 3));
        level.changes.push_back(moved({11, 4}, under({11, 3})));
        stage shown(all.on, all.on.join(level).tree);
        // The person hangs 4 back where the prefab has it, and removes 3.
        shown.hang(shown.entry({11, 4}), shown.entry({11}), 2);
        shown.remove(shown.entry({11, 3}));

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        // The old move would take 4 along with 3 as soon as the text is joined again.
        for (const scene::file_change &change : written.changes) {
            const bool ontoRemoved = change.place.has_value() && change.place->parent == at({11, 3});
            CHECK_FALSE(ontoRemoved);
        }
        CHECK(look_of(all.on, all.on.join(written).tree) == look_of(all.on, shown.tree()));
    }

    TEST_CASE("capture - an own part below a part of a copy has its place in its own entry") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.hang(shown.entry({30}), shown.entry({20, 11, 2}), 1);

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(entity_at(written, id(30)) != nullptr);
        CHECK(entity_at(written, id(30))->place.parent == at({20, 11, 2}));
        // The nut is the rim's only natural child, and the box follows it.
        CHECK(entity_at(written, id(30))->place.after == at({20, 11, 3}));
        CHECK(written.changes.empty());
    }

    /*=======================================================================*/
    // The order of siblings

    TEST_CASE("capture - the longest run that is still in order stays, and the rest says where it stands") {
        library all = {};
        fill(all);
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(50, 3));
        stage shown(all.on, all.on.join(level).tree);
        shown.hang(shown.entry({50, 4}), shown.entry({50}), 0);

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(written.changes.size() == 1);
        CHECK(written.changes[0].part == at({50, 4}));
        REQUIRE(written.changes[0].place.has_value());
        CHECK(written.changes[0].place->parent == at({50}));
        CHECK(written.changes[0].place->after.empty());
        CHECK(written.changes[0].place->order == scene::ORDER_STEP);
        const stage again(all.on, all.on.join(written).tree);
        CHECK(again.children_of(again.entry({50})) ==
              std::vector<u32>{again.entry({50, 4}), again.entry({50, 2}), again.entry({50, 3})});
    }

    TEST_CASE("capture - a part put between two others takes a number between theirs, and theirs stay") {
        library all = {};
        fill(all);
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(50, 3));
        stage shown(all.on, all.on.join(level).tree);
        const u32 root = shown.entry({50});
        static_cast<void>(shown.add(31, speed(1.0f), root, 0));
        const scene::prefab_file first = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(entity_at(first, id(31)) != nullptr);
        CHECK(entity_at(first, id(31))->place.order == scene::ORDER_STEP);

        static_cast<void>(shown.add(32, speed(1.0f), root, 0));
        static_cast<void>(shown.add(33, speed(1.0f), root, 2));
        const scene::prefab_file second = capture(all.on, shown.tree(), level.kind, &first);
        REQUIRE(entity_at(second, id(32)) != nullptr);
        REQUIRE(entity_at(second, id(33)) != nullptr);
        CHECK(entity_at(second, id(31))->place.order == scene::ORDER_STEP);
        CHECK(entity_at(second, id(32))->place.order < scene::ORDER_STEP);
        CHECK(entity_at(second, id(33))->place.order > scene::ORDER_STEP);
        CHECK(entity_at(second, id(33))->place.after.empty());
        const stage again(all.on, all.on.join(second).tree);
        const std::vector<u32> children = again.children_of(again.entry({50}));
        REQUIRE(children.size() == 6);
        CHECK(children[0] == again.entry({32}));
        CHECK(children[1] == again.entry({31}));
        CHECK(children[2] == again.entry({33}));
    }

    TEST_CASE("capture - old text first: an order whose anchor has gone stays as long as it gives what is shown") {
        library all = {};
        fill(all);
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(50, 3));
        level.entities.push_back(own(31, speed(1.0f), under({50}, 7, {50, 99})));
        const scene::join_result joined = all.on.join(level);

        const scene::prefab_file written = capture(all.on, joined.tree, level.kind, &level);
        REQUIRE(entity_at(written, id(31)) != nullptr);
        CHECK(entity_at(written, id(31))->place.after == at({50, 99}));
        CHECK(entity_at(written, id(31))->place.order == 7);
    }

    /*=======================================================================*/
    // References and guids

    TEST_CASE("capture - an entity field is a number with a row, and the row stays when the field changes") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        const u32 box = shown.entry({30});
        shown.set(box, "test.entity_holder", holder(shown.entry({20, 11, 2})));

        const scene::prefab_file first = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(first.references.size() == 1);
        const u32 number = first.references[0].number;
        CHECK(number >= scene::FIRST_REFERENCE_NUMBER);
        CHECK(number < scene::REFERENCE_NUMBER_END);
        CHECK(first.references[0].part == at({20, 11, 2}));
        REQUIRE(entity_at(first, id(30)) != nullptr);
        CHECK(entity_at(first, id(30))->components.root()["test.entity_holder"]["other"].as_u64() == number);
        // The same tree again: the same number, and the same bytes.
        CHECK(bytes_of(capture(all.on, shown.tree(), level.kind, &first)) == bytes_of(first));

        shown.set(box, "test.entity_holder", holder(shown.entry({50, 3})));
        const scene::prefab_file second = capture(all.on, shown.tree(), level.kind, &first);
        REQUIRE(second.references.size() == 2);
        const bool kept = second.references[0].number == number || second.references[1].number == number;
        CHECK(kept);
        const u64 held = entity_at(second, id(30))->components.root()["test.entity_holder"]["other"].as_u64();
        CHECK(held != number);
        for (const scene::file_reference &row : second.references) {
            CHECK(row.part == (row.number == number ? at({20, 11, 2}) : at({50, 3})));
        }
    }

    TEST_CASE("capture - a saved unknown number cannot alias a new reference even on a waiting row") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        constexpr u32 UNKNOWN = scene::REFERENCE_NUMBER_END;
        level.entities.push_back(own(31, link(UNKNOWN)));
        level.changes.push_back(values({50, 99}, R"({"test.entity_holder":{"add":{"other":2147483648}}})"));
        level.changes.push_back(values({50, 98}, R"({"test.entity_holder":{"add":{"other":4294967294}}})"));
        testing::log_capture logs = {};
        const auto joined = all.on.join(level);
        CHECK(all.on.link_of(joined.tree, entry_of(joined.tree, {31})) == NO_ENTRY);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "other"));
        CHECK(logs.contains(core::log_level::WARN, id(31).to_string()));

        stage shown(all.on, joined.tree);
        shown.set(shown.entry({30}), "test.entity_holder", holder(shown.entry({50, 2})));
        const auto written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(written.references.size() == 1);
        CHECK(written.references[0].number < scene::REFERENCE_NUMBER_END);
        CHECK(written.references[0].part == at({50, 2}));
        REQUIRE(entity_at(written, id(31)) != nullptr);
        CHECK(entity_at(written, id(31))->components.root()["test.entity_holder"]["other"].as_u64() == UNKNOWN);
        for (const auto &row : level.changes) {
            const auto *kept = change_named(written, row.part);
            REQUIRE(kept != nullptr);
            CHECK(kept->components.to_canonical_string() == row.components.to_canonical_string());
        }
    }

    TEST_CASE("capture - a reference whose part is missing keeps its number") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.entities.at(0) = own(30, link(scene::FIRST_REFERENCE_NUMBER + 3));
        level.references.push_back({scene::FIRST_REFERENCE_NUMBER + 3, at({50, 7})});
        const scene::join_result joined = all.on.join(level);

        const scene::prefab_file written = capture(all.on, joined.tree, level.kind, &level);
        CHECK(bytes_of(written) == bytes_of(level));
    }

    TEST_CASE("capture - what a file says about a copy whose prefab is missing stays, on the copy's root too") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.changes.push_back(values({50}, R"({"test.speed":{"add":{"value":4.0}}})"));
        level.changes.push_back(values({50, 2}, set_speed(6.0f)));
        level.changes.push_back(values({20, 11}, R"({"test.speed":{"add":{"value":5.0}}})"));
        const std::map<prefab_path, std::string> before = look_of(all.on, all.on.join(level).tree);

        // The wheel is missing: both copies of it are shown without anything the level says about them.
        library without = {};
        without.publish(2, car());
        without.publish(3, spoked_wheel());
        without.publish(4, wide_wheel());
        const scene::join_result joined = without.on.join(level);
        const scene::prefab_file written = capture(without.on, joined.tree, level.kind, &level);
        CHECK(bytes_of(written) == bytes_of(level));
        // The wheel comes back, and everything is as it was.
        CHECK(look_of(all.on, all.on.join(written).tree) == before);
    }

    TEST_CASE("capture - the name of an instance inside a copy is a change like any other") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        // The car calls its wheel "front" in its own file. The level gives that wheel another name.
        shown.set(shown.entry({20, 11}), "conjure.scene.name", R"({"value":"rear"})");

        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(change_at(written, {20, 11}) != nullptr);
        const std::string_view renamed = R"({"conjure.scene.name":{"set":{"value":"rear"}}})";
        CHECK(same_json(change_at(written, {20, 11})->components, renamed));
        CHECK(look_of(all.on, all.on.join(written).tree) == look_of(all.on, shown.tree()));
    }

    TEST_CASE("capture - a scene lists the guid of a part that does not have the derived one") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        const scene::join_result joined = all.on.join(level);
        CHECK(capture(all.on, joined.tree, level.kind, &level).guids.empty());

        stage shown(all.on, joined.tree);
        shown.set(shown.entry({50, 2}), "conjure.scene.guid", std::format(R"({{"value":"{}"}})", id(777).to_string()));
        const scene::prefab_file written = capture(all.on, shown.tree(), level.kind, &level);
        REQUIRE(written.guids.size() == 1);
        CHECK(written.guids[0].part == at({50, 2}));
        CHECK(written.guids[0].guid == id(777));
        CHECK(look_of(all.on, all.on.join(written).tree) == look_of(all.on, shown.tree()));
    }

    /*=======================================================================*/
    // Create

    TEST_CASE("plan_create - a part and what hangs below it become a prefab, and the part its first instance") {
        library all = {};
        fill(all);
        scene::prefab_file level = new_level();
        level.entities.push_back(own(30, named("box")));
        level.entities.push_back(own(31, speed(4.0f), under({30}, 1024)));
        level.entities.push_back(own(32, link(scene::FIRST_REFERENCE_NUMBER), under({30}, 2048)));
        level.references.push_back({scene::FIRST_REFERENCE_NUMBER, at({31})});
        const scene::join_result joined = all.on.join(level);
        const u32 box = entry_of(joined.tree, {30});

        scene::detail::plan_request asked = all.request(joined.tree, level, box);
        asked.created = asset(9);
        asked.createdName = "box";
        auto plan = scene::detail::plan_create(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);

        // The new file: a root and the two parts below it, under new ids, with the reference between them.
        CHECK(plan->prefab == asset(9));
        CHECK(plan->file.kind == scene::prefab_file_kind::PREFAB);
        REQUIRE(plan->file.entities.size() == 3);
        CHECK(plan->file.instances.empty());
        CHECK(plan->file.changes.empty());
        REQUIRE(plan->file.references.size() == 1);
        REQUIRE(plan->renamed.size() == 2);
        CHECK(plan->renamed[0].entry == entry_of(joined.tree, {31}));
        CHECK(plan->renamed[0].path.size() == 2);
        CHECK(plan->renamed[0].path.ids[0] == id(30));
        CHECK(plan->renamed[0].owner == box);
        CHECK(plan->file.references[0].part.ids == std::vector<core::uuid>{plan->renamed[0].path.ids[1]});

        // The scene: the box is an instance, and its parts are the prefab's.
        CHECK(plan->scene.entities.empty());
        REQUIRE(plan->scene.instances.size() == 1);
        CHECK(plan->scene.instances[0].guid == id(30));
        CHECK(plan->scene.instances[0].prefab == asset(9));
        CHECK(plan->scene.instances[0].name == "box");
        CHECK(plan->scene.changes.empty());

        // Joined with the new prefab, the scene shows what it showed, part by part and guid by guid.
        all.publish(9, plan->file);
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        REQUIRE(after.table.size() == joined.tree.table.size());
        const u32 fast = find_entry(after, {30, plan->renamed[0].path.ids[1].low()});
        REQUIRE(fast != NO_ENTRY);
        CHECK(all.on.speed_of(after, fast) == 4.0f);
        CHECK(all.on.guid_of(after, fast) == id(31));
        const u32 holderEntry = find_entry(after, {30, plan->renamed[1].path.ids[1].low()});
        REQUIRE(holderEntry != NO_ENTRY);
        CHECK(all.on.link_of(after, holderEntry) == fast);
    }

    TEST_CASE("plan_create - a prefab that is missing below the part refuses") {
        library all = {};
        fill(all);
        scene::prefab_file level = new_level();
        level.entities.push_back(own(30));
        level.instances.push_back(copy_of(50, 77, under({30})));
        const scene::join_result joined = all.on.join(level);

        scene::detail::plan_request asked = all.request(joined.tree, level, entry_of(joined.tree, {30}));
        asked.created = asset(9);
        CONJURE_CHECK_ERROR(
          scene::detail::plan_create(asked, all.lookup(), all.on.registry),
          scene::scene_error::PREFAB_NOT_LOADED
        );
    }

    /*=======================================================================*/
    // Apply

    TEST_CASE("plan_apply - a changed value goes into the prefab, and the scene stops saying it") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.instances.push_back(copy_of(51, 1, {}, "other"));
        level.changes.push_back(values({51, 2}, set_speed(7.0f)));
        stage shown(all.on, all.on.join(level).tree);
        shown.set(shown.entry({50, 2}), "test.speed", speed_value(9.0f));
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({50})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(1));
        REQUIRE(entity_at(plan->file, id(2)) != nullptr);
        CHECK(entity_at(plan->file, id(2))->components.root()["test.speed"]["value"].as_f64() == 9.0);
        CHECK(plan->renamed.empty());
        // The scene holds this copy, so the root takes the copy's name and transform. Every instance says its
        // own anyway.
        const json::value rootName = plan->file.entities[0].components.root()["conjure.scene.name"]["value"];
        CHECK(rootName.as_string() == "spare");
        // The other wheel keeps what the scene says about it, and nothing else is said.
        REQUIRE(plan->scene.changes.size() == 1);
        CHECK(plan->scene.changes[0].part == at({51, 2}));
        CHECK(same_json(plan->scene.changes[0].components, set_speed(7.0f)));

        // With the new wheel published every copy follows: the car's wheel too.
        all.publish(1, plan->file);
        all.publish(2, car());
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        CHECK(all.on.speed_of(after, entry_of(after, {50, 2})) == 9.0f);
        CHECK(all.on.speed_of(after, entry_of(after, {51, 2})) == 7.0f);
        CHECK(all.on.speed_of(after, entry_of(after, {20, 11, 2})) == 9.0f);
    }

    TEST_CASE("plan_apply - a part of the scene below the copy becomes the prefab's, and keeps its guid") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.hang(shown.entry({30}), shown.entry({50, 2}), 0);
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({50})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        REQUIRE(plan->renamed.size() == 1);
        CHECK(plan->renamed[0].entry == shown.entry({30}));
        CHECK(plan->renamed[0].path == at({50, 900}));
        CHECK(plan->renamed[0].owner == shown.entry({50}));
        REQUIRE(entity_at(plan->file, id(900)) != nullptr);
        CHECK(entity_at(plan->file, id(900))->place.parent == at({2}));
        CHECK(same_json(entity_at(plan->file, id(900))->components, speed(1.0f)));
        CHECK(plan->scene.entities.empty());
        CHECK(plan->scene.changes.empty());
        REQUIRE(plan->scene.guids.size() == 1);
        CHECK(plan->scene.guids[0].part == at({50, 900}));
        CHECK(plan->scene.guids[0].guid == id(30));
    }

    TEST_CASE("plan_apply - a reference out of the prefab stays the scene's, and the prefab keeps its own") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.set(shown.entry({50, 3}), "test.entity_holder", holder(shown.entry({30})));
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({50})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        // The nut of the prefab still names its rim, under the number it had.
        REQUIRE(entity_at(plan->file, id(3)) != nullptr);
        CHECK(same_json(entity_at(plan->file, id(3))->components, link(scene::FIRST_REFERENCE_NUMBER)));
        REQUIRE(plan->file.references.size() == 1);
        CHECK(plan->file.references[0].number == scene::FIRST_REFERENCE_NUMBER);
        CHECK(plan->file.references[0].part == at({2}));
        REQUIRE(plan->scene.changes.size() == 1);
        CHECK(plan->scene.changes[0].part == at({50, 3}));
        REQUIRE(plan->scene.references.size() == 1);
        CHECK(plan->scene.references[0].part == at({30}));
        CHECK(same_json(
          plan->scene.changes[0].components,
          std::format(R"({{"test.entity_holder":{{"set":{{"other":{}}}}}}})", plan->scene.references[0].number)
        ));
    }

    TEST_CASE("plan_apply - a wheel inside a car is applied from the level, and the level stops saying it") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.set(shown.entry({20, 11, 2}), "test.speed", speed_value(6.0f));
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({20, 11})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(1));
        CHECK(entity_at(plan->file, id(2))->components.root()["test.speed"]["value"].as_f64() == 6.0);
        // The car's name for its wheel is the car's own: the wheel's file keeps its root's name.
        CHECK(same_json(plan->file.entities[0].components, named("wheel")));
        CHECK(plan->scene.changes.empty());
    }

    TEST_CASE("plan_apply - a part that got a new name inside a copy leaves a row in that copy's file") {
        library all = {};
        fill(all);
        // A car with a rack of its own (13), and a box (14) on the rack.
        scene::prefab_file racked = car();
        racked.entities.push_back(own(13, named("rack"), under({10})));
        racked.entities.push_back(own(14, named("box"), under({13})));
        all.publish(2, racked);
        const scene::prefab_file level = garage();
        const scene::join_result joined = all.on.join(level);

        // In the level the rack becomes a prefab of its own. The box is that prefab's part from now on, and the
        // level holds the row that leads its old name there.
        scene::detail::plan_request made = all.request(joined.tree, level, entry_of(joined.tree, {20, 13}));
        made.created = asset(9);
        made.createdName = "rack";
        auto first = scene::detail::plan_create(made, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(first);
        const prefab_path boxNow = row_from(first->rows, {20, 14});
        REQUIRE(boxNow.size() == 3);
        CHECK(boxNow.starts_with(at({20, 13})));

        // Then the car is applied from the same level. Its file had the name 14, and has it no more: the file
        // says where that part is now, for every other text that names it through a copy of the car.
        all.publish(9, first->file);
        const scene::joined_tree next = all.on.join(first->scene).tree;
        scene::detail::plan_request asked = all.request(next, first->scene, entry_of(next, {20}));
        asked.scene.rows = first->rows;
        auto second = scene::detail::plan_apply(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(second);
        CHECK(second->prefab == asset(2));
        CHECK(entity_at(second->file, id(14)) == nullptr);
        REQUIRE(second->file.oldIds.size() == 1);
        CHECK(second->file.oldIds[0].was == at({14}));
        CHECK(second->file.oldIds[0].now == prefab_path{{boxNow.ids[1], boxNow.ids[2]}});
    }

    TEST_CASE("plan_apply - a part that goes into the prefab never takes an id the prefab has") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.hang(shown.entry({30}), shown.entry({50, 2}), 0);
        const scene::joined_tree tree = shown.tree();
        // Whoever gives out ids offers the rim's and the nut's first.
        all.nextId = 2;

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({50})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        REQUIRE(plan->renamed.size() == 1);
        CHECK(plan->renamed[0].path == at({50, 4}));
        REQUIRE(entity_at(plan->file, id(4)) != nullptr);
        CHECK(entity_at(plan->file, id(4))->place.parent == at({2}));
        CHECK(plan->file.entities.size() == 4);
    }

    TEST_CASE("plan_apply - a removed part of an inner prefab stays removed in the applied file") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        stage shown(all.on, all.on.join(level).tree);
        shown.remove(shown.entry({20, 11, 3}));
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({20})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(2));
        // The nut is the wheel's part, so the car's file says that it is gone, and the scene says nothing more:
        // what Apply takes into the file is no longer this copy's own change.
        REQUIRE(plan->file.changes.size() == 1);
        CHECK(plan->file.changes[0].part == at({11, 3}));
        CHECK(plan->file.changes[0].removed);
        CHECK(plan->scene.changes.empty());
    }

    TEST_CASE("plan_apply - a removal goes into the prefab's own file, and what Apply did not take stays") {
        library all = {};
        fill(all);
        // The level says three things that Apply on the car does not take: the spare wheel's nut is gone, a part
        // the car does not have (99) is gone, and one that it does not have has a value.
        scene::prefab_file level = garage();
        level.changes.push_back(removed({50, 3}));
        level.changes.push_back(removed({20, 99}));
        level.changes.push_back(values({20, 98}, set_speed(8.0f)));
        // The car gets a part of its own (12), which this copy then removes.
        scene::prefab_file roofed = car();
        roofed.entities.push_back(own(12, speed(4.0f), under({10})));
        all.publish(2, roofed);
        stage shown(all.on, all.on.join(level).tree);
        shown.remove(shown.entry({20, 12}));
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({20})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(2));
        // The car's file no longer holds the part, and the scene stops saying that it is gone.
        CHECK(entity_at(plan->file, id(12)) == nullptr);
        CHECK(change_at(plan->scene, {20, 12}) == nullptr);
        // The rest is the scene's as before.
        REQUIRE(plan->scene.changes.size() == 3);
        REQUIRE(change_at(plan->scene, {50, 3}) != nullptr);
        CHECK(change_at(plan->scene, {50, 3})->removed);
        REQUIRE(change_at(plan->scene, {20, 99}) != nullptr);
        CHECK(change_at(plan->scene, {20, 99})->removed);
        REQUIRE(change_at(plan->scene, {20, 98}) != nullptr);
        CHECK(same_json(change_at(plan->scene, {20, 98})->components, set_speed(8.0f)));
    }

    TEST_CASE("plan_apply - a part that went with a removed part does not come back in the applied file") {
        library all = {};
        fill(all);
        // The car gets a part of its own (12) on the rim of its wheel, and hangs the wheel's nut on it. (A part of
        // the wheel may only hang inside the wheel.)
        scene::prefab_file roofed = car();
        roofed.entities.push_back(own(12, speed(4.0f), under({11, 2})));
        roofed.changes.push_back(moved({11, 3}, under({12})));
        all.publish(2, roofed);
        scene::prefab_file level = garage();
        level.changes.push_back(removed({20, 12}));
        const scene::join_result joined = all.on.join(level);
        REQUIRE(joined.wentWithRemoved == std::vector<prefab_path>{at({20, 11, 3})});

        scene::detail::plan_request asked = all.request(joined.tree, level, entry_of(joined.tree, {20}));
        asked.scene.wentWithRemoved = joined.wentWithRemoved;
        auto plan = scene::detail::plan_apply(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == asset(2));
        CHECK(entity_at(plan->file, id(12)) == nullptr);
        // Nobody removed the nut by itself. The car's file has to say that it is gone, or it would be back.
        REQUIRE(change_at(plan->file, {11, 3}) != nullptr);
        CHECK(change_at(plan->file, {11, 3})->removed);
    }

    TEST_CASE("plan_apply - what hangs below a part that goes along goes along too") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.entities.push_back(own(31, speed(3.0f), under({30})));
        stage shown(all.on, all.on.join(level).tree);
        shown.hang(shown.entry({30}), shown.entry({50, 2}), 0);
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_apply(
          all.request(tree, level, shown.entry({50})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        REQUIRE(plan->renamed.size() == 2);
        CHECK(plan->scene.entities.empty());
        const bool boxFirst = plan->renamed[0].entry == shown.entry({30});
        const prefab_path &box = plan->renamed[boxFirst ? 0 : 1].path;
        const prefab_path &below = plan->renamed[boxFirst ? 1 : 0].path;
        REQUIRE(box.size() == 2);
        REQUIRE(below.size() == 2);
        // In the prefab's file the second part hangs on the first, as it did in the scene.
        prefab_path boxInFile = {};
        boxInFile.ids.push_back(box.ids.back());
        REQUIRE(entity_at(plan->file, below.ids.back()) != nullptr);
        CHECK(entity_at(plan->file, below.ids.back())->place.parent == boxInFile);
        REQUIRE(entity_at(plan->file, box.ids.back()) != nullptr);
        CHECK(entity_at(plan->file, box.ids.back())->place.parent == at({2}));
    }

    TEST_CASE("plan_apply - two new wheel copies keep separate edits and a reference between their parts") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.instances.push_back(copy_of(51, 1, {}, "second"));
        level.changes.push_back(values({50, 2}, set_speed(5.0f)));
        level.changes.push_back(values({51, 2}, set_speed(7.0f)));
        const u32 number = scene::FIRST_REFERENCE_NUMBER + 9;
        level.references.push_back({number, at({50, 2})});
        level.changes.push_back(values(
          {51, 3}, std::format(R"({{"test.entity_holder":{{"set":{{"other":{}}}}}}})", number)
        ));
        stage shown(all.on, all.on.join(level).tree);
        const u32 carEntry = shown.entry({20});
        shown.hang(shown.entry({50}), carEntry, 1);
        shown.hang(shown.entry({51}), carEntry, 2);
        const scene::joined_tree tree = shown.tree();
        const auto plan = scene::detail::plan_apply(all.request(tree, level, carEntry), all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        const prefab_path first = name_after(*plan, shown.entry({50}));
        const prefab_path second = name_after(*plan, shown.entry({51}));
        REQUIRE(first.size() == 2);
        REQUIRE(second.size() == 2);
        CHECK(first != second);
        all.publish(2, plan->file);
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        const u32 firstRim = entry_named(after, below(first, 2));
        const u32 secondRim = entry_named(after, below(second, 2));
        const u32 nut = entry_named(after, below(second, 3));
        REQUIRE(firstRim != NO_ENTRY);
        REQUIRE(secondRim != NO_ENTRY);
        REQUIRE(nut != NO_ENTRY);
        CHECK(all.on.speed_of(after, firstRim) == 5.0f);
        CHECK(all.on.speed_of(after, secondRim) == 7.0f);
        CHECK(all.on.link_of(after, nut) == firstRim);
        CHECK(bytes_of(capture(all.on, after, plan->scene.kind, &plan->scene, {})) == bytes_of(plan->scene));

        // The prefab itself says it: a copy the scene says nothing about shows the same.
        scene::prefab_file other = new_level("other");
        other.instances.push_back(copy_of(70, 2));
        const scene::joined_tree fresh = all.on.join(other).tree;
        const auto there = [&](const prefab_path &copy, u64 part) {
            prefab_path path = at({70});
            path.ids.push_back(copy.ids[1]);
            return entry_named(fresh, below(path, part));
        };
        REQUIRE(there(first, 2) != NO_ENTRY);
        REQUIRE(there(second, 3) != NO_ENTRY);
        CHECK(all.on.speed_of(fresh, there(first, 2)) == 5.0f);
        CHECK(all.on.speed_of(fresh, there(second, 2)) == 7.0f);
        CHECK(all.on.link_of(fresh, there(second, 3)) == there(first, 2));
    }

    TEST_CASE("plan_apply - refuses what is no copy, a missing prefab, and a prefab that would hold itself") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.instances.push_back(copy_of(60, 77));
        stage shown(all.on, all.on.join(level).tree);
        const scene::joined_tree tree = shown.tree();
        CONJURE_CHECK_ERROR(
          scene::detail::plan_apply(all.request(tree, level, shown.entry({30})), all.lookup(), all.on.registry),
          scene::scene_error::NOT_A_PREFAB_INSTANCE
        );
        CONJURE_CHECK_ERROR(
          scene::detail::plan_apply(all.request(tree, level, shown.entry({60})), all.lookup(), all.on.registry),
          scene::scene_error::PREFAB_NOT_LOADED
        );

        // The car hung into a wheel: applied, the wheel's file would hold the car, which holds the wheel.
        shown.hang(shown.entry({20}), shown.entry({50, 2}), 0);
        const scene::joined_tree knot = shown.tree();
        CONJURE_CHECK_ERROR(
          scene::detail::plan_apply(all.request(knot, level, shown.entry({50})), all.lookup(), all.on.registry),
          scene::scene_error::HIERARCHY_CYCLE
        );
    }

    /*=======================================================================*/
    // Revert

    TEST_CASE("plan_revert - what the scene says about a copy goes, and the copy keeps its name") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.instances.at(0).name = "taxi";
        level.entities.push_back(own(31, speed(2.0f), under({20, 11, 2}, 1024)));
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({20, 11, 3}));
        level.changes.push_back(values({50, 2}, set_speed(7.0f)));
        const scene::join_result joined = all.on.join(level);
        const scene::joined_tree fresh = all.on.join(garage()).tree;

        scene::detail::plan_request asked = all.request(joined.tree, level, entry_of(joined.tree, {20}));
        asked.scene.wentWithRemoved = joined.wentWithRemoved;
        auto plan = scene::detail::plan_revert(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == assets::asset_id{});
        CHECK(plan->renamed.empty());
        // The part the scene added below the car goes, the scene's other part stays.
        CHECK(entity_at(plan->scene, id(31)) == nullptr);
        CHECK(entity_at(plan->scene, id(30)) != nullptr);
        // Of the changes only the spare wheel's is left.
        REQUIRE(plan->scene.changes.size() == 1);
        CHECK(plan->scene.changes[0].part == at({50, 2}));
        REQUIRE(plan->scene.instances.size() == 2);
        CHECK(plan->scene.instances[0].guid == id(20));
        CHECK(plan->scene.instances[0].name == "taxi");

        // Joined again, the car is as its prefab gives it: the nut is back, and the rim turns as fast as before.
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        CHECK(find_entry(after, {20, 11, 3}) != NO_ENTRY);
        CHECK(find_entry(after, {31}) == NO_ENTRY);
        const u32 rim = find_entry(after, {20, 11, 2});
        REQUIRE(rim != NO_ENTRY);
        CHECK(all.on.speed_of(after, rim) == all.on.speed_of(fresh, entry_of(fresh, {20, 11, 2})));
        CHECK(all.on.speed_of(after, entry_of(after, {50, 2})) == 7.0f);
    }

    TEST_CASE("plan_revert - a part of the prefab around the copy that hung in it goes home") {
        library all = {};
        fill(all);
        // A hall: its root, the car as its instance 81, and a lamp (82) of its own.
        scene::prefab_file hall = new_prefab("hall");
        hall.entities.push_back(own(80, named("hall")));
        hall.entities.push_back(own(82, speed(1.0f), under({80}, 2048)));
        hall.instances.push_back(copy_of(81, 2, under({80}, 1024), "parked"));
        all.publish(5, hall);
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(90, 5, {}, "hall"));
        // A wheel that the scene put below the rim of the car's wheel, and the scene's own name for the car.
        level.instances.push_back(copy_of(60, 1, under({90, 81, 11, 2}), "extra"));
        const std::string_view renamed = R"({"conjure.scene.name":{"set":{"value":"taxi"}}})";
        level.changes.push_back(values({90, 81}, renamed));
        level.changes.push_back(values({90, 81, 11, 2}, set_speed(9.0f)));
        SUBCASE("the lamp hangs on a part of the car") {
            level.changes.push_back(moved({90, 82}, under({90, 81, 11, 2})));
        }
        SUBCASE("the lamp waits for a part of what the scene added to the car, and that part is not there") {
            level.changes.push_back(moved({90, 82}, under({60, 9})));
        }
        const scene::join_result joined = all.on.join(level);

        scene::detail::plan_request asked = all.request(joined.tree, level, entry_of(joined.tree, {90, 81}));
        asked.scene.wentWithRemoved = joined.wentWithRemoved;
        auto plan = scene::detail::plan_revert(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        // The move is dropped: otherwise the entry would name a place that Revert has just removed.
        CHECK(change_at(plan->scene, {90, 82}) == nullptr);
        // A copy inside a copy has its name in a change: that stays, and nothing else about the car.
        REQUIRE(plan->scene.changes.size() == 1);
        CHECK(plan->scene.changes[0].part == at({90, 81}));
        CHECK(same_json(plan->scene.changes[0].components, renamed));
        REQUIRE(plan->scene.instances.size() == 1);
        CHECK(plan->scene.instances[0].guid == id(90));
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        const u32 lamp = find_entry(after, {90, 82});
        REQUIRE(lamp != NO_ENTRY);
        CHECK(parent_in(all.on, after, lamp) == find_entry(after, {90}));
    }

    TEST_CASE("plan_revert - refuses what is no copy, and a copy whose prefab is missing") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.instances.push_back(copy_of(70, 77, {}, "lost"));
        const scene::join_result joined = all.on.join(level);
        CONJURE_CHECK_ERROR(
          scene::detail::plan_revert(
            all.request(joined.tree, level, entry_of(joined.tree, {30})),
            all.lookup(),
            all.on.registry
          ),
          scene::scene_error::NOT_A_PREFAB_INSTANCE
        );
        CONJURE_CHECK_ERROR(
          scene::detail::plan_revert(
            all.request(joined.tree, level, entry_of(joined.tree, {70})),
            all.lookup(),
            all.on.registry
          ),
          scene::scene_error::PREFAB_NOT_LOADED
        );
    }

    /*=======================================================================*/
    // Taking a part out of its copy

    TEST_CASE("plan_take_out - a part that hangs outside its copy becomes the scene's own") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        const scene::join_result joined = all.on.join(level);
        const f32 turns = all.on.speed_of(joined.tree, entry_of(joined.tree, {20, 11, 2}));
        stage shown(all.on, joined.tree);
        const u32 rim = shown.entry({20, 11, 2});
        shown.hang(rim, shown.entry({30}), 0);
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_take_out(all.request(tree, level, rim), all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        // The rim and the nut below it leave the wheel, each under a new id, and the scene holds their old names.
        REQUIRE(plan->renamed.size() == 2);
        CHECK(plan->renamed[0].owner == NO_ENTRY);
        CHECK(plan->renamed[1].owner == NO_ENTRY);
        const prefab_path rimNow = name_after(*plan, rim);
        const prefab_path nutNow = name_after(*plan, shown.entry({20, 11, 3}));
        // An own part is named by its guid, and neither part changes the guid it has.
        REQUIRE(rimNow.size() == 1);
        REQUIRE(nutNow.size() == 1);
        CHECK(rimNow.ids[0] == all.on.guid_of(joined.tree, entry_of(joined.tree, {20, 11, 2})));
        CHECK(nutNow.ids[0] == all.on.guid_of(joined.tree, entry_of(joined.tree, {20, 11, 3})));
        REQUIRE(plan->rows.size() == 2);
        CHECK(row_from(plan->rows, {20, 11, 2}) == rimNow);
        CHECK(row_from(plan->rows, {20, 11, 3}) == nutNow);
        REQUIRE(entity_at(plan->scene, rimNow.ids[0]) != nullptr);
        CHECK(entity_at(plan->scene, rimNow.ids[0])->place.parent == at({30}));
        REQUIRE(entity_at(plan->scene, nutNow.ids[0]) != nullptr);
        CHECK(entity_at(plan->scene, nutNow.ids[0])->place.parent == rimNow);
        // The car's wheel shows them as removed.
        REQUIRE(change_at(plan->scene, {20, 11, 2}) != nullptr);
        CHECK(change_at(plan->scene, {20, 11, 2})->removed);

        // Joined again, the scene shows what it showed: the rim turns, and the nut still names it.
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        CHECK(after.table.size() == joined.tree.table.size());
        const u32 own = entry_named(after, rimNow);
        REQUIRE(own != NO_ENTRY);
        CHECK(all.on.speed_of(after, own) == turns);
        CHECK(all.on.guid_of(after, own) == rimNow.ids[0]);
        CHECK(parent_in(all.on, after, own) == find_entry(after, {30}));
        const u32 nut = entry_named(after, nutNow);
        REQUIRE(nut != NO_ENTRY);
        CHECK(all.on.link_of(after, nut) == own);
        CHECK(find_entry(after, {20, 11, 2}) == NO_ENTRY);

        SUBCASE("Revert brings the prefab's rim back, and the one that was taken out stays beside it") {
            const scene::join_result held = all.on.join(plan->scene);
            scene::detail::plan_request asked = all.request(held.tree, plan->scene, entry_of(held.tree, {20}));
            asked.scene.wentWithRemoved = held.wentWithRemoved;
            asked.scene.rows = plan->rows;
            auto back = scene::detail::plan_revert(asked, all.lookup(), all.on.registry);
            CONJURE_REQUIRE_OK(back);
            // The car's old names are its names again.
            CHECK(back->rows.empty());
            const scene::joined_tree both = all.on.join(back->scene).tree;
            const u32 again = find_entry(both, {20, 11, 2});
            REQUIRE(again != NO_ENTRY);
            CHECK(find_entry(both, {20, 11, 3}) != NO_ENTRY);
            // The rim that was taken out has its old guid, so the one that came back took the next free one.
            const u32 kept = entry_named(both, rimNow);
            REQUIRE(kept != NO_ENTRY);
            CHECK(all.on.guid_of(both, kept) == rimNow.ids[0]);
            CHECK(all.on.guid_of(both, again) != rimNow.ids[0]);
            CHECK(entry_named(both, nutNow) != NO_ENTRY);
        }
    }

    TEST_CASE("plan_take_out - what waited inside a prefab that leaves waits on by the scene's word") {
        library all = {};
        fill(all);
        // A car whose file hangs the nut of its wheel on a part the wheel does not have.
        scene::prefab_file odd = car();
        odd.changes.push_back(moved({11, 3}, under({11, 9})));
        all.publish(6, odd);
        scene::prefab_file level = new_level();
        level.entities.push_back(own(30, speed(1.0f)));
        level.instances.push_back(copy_of(20, 6, {}, "car"));
        const scene::join_result joined = all.on.join(level);
        REQUIRE(joined.tree.waiting.size() == 1);
        REQUIRE(joined.tree.waiting[0].frame == 1);
        stage shown(all.on, joined.tree);
        const u32 wheelRoot = shown.entry({20, 11});
        shown.hang(wheelRoot, shown.entry({30}), 0);
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_take_out(all.request(tree, level, wheelRoot), all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        const prefab_path wheelNow = name_after(*plan, wheelRoot);
        REQUIRE(wheelNow.size() == 1);
        // The car said where the nut belongs. The wheel is the scene's now, so the scene says it.
        REQUIRE(change_named(plan->scene, below(wheelNow, 3)) != nullptr);
        REQUIRE(change_named(plan->scene, below(wheelNow, 3))->place.has_value());
        CHECK(change_named(plan->scene, below(wheelNow, 3))->place->parent == below(wheelNow, 9));
        const scene::join_result after = all.on.join(plan->scene);
        REQUIRE(after.tree.waiting.size() == 1);
        CHECK(after.tree.waiting[0].place == below(wheelNow, 9));
        CHECK(after.tree.waiting[0].frame == 0);
    }

    TEST_CASE("plan_take_out - a part that is moved inside its copy changes no hands") {
        library all = {};
        fill(all);
        const scene::prefab_file level = garage();
        const scene::join_result joined = all.on.join(level);
        stage shown(all.on, joined.tree);
        const u32 nut = shown.entry({20, 11, 3});
        shown.hang(nut, shown.entry({20, 11}), 0);
        const scene::joined_tree tree = shown.tree();

        auto plan = scene::detail::plan_take_out(all.request(tree, level, nut), all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->renamed.empty());
        CHECK(plan->rows.empty());
        CHECK(plan->scene.instances.empty());
    }

    /*=======================================================================*/
    // Unpack

    TEST_CASE("plan_unpack - the parts become the scene's own, and a prefab inside stays connected") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        // An entry the scene kept for a part the car does not have.
        level.changes.push_back(values({20, 99}, set_speed(4.0f)));
        const scene::join_result joined = all.on.join(level);
        const u32 car = entry_of(joined.tree, {20});

        auto plan = scene::detail::plan_unpack(all.request(joined.tree, level, car), all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        CHECK(plan->prefab == assets::asset_id{});
        // The car's root is a part of the scene, and the wheel is the scene's instance under a new id.
        const u32 wheelRoot = entry_of(joined.tree, {20, 11});
        const prefab_path wheelNow = name_after(*plan, wheelRoot);
        REQUIRE(wheelNow.size() == 1);
        CHECK(wheelNow.ids[0] == all.on.guid_of(joined.tree, wheelRoot));
        CHECK(entity_at(plan->scene, id(20)) != nullptr);
        REQUIRE(plan->scene.instances.size() == 2);
        REQUIRE(instance_at(plan->scene, wheelNow.ids[0]) != nullptr);
        CHECK(instance_at(plan->scene, wheelNow.ids[0])->prefab == asset(1));
        CHECK(instance_at(plan->scene, wheelNow.ids[0])->place.parent == at({20}));
        // What the scene said about the wheel's rim, it says under the new name. No guid has to be listed.
        CHECK(change_at(plan->scene, {20, 11, 2}) == nullptr);
        REQUIRE(change_named(plan->scene, below(wheelNow, 2)) != nullptr);
        CHECK(same_json(change_named(plan->scene, below(wheelNow, 2))->components, set_speed(9.0f)));
        CHECK(plan->scene.guids.empty());
        // The entry that was kept and not applied ends with the copy: what one sees counts.
        CHECK(change_at(plan->scene, {20, 99}) == nullptr);
        // One row for the next Apply on a prefab around them.
        REQUIRE(plan->rows.size() == 1);
        CHECK(plan->rows[0].was == at({20, 11}));
        CHECK(plan->rows[0].now == wheelNow);
        // Who keeps the table learns: the root is no copy, the wheel is one, and its parts are the wheel's.
        REQUIRE(plan->renamed.size() == 4);
        CHECK(plan->renamed[0].entry == car);
        CHECK(plan->renamed[0].path == at({20}));
        CHECK(plan->renamed[0].owner == NO_ENTRY);
        CHECK(plan->renamed[1].entry == wheelRoot);
        CHECK(plan->renamed[1].owner == wheelRoot);
        CHECK(name_after(*plan, entry_of(joined.tree, {20, 11, 2})) == below(wheelNow, 2));
        CHECK(plan->renamed[2].owner == wheelRoot);
        CHECK(plan->renamed[3].owner == wheelRoot);

        // Joined again, every part is there and shows what it showed.
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        CHECK(after.table.size() == joined.tree.table.size());
        const u32 rim = entry_named(after, below(wheelNow, 2));
        REQUIRE(rim != NO_ENTRY);
        CHECK(all.on.speed_of(after, rim) == 9.0f);
        CHECK(all.on.guid_of(after, rim) == all.on.guid_of(joined.tree, entry_of(joined.tree, {20, 11, 2})));
        const u32 nut = entry_named(after, below(wheelNow, 3));
        REQUIRE(nut != NO_ENTRY);
        CHECK(all.on.link_of(after, nut) == rim);
        CHECK(parent_in(all.on, after, entry_named(after, wheelNow)) == find_entry(after, {20}));
    }

    TEST_CASE("plan_unpack - with all that is in it, the copies inside and below are taken apart in the same plan "
      "(#395)") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        // A wheel of the scene's hangs on the wheel in the car. The scene kept an entry for a part neither has.
        level.instances.push_back(copy_of(60, 1, under({20, 11}, 4096), "extra"));
        level.changes.push_back(values({20, 11, 99}, set_speed(4.0f)));
        level.changes.push_back(values({60, 99}, set_speed(4.0f)));
        const scene::join_result joined = all.on.join(level);
        const u32 car = entry_of(joined.tree, {20});
        const u32 wheelRoot = entry_of(joined.tree, {20, 11});
        const u32 rim = entry_of(joined.tree, {20, 11, 2});
        const u32 extra = entry_of(joined.tree, {60});
        const u32 extraRim = entry_of(joined.tree, {60, 2});

        scene::detail::plan_request asked = all.request(joined.tree, level, car);
        asked.recursive = true;
        auto plan = scene::detail::plan_unpack(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        // Only the spare wheel is a copy still. Each part is the scene's own under the guid it has.
        REQUIRE(plan->scene.instances.size() == 1);
        CHECK(plan->scene.instances[0].guid == id(50));
        const core::uuid wheelId = all.on.guid_of(joined.tree, wheelRoot);
        const core::uuid rimId = all.on.guid_of(joined.tree, rim);
        const core::uuid extraRimId = all.on.guid_of(joined.tree, extraRim);
        CHECK(name_after(*plan, wheelRoot) == prefab_path{{wheelId}});
        CHECK(name_after(*plan, rim) == prefab_path{{rimId}});
        CHECK(name_after(*plan, extraRim) == prefab_path{{extraRimId}});
        CHECK(entity_at(plan->scene, id(20)) != nullptr);
        CHECK(entity_at(plan->scene, id(60)) != nullptr);
        CHECK(entity_at(plan->scene, wheelId) != nullptr);
        REQUIRE(entity_at(plan->scene, rimId) != nullptr);
        CHECK(entity_at(plan->scene, rimId)->place.parent == prefab_path{{wheelId}});
        // Nothing is said about a part of a copy any more, also not what was kept for parts that are not there.
        CHECK(plan->scene.changes.empty());
        // A row for each name that was a part's, each leading to its entity directly.
        const auto led_to = [&](const prefab_path &was) {
            for (const scene::old_name &row : plan->rows) {
                if (row.was == was) {
                    return row.now;
                }
            }
            return prefab_path{};
        };
        CHECK(led_to(at({20, 11})) == prefab_path{{wheelId}});
        CHECK(led_to(at({20, 11, 2})) == prefab_path{{rimId}});
        CHECK(led_to(at({60, 2})) == prefab_path{{extraRimId}});
        // Who keeps the table learns of every entry that is no copy, or no part of one, any more: also of the
        // wheel that hangs below, which keeps its name.
        bool toldOfExtra = false;
        for (const scene::detail::renamed_part &part : plan->renamed) {
            CHECK(part.owner == NO_ENTRY);
            toldOfExtra = toldOfExtra || (part.entry == extra && part.path == at({60}));
        }
        CHECK(toldOfExtra);
        CHECK(plan->renamed.size() == 7);                  // the car, and three of each wheel

        // Joined again, every part is there and shows what it showed.
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        CHECK(after.table.size() == joined.tree.table.size());
        const u32 rimNow = entry_named(after, prefab_path{{rimId}});
        REQUIRE(rimNow != NO_ENTRY);
        CHECK(all.on.speed_of(after, rimNow) == 9.0f);
        CHECK(parent_in(all.on, after, rimNow) == entry_named(after, prefab_path{{wheelId}}));
    }

    TEST_CASE("plan_unpack - several copies are taken apart in one plan, as one after another (#395)") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        // A third wheel hangs on the spare's rim. The scene says something about a rim of each.
        level.instances.push_back(copy_of(60, 1, under({50, 2}, 4096), "extra"));
        level.changes.push_back(values({50, 2}, set_speed(9.0f)));
        level.changes.push_back(values({60, 2}, set_speed(7.0f)));
        level.changes.push_back(values({20, 11, 2}, set_speed(5.0f)));
        // Entries the scene kept for parts that no wheel has.
        level.changes.push_back(values({50, 99}, set_speed(4.0f)));
        level.changes.push_back(values({20, 11, 99}, set_speed(4.0f)));
        const scene::join_result joined = all.on.join(level);
        const std::vector<prefab_path> copies = {at({50}), at({60}), at({20, 11})};
        const std::vector<u32> more = {entry_named(joined.tree, copies[1]), entry_named(joined.tree, copies[2])};

        scene::detail::plan_request asked = all.request(joined.tree, level, entry_named(joined.tree, copies[0]));
        asked.parts = more;
        auto plan = scene::detail::plan_unpack(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        // The car is the only copy that is left, and the wheel in it is no copy by the scene's word.
        REQUIRE(plan->scene.instances.size() == 1);
        CHECK(plan->scene.instances[0].guid == id(20));
        REQUIRE(change_at(plan->scene, {20, 11}) != nullptr);
        REQUIRE(change_at(plan->scene, {20, 11})->prefab.has_value());
        CHECK(*change_at(plan->scene, {20, 11})->prefab == assets::asset_id{});
        CHECK(plan->scene.changes.size() == 1);
        CHECK(plan->renamed.size() == 9);                  // three roots, and two parts of each

        // One after another, each against the text the one before left.
        scene::prefab_file text = level;
        std::vector<scene::old_name> rows = {};
        for (const prefab_path &copy : copies) {
            const scene::join_result now = all.on.join(text);
            scene::detail::plan_request one = all.request(now.tree, text, entry_named(now.tree, copy));
            one.scene.rows = rows;
            auto step = scene::detail::plan_unpack(one, all.lookup(), all.on.registry);
            CONJURE_REQUIRE_OK(step);
            text = std::move(step->scene);
            rows = std::move(step->rows);
        }
        const auto written = scene::write_prefab_file(plan->scene);
        const auto stepwise = scene::write_prefab_file(text);
        CONJURE_REQUIRE_OK(written);
        CONJURE_REQUIRE_OK(stepwise);
        CHECK(written.value() == stepwise.value());

        // Joined again, every part is there, has its guid, and shows what it showed.
        const scene::joined_tree after = all.on.join(plan->scene).tree;
        REQUIRE(after.table.size() == joined.tree.table.size());
        for (const prefab_path &rim : {at({50, 2}), at({60, 2}), at({20, 11, 2})}) {
            const u32 was = entry_named(joined.tree, rim);
            const u32 now = entry_named(after, name_after(*plan, was));
            REQUIRE(now != NO_ENTRY);
            CHECK(all.on.speed_of(after, now) == all.on.speed_of(joined.tree, was));
            CHECK(all.on.guid_of(after, now) == all.on.guid_of(joined.tree, was));
        }
    }

    TEST_CASE("plan_unpack - a copy in a prefab's file becomes the prefab's own, and rows lead who names its parts "
      "(#395)") {
        library all = {};
        fill(all);
        // A level around the car says something about the rim of the wheel in it.
        scene::prefab_file level = garage();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        const scene::joined_tree before = all.on.join(level).tree;
        const core::uuid rimGuid = all.on.guid_of(before, entry_of(before, {20, 11, 2}));

        const scene::prefab_file old = car();
        const scene::join_result joined = all.on.join(old);
        scene::detail::plan_request asked = all.request(joined.tree, old, entry_of(joined.tree, {11}));
        asked.scene.kind = scene::prefab_file_kind::PREFAB;
        auto plan = scene::detail::plan_unpack(asked, all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        const scene::prefab_file &made = plan->scene;
        CHECK(made.kind == scene::prefab_file_kind::PREFAB);
        CHECK(made.instances.empty());
        CHECK(made.changes.empty());
        CHECK(made.guids.empty());
        REQUIRE(made.entities.size() == 4);
        CHECK(made.entities[0].guid == id(10));            // the car's root is the first, as before
        // The wheel's root keeps the id its copy had, and its parts get names of their own, each with a row.
        CHECK(entity_at(made, id(11)) != nullptr);
        const prefab_path rimNow = name_after(*plan, entry_of(joined.tree, {11, 2}));
        const prefab_path nutNow = name_after(*plan, entry_of(joined.tree, {11, 3}));
        REQUIRE(rimNow.size() == 1);
        REQUIRE(nutNow.size() == 1);
        REQUIRE(made.oldIds.size() == 2);
        CHECK(row_from(made.oldIds, {11, 2}) == rimNow);
        CHECK(row_from(made.oldIds, {11, 3}) == nutNow);
        REQUIRE(entity_at(made, rimNow.ids[0]) != nullptr);
        CHECK(entity_at(made, rimNow.ids[0])->place.parent == at({11}));

        // Written and read, the file shows what the car showed.
        const auto written = scene::write_prefab_file(made);
        CONJURE_REQUIRE_OK(written);
        const auto parsed = core::json::document::parse(written.value());
        CONJURE_REQUIRE_OK(parsed);
        const auto read = scene::read_prefab_file(parsed.value().root(), "car");
        CONJURE_REQUIRE_OK(read);
        const scene::joined_tree again = all.on.join(read.value()).tree;
        REQUIRE(again.table.size() == joined.tree.table.size());
        CHECK(all.on.speed_of(again, entry_named(again, rimNow)) == 2.0f);

        // The level is led to the rim: it has the speed the level gave it, and the guid it had.
        all.publish(2, read.value());
        all.rebuild();
        const scene::join_result led = all.on.join(level);
        CHECK(led.led);
        CHECK(led.unapplied.empty());
        const u32 rim = entry_named(led.tree, prefab_path{{id(20), rimNow.ids[0]}});
        REQUIRE(rim != NO_ENTRY);
        CHECK(all.on.speed_of(led.tree, rim) == 9.0f);
        CHECK(all.on.guid_of(led.tree, rim) == rimGuid);
        CHECK(led.tree.table.size() == before.table.size());
    }

    TEST_CASE("unpack_in_file - the copies a file names are taken apart in its text (#395)") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        // A row the file holds from before: the name the spare wheel's rim had as a part of the level.
        level.oldIds.push_back({at({77}), at({50, 2})});
        const scene::joined_tree before = all.on.join(level).tree;
        const core::uuid rimGuid = all.on.guid_of(before, entry_of(before, {50, 2}));
        const std::vector<prefab_path> copies = {at({50}), at({20, 11})};
        const auto made = scene::unpack_in_file(level, copies, all.lookup(), all.trees(), all.on.registry);
        CONJURE_REQUIRE_OK(made);
        // The rim was the level's own part 77 once, and is the same entity as a part of the copy. Taken apart, it
        // has its first name again: the row that led from it is gone, and one leads back to it.
        CHECK(rimGuid == id(77));
        CHECK(entity_at(*made, id(77)) != nullptr);
        CHECK(row_from(made->oldIds, {77}).ids.empty());
        CHECK(row_from(made->oldIds, {50, 2}) == at({77}));

        // A row about a copy that stays as it is, is kept: the nut of the car's wheel was the level's part 78.
        level.oldIds.push_back({at({78}), at({20, 11, 3})});
        const std::vector<prefab_path> spare = {at({50})};
        const auto one = scene::unpack_in_file(level, spare, all.lookup(), all.trees(), all.on.registry);
        CONJURE_REQUIRE_OK(one);
        CHECK(row_from(one->oldIds, {78}) == at({20, 11, 3}));
        REQUIRE(made->instances.size() == 1);
        CHECK(made->instances[0].guid == id(20));
        CHECK(made->name == level.name);
        CHECK(entity_at(*made, id(50)) != nullptr);
        REQUIRE(change_at(*made, {20, 11}) != nullptr);
        REQUIRE(change_at(*made, {20, 11})->prefab.has_value());
        CHECK(*change_at(*made, {20, 11})->prefab == assets::asset_id{});
        CHECK(all.on.join(*made).tree.table.size() == before.table.size());

        // No copy is asked for: the text as it is.
        const auto same = scene::unpack_in_file(level, {}, all.lookup(), all.trees(), all.on.registry);
        CONJURE_REQUIRE_OK(same);
        CHECK(scene::write_prefab_file(*same).value() == scene::write_prefab_file(level).value());

        // A part that is no copy, a name the file does not show, and a file from before.
        for (const prefab_path &wrong : {at({30}), at({77}), at({20, 11, 2})}) {
            const std::vector<prefab_path> asked = {at({50}), wrong};
            CONJURE_CHECK_ERROR(
              scene::unpack_in_file(level, asked, all.lookup(), all.trees(), all.on.registry),
              scene::scene_error::NOT_A_PREFAB_INSTANCE
            );
        }
        scene::prefab_file older = level;
        older.version = 1;
        CONJURE_CHECK_ERROR(
          scene::unpack_in_file(older, copies, all.lookup(), all.trees(), all.on.registry),
          scene::scene_error::BAD_FORMAT
        );
    }

    TEST_CASE("plan_unpack - a copy inside another copy stays that copy's part, and the scene says it is no copy") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        // An entry the scene kept for a part the wheel does not have.
        level.changes.push_back(values({20, 11, 99}, set_speed(4.0f)));
        const scene::join_result joined = all.on.join(level);
        const u32 wheelRoot = entry_of(joined.tree, {20, 11});
        const f32 turns = all.on.speed_of(joined.tree, entry_of(joined.tree, {20, 11, 2}));

        auto plan =
          scene::detail::plan_unpack(all.request(joined.tree, level, wheelRoot), all.lookup(), all.on.registry);
        CONJURE_REQUIRE_OK(plan);
        // The wheel's root is still the car's part 11, and no instance any more by the scene's word.
        REQUIRE(change_at(plan->scene, {20, 11}) != nullptr);
        REQUIRE(change_at(plan->scene, {20, 11})->prefab.has_value());
        CHECK(*change_at(plan->scene, {20, 11})->prefab == assets::asset_id{});
        // The entry that was kept and not applied ends with the copy: what one sees counts.
        CHECK(change_at(plan->scene, {20, 11, 99}) == nullptr);
        // Rim and nut are the scene's own parts.
        const prefab_path rimNow = name_after(*plan, entry_of(joined.tree, {20, 11, 2}));
        const prefab_path nutNow = name_after(*plan, entry_of(joined.tree, {20, 11, 3}));
        REQUIRE(rimNow.size() == 1);
        REQUIRE(nutNow.size() == 1);
        REQUIRE(entity_at(plan->scene, rimNow.ids[0]) != nullptr);
        CHECK(entity_at(plan->scene, rimNow.ids[0])->place.parent == at({20, 11}));
        REQUIRE(entity_at(plan->scene, nutNow.ids[0]) != nullptr);
        CHECK(entity_at(plan->scene, nutNow.ids[0])->place.parent == rimNow);
        REQUIRE(plan->rows.size() == 2);
        CHECK(row_from(plan->rows, {20, 11, 2}) == rimNow);
        CHECK(row_from(plan->rows, {20, 11, 3}) == nutNow);
        REQUIRE(plan->renamed.size() == 3);
        CHECK(name_after(*plan, wheelRoot) == at({20, 11}));

        const scene::joined_tree after = all.on.join(plan->scene).tree;
        CHECK(after.table.size() == joined.tree.table.size());
        const u32 rim = entry_named(after, rimNow);
        REQUIRE(rim != NO_ENTRY);
        CHECK(all.on.speed_of(after, rim) == turns);
        CHECK(all.on.guid_of(after, rim) == all.on.guid_of(joined.tree, entry_of(joined.tree, {20, 11, 2})));
        CHECK(parent_in(all.on, after, rim) == find_entry(after, {20, 11}));
        const u32 nut = entry_named(after, nutNow);
        REQUIRE(nut != NO_ENTRY);
        CHECK(all.on.link_of(after, nut) == rim);
        CHECK(find_entry(after, {20, 11, 2}) == NO_ENTRY);
    }

    TEST_CASE("plan_unpack - waiting for a place in the copy ends, and goes on inside a prefab that stays connected") {
        library all = {};
        fill(all);
        scene::prefab_file level = garage();
        // Two parts of the scene that wait: one for a part the car does not have, one for a part the car's wheel
        // does not have.
        level.entities.push_back(own(31, speed(3.0f), under({20, 99})));
        level.entities.push_back(own(32, speed(4.0f), under({20, 11, 9})));
        const scene::join_result joined = all.on.join(level);
        const u32 first = entry_of(joined.tree, {31});
        REQUIRE(joined.tree.waiting.size() == 2);
        const u32 wheelRoot = entry_of(joined.tree, {20, 11});

        auto plan = scene::detail::plan_unpack(
          all.request(joined.tree, level, entry_of(joined.tree, {20})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        const prefab_path wheelNow = name_after(*plan, wheelRoot);
        REQUIRE(wheelNow.size() == 1);
        // The first is at home where one sees it. The second waits on, for the same part under the wheel's new name.
        CHECK(plan->stoppedWaiting == std::vector<u32>{first});
        REQUIRE(entity_at(plan->scene, id(31)) != nullptr);
        const prefab_path seen = joined.tree.table[parent_in(all.on, joined.tree, first)].path;
        CHECK(entity_at(plan->scene, id(31))->place.parent == seen);
        REQUIRE(entity_at(plan->scene, id(32)) != nullptr);
        CHECK(entity_at(plan->scene, id(32))->place.parent == below(wheelNow, 9));
        const scene::join_result after = all.on.join(plan->scene);
        REQUIRE(after.tree.waiting.size() == 1);
        CHECK(after.tree.waiting[0].entry == entry_of(after.tree, {32}));
        CHECK(after.tree.waiting[0].place == below(wheelNow, 9));
    }

    TEST_CASE("plan_unpack - a part does not wait for a place that the scene removes itself from then on") {
        library all = {};
        fill(all);
        // A car whose file removes the nut of its wheel.
        scene::prefab_file bare = car();
        bare.changes.push_back(removed({11, 3}));
        all.publish(6, bare);
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(20, 6, {}, "car"));
        // A part of the scene that waits for that nut.
        level.entities.push_back(own(31, speed(3.0f), under({20, 11, 3})));
        const scene::join_result joined = all.on.join(level);
        const u32 waits = entry_of(joined.tree, {31});
        REQUIRE(joined.tree.waiting.size() == 1);
        const prefab_path seen = joined.tree.table[parent_in(all.on, joined.tree, waits)].path;

        auto plan = scene::detail::plan_unpack(
          all.request(joined.tree, level, entry_of(joined.tree, {20})),
          all.lookup(),
          all.on.registry
        );
        CONJURE_REQUIRE_OK(plan);
        const prefab_path wheelNow = name_after(*plan, entry_of(joined.tree, {20, 11}));
        REQUIRE(wheelNow.size() == 1);
        // The car's removal is the scene's now, so the part would go with the nut: it stays where one sees it.
        REQUIRE(change_named(plan->scene, below(wheelNow, 3)) != nullptr);
        CHECK(change_named(plan->scene, below(wheelNow, 3))->removed);
        CHECK(plan->stoppedWaiting == std::vector<u32>{waits});
        const prefab_path now = CONJURE_REQUIRE_NOT_NULL(entity_at(plan->scene, id(31))).place.parent;
        CHECK(now == (seen.starts_with(at({20, 11})) ? joined_name(wheelNow, seen, 2) : seen));
        const scene::join_result after = all.on.join(plan->scene);
        CHECK(find_entry(after.tree, {31}) != NO_ENTRY);
        CHECK(after.tree.waiting.empty());
    }

    TEST_CASE("plan_unpack - refused while a prefab is missing and somebody holds changes for it") {
        library all = {};
        fill(all);
        // A carrier: a root, and below it an instance 11 of a prefab that is missing.
        scene::prefab_file carrier = new_prefab("carrier");
        carrier.entities.push_back(own(10));
        carrier.instances.push_back(copy_of(11, 77, under({10}), "load"));
        scene::prefab_file level = new_level();
        level.instances.push_back(copy_of(20, 5, {}, "carrier"));
        level.instances.push_back(copy_of(70, 77, {}, "lost"));
        bool refused = true;
        SUBCASE("nobody changed the missing prefab: allowed") {
            refused = false;
        }
        SUBCASE("the scene holds a change for a part of it") {
            level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        }
        SUBCASE("the scene changes a component of its root") {
            level.changes.push_back(values({20, 11}, set_speed(9.0f)));
        }
        SUBCASE("the copy's own file holds one") {
            carrier.changes.push_back(values({11, 2}, set_speed(9.0f)));
        }
        all.publish(5, carrier);
        const scene::join_result joined = all.on.join(level);

        scene::detail::plan_request asked = all.request(joined.tree, level, entry_of(joined.tree, {20}));
        asked.scene.wentWithRemoved = joined.wentWithRemoved;
        auto plan = scene::detail::plan_unpack(asked, all.lookup(), all.on.registry);
        if (refused) {
            REQUIRE_FALSE(plan.has_value());
            CHECK(plan.get_error().is(scene::scene_error::PREFAB_NOT_LOADED));
        } else {
            CONJURE_REQUIRE_OK(plan);
            const prefab_path loadNow = name_after(*plan, entry_of(joined.tree, {20, 11}));
            REQUIRE(loadNow.size() == 1);
            REQUIRE(plan->scene.instances.size() == 2);
            REQUIRE(instance_at(plan->scene, loadNow.ids[0]) != nullptr);
            CHECK(instance_at(plan->scene, loadNow.ids[0])->prefab == asset(77));
        }

        // A copy whose own prefab is missing is a placeholder: unpacking it would lose its changes.
        CONJURE_CHECK_ERROR(
          scene::detail::plan_unpack(
            all.request(joined.tree, level, entry_of(joined.tree, {70})),
            all.lookup(),
            all.on.registry
          ),
          scene::scene_error::PREFAB_NOT_LOADED
        );
    }
}
