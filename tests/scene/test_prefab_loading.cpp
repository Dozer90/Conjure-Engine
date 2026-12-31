#include "prefab_loading_kit.h"
#include "prefab_test_kit.h"
#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "scene/archive_tools.h"
#include "scene/prefab_join.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

namespace prefab_loading_test {

    /// <summary>
    /// A component that keeps an entity as a number its serializer owns, as a script keeps its entity fields: the
    /// number is rewritten by the rule for references (entity_remap::remap_reference), which differs for what a
    /// file held and for a live copy.
    /// </summary>
    struct kept_number {
        u64 other = 0;
    };
}

CONJURE_COMPONENT(prefab_loading_test::kept_number, "test.kept_number");

// Loading connected prefabs (docs/design/13_scene.md): a version 2 file is cooked as its text, read on the load job
// and joined when it is finalised with the prefabs it names, which are its dependencies. Every case cooks files
// built in memory into the fixture's memory source and loads them through the asset manager.
//
// The ids are the ones of the join's tests: a wheel (root 1) with a rim (2) and a nut (3) below the rim, a car
// (root 10) with the wheel as its instance 11, a garage with the car as its instance 20, a wheel of its own as 50
// and an own part 30. The wheel is the asset 1, the car the asset 2.

namespace {

    using scene::NO_ENTRY;
    using scene_test::scene_fixture;
    using scene_test::test_entity_holder;
    using scene_test::test_speed;
    using namespace prefab_kit;
    using namespace prefab_loading_kit;

    using prefab_loading_test::kept_number;

    core::result<void> write_kept(const void *component, core::json::writer &out) {
        out.begin_object();
        out.key("other");
        out.value(static_cast<const kept_number *>(component)->other);
        out.end_object();
        return core::result<void>::success();
    }

    core::result<void> read_kept(void *component, const core::json::value &in) {
        static_cast<kept_number *>(component)->other = in["other"].as_u64();
        return core::result<void>::success();
    }

    void remap_kept(void *component, const ecs::entity_remap &map) {
        kept_number &kept = *static_cast<kept_number *>(component);
        kept.other = map.remap_reference(ecs::entity::from_u64(kept.other)).to_u64();
    }

    void register_kept_number(scene_fixture &fixture) {
        auto kept = ecs::describe_component<kept_number>();
        kept.serializer.writeJson = &write_kept;
        kept.serializer.readJson = &read_kept;
        kept.serializer.remapEntities = &remap_kept;
        CONJURE_REQUIRE_OK(fixture.registry.register_described(kept));
    }

    /// <summary>
    /// What an importer hands back for 'text' as the file of the asset 'id'.
    /// </summary>
    struct import_desk {
        assets::importer_registry importers = {};
        core::vfs::memory_file_system fs = {};
        assets::sub_asset_table subAssets = {};

        explicit import_desk(scene_fixture &fixture) {
            CONJURE_REQUIRE_OK(scene::register_asset_types(fixture.assets.types(), importers, fixture.registry));
        }

        [[nodiscard]] core::result<assets::import_output> import(
          std::string_view importerId,
          const assets::asset_id &id,
          std::string_view text
        ) {
            const assets::asset_importer &importer = CONJURE_REQUIRE_NOT_NULL(importers.find(importerId));
            const bool isScene = importerId == scene::SCENE_IMPORTER_ID;
            const std::string path = isScene ? "assets/a.scene.json" : "assets/a.prefab.json";
            CONJURE_REQUIRE_OK(fs.write_text_file(path, text));
            const std::vector<std::byte> source = fs.read_file(path).value();
            assets::import_context context(fs, "assets://a", path, source, core::json::value(), "windows", id,
              subAssets, {});
            return importer.import(context);
        }

        [[nodiscard]] core::result<assets::import_output> import(
          const assets::asset_id &id,
          const scene::prefab_file &file
        ) {
            const core::result<std::string> text = scene::write_prefab_file(file);
            CONJURE_REQUIRE_OK(text);
            return import(
              file.kind == scene::prefab_file_kind::SCENE ? scene::SCENE_IMPORTER_ID : scene::PREFAB_IMPORTER_ID,
              id,
              text.value()
            );
        }
    };

    /// <summary>
    /// A prefab written the way files were before version 2, from 'root' in the fixture's scene.
    /// </summary>
    [[nodiscard]] std::string older_text(scene_fixture &fixture, ecs::entity root, std::string_view name) {
        const core::result<scene::prefab_document> older = scene::prefab::build_document(fixture.active(), root, name);
        CONJURE_REQUIRE_OK(older);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(older.value(), out));
        return out.finish();
    }

    [[nodiscard]] u32 entry_called(
      const scene_fixture &fixture,
      const ecs::entity_archive &archive,
      std::string_view name
    ) {
        const ecs::component_id nameId = fixture.registry.id_of<scene::name>();
        for (u32 entry = 0; entry < archive.entity_count(); ++entry) {
            const auto label = scene::detail::read_component<scene::name>(archive, entry, nameId);
            if (label.has_value() && label->value.view() == name) {
                return entry;
            }
        }
        return NO_ENTRY;
    }

    [[nodiscard]] u32 entry_with_guid(
      const scene_fixture &fixture,
      const ecs::entity_archive &archive,
      const core::uuid &guid
    ) {
        const scene::scene_component_ids ids = scene::scene_component_ids::resolve(fixture.registry);
        for (u32 entry = 0; entry < archive.entity_count(); ++entry) {
            if (scene::detail::entry_guid(archive, entry, ids) == guid) {
                return entry;
            }
        }
        return NO_ENTRY;
    }

    [[nodiscard]] u32 entry_at_speed(const scene_fixture &fixture, const ecs::entity_archive &archive, f32 value) {
        const ecs::component_id speedId = fixture.registry.id_of<test_speed>();
        for (u32 entry = 0; entry < archive.entity_count(); ++entry) {
            const auto speed = scene::detail::read_component<test_speed>(archive, entry, speedId);
            if (speed.has_value() && speed->value == value) {
                return entry;
            }
        }
        return NO_ENTRY;
    }

    // The garage: an own part 30 named "box", the car as its instance 20 and a wheel of its own as 50.
    [[nodiscard]] scene::prefab_file garage() {
        scene::prefab_file file = new_level("garage");
        file.entities.push_back(own(30, named("box"), under({}, 1024)));
        file.instances.push_back(copy_of(20, 2, under({}, 2048), "car"));
        file.instances.push_back(copy_of(50, 1, under({}, 3072), "spare"));
        return file;
    }

    // The wheel with its rim at another speed: the file as it is after an edit.
    [[nodiscard]] scene::prefab_file faster_wheel(f32 value) {
        scene::prefab_file file = wheel();
        file.entities[1].components =
          text(std::format(R"({{"conjure.scene.name":{{"value":"rim"}},"test.speed":{{"value":{:.1f}}}}})", value));
        return file;
    }

    [[nodiscard]] std::optional<scene::prefab_link> link_at(
      const scene_fixture &fixture,
      const ecs::entity_archive &archive,
      u32 entry
    ) {
        return scene::detail::read_component<scene::prefab_link>(
          archive,
          entry,
          fixture.registry.id_of<scene::prefab_link>()
        );
    }

    [[nodiscard]] bool marked(const scene_fixture &fixture, const ecs::entity_archive &archive, u32 entry) {
        return archive.entries()[entry].mask.test(fixture.registry.id_of<scene::prefab_instance>());
    }

}

TEST_SUITE("scene/prefab_loading") {

    TEST_CASE("loading - a version 2 prefab is joined with the prefab it holds, and every part is tied") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());

        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        REQUIRE(loaded->state() == assets::asset_state::LOADED);
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        CHECK(made.name == "car");
        CHECK(made.id == asset(2));
        CHECK(made.dependencies == std::vector<assets::asset_id>{asset(1)});
        CHECK_FALSE(made.componentValuesStripped);
        REQUIRE(made.tree != nullptr);
        REQUIRE(made.archive != nullptr);
        CHECK(made.tree->archive == made.archive);
        REQUIRE(made.archive->entity_count() == 4);

        const scene::joined_tree &tree = *made.tree;
        const u32 body = entry_of(tree, {10});
        const u32 front = entry_of(tree, {11});
        const u32 rim = entry_of(tree, {11, 2});
        const u32 nut = entry_of(tree, {11, 3});
        CHECK(body == 0);
        CHECK(made.rootGuid == scene::detail::entry_guid(*made.archive, body, fixture.active().ids()).value());

        // The car's own root has no link. The wheel is a copy the car's file holds itself: it links to itself with
        // the id of the wheel's root. The wheel's parts link to that copy with their ids in the wheel.
        CHECK_FALSE(link_at(fixture, *made.archive, body).has_value());
        CHECK_FALSE(marked(fixture, *made.archive, body));
        CHECK(marked(fixture, *made.archive, front));
        CHECK(link_at(fixture, *made.archive, front) == scene::prefab_link{id(1), ecs::entity::archive_local(front)});
        CHECK(link_at(fixture, *made.archive, rim) == scene::prefab_link{id(2), ecs::entity::archive_local(front)});
        CHECK(link_at(fixture, *made.archive, nut) == scene::prefab_link{id(3), ecs::entity::archive_local(front)});

        // What the wheel's file gives its parts is there, and the nut names the rim of this copy.
        const auto speed = scene::detail::read_component<test_speed>(
          *made.archive, rim, fixture.registry.id_of<test_speed>()
        );
        REQUIRE(speed.has_value());
        CHECK(speed->value == 2.0f);
        const auto holder = scene::detail::read_component<test_entity_holder>(
          *made.archive, nut, fixture.registry.id_of<test_entity_holder>()
        );
        REQUIRE(holder.has_value());
        CHECK(holder->other == ecs::entity::archive_local(rim));
    }

    TEST_CASE("loading - a version 2 scene comes up with every part tied to the copy it belongs to") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        cook(fixture, asset(7), garage());

        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        const scene::scene_asset &document = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>());
        CHECK(document.name == "garage");
        REQUIRE(document.archive != nullptr);
        // The box, the car with its root, its wheel and that wheel's two parts, and the spare wheel with two.
        CHECK(document.archive->entity_count() == 8);
        CHECK(document.roots == std::vector<core::uuid>{id(30), id(20), id(50)});

        open(fixture, asset(7));
        scene::scene &level = fixture.active();
        REQUIRE(level.roots().size() == 3);
        CHECK(name_of(fixture, level.roots()[0].entity) == "box");
        CHECK(name_of(fixture, level.roots()[1].entity) == "car");
        CHECK(name_of(fixture, level.roots()[2].entity) == "spare");

        const ecs::entity box = root_named(fixture, "box");
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity rim = only_child(fixture, front);
        const ecs::entity nut = only_child(fixture, rim);
        const ecs::entity spare = root_named(fixture, "spare");
        const ecs::entity spareRim = only_child(fixture, spare);
        CHECK(name_of(fixture, front) == "front");
        CHECK(name_of(fixture, rim) == "rim");
        CHECK(name_of(fixture, spareRim) == "rim");

        // Each part belongs to the copy whose file holds it: the wheel in the car to the car, its parts to it.
        CHECK(scene::prefab::link_owner(level, box).is_null());
        CHECK(fixture.world.get<scene::prefab_link>(box) == nullptr);
        CHECK(scene::prefab::link_owner(level, body) == body);
        CHECK(scene::prefab::link_owner(level, front) == body);
        CHECK(scene::prefab::link_owner(level, rim) == front);
        CHECK(scene::prefab::link_owner(level, nut) == front);
        CHECK(scene::prefab::link_owner(level, spare) == spare);
        CHECK(scene::prefab::link_owner(level, spareRim) == spare);

        // And is named there by its id in that copy's prefab: the root of a copy the scene holds by its prefab's root.
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(body)).assetGuid == id(10));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(front)).assetGuid == id(11));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(rim)).assetGuid == id(2));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(nut)).assetGuid == id(3));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(spare)).assetGuid == id(1));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(body)).prefab.id() == asset(2));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(front)).prefab.id() == asset(1));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(spare)).prefab.id() == asset(1));

        // An entity field of the wheel names the part of its own copy.
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_entity_holder>(nut)).other == rim);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 2.0f);
    }

    TEST_CASE("loading - a scene opened from its file is joined with the prefabs it names") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<std::string> text = scene::write_prefab_file(garage());
        CONJURE_REQUIRE_OK(text);
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/garage.scene.json", text.value()));

        // Nothing is loaded yet: opening the file loads the car, and the wheel inside it, before it joins.
        CONJURE_REQUIRE_OK(fixture.manager.load_file(fs, "scenes/garage.scene.json"));
        scene::scene &level = fixture.active();
        REQUIRE(level.roots().size() == 3);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity rim = only_child(fixture, front);
        CHECK(scene::prefab::link_owner(level, body) == body);
        CHECK(scene::prefab::link_owner(level, front) == body);
        CHECK(scene::prefab::link_owner(level, rim) == front);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 2.0f);
        CHECK(fixture.assets.state_of(asset(1)) == assets::asset_state::LOADED);
        CHECK(fixture.assets.state_of(asset(2)) == assets::asset_state::LOADED);
    }

    TEST_CASE("loading - a version 2 prefab is spawned part by part, as a prefab written flat is") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());

        const core::result<ecs::entity> spawned = scene::prefab::instantiate(fixture.active(), made);
        CONJURE_REQUIRE_OK(spawned);
        scene::scene &level = fixture.active();
        const ecs::entity body = spawned.value();
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity rim = only_child(fixture, front);
        const ecs::entity nut = only_child(fixture, rim);
        CHECK(name_of(fixture, body) == "car");
        CHECK(name_of(fixture, front) == "front");
        CHECK(name_of(fixture, rim) == "rim");
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 2.0f);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_entity_holder>(nut)).other == rim);

        // The copy is the car's, the wheel inside it is a copy of the wheel, and each part names its place in the
        // file it comes from: what a spawn of a flat car with a flat wheel inside gives.
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(body)).prefab.id() == asset(2));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(front)).prefab.id() == asset(1));
        CHECK(fixture.world.get<scene::prefab_instance>(rim) == nullptr);
        CHECK(scene::prefab::link_owner(level, body) == body);
        CHECK(scene::prefab::link_owner(level, front) == front);
        CHECK(scene::prefab::link_owner(level, rim) == front);
        CHECK(scene::prefab::link_owner(level, nut) == front);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(front)).assetGuid == id(1));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(rim)).assetGuid == id(2));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(nut)).assetGuid == id(3));
    }

    TEST_CASE("loading - a copy that would lie too deep in a scene is a placeholder, and the rest of the scene loads") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(5), tower(20));
        scene::prefab_file file = new_level("deep");
        for (u32 floor = 0; floor < 20; ++floor) {
            file.entities.push_back(own(200 + floor, "{}", floor == 0 ? under({}) : under({200 + floor - 1})));
        }
        file.instances.push_back(copy_of(11, 5, under({219})));
        cook(fixture, asset(7), file);

        testing::log_capture logs = {};
        logs.allow_errors();
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        CHECK(logs.count(core::log_level::ERR) == 1);
        const scene::scene_asset &document = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>());
        // Twenty parts of the scene's own, and one entry that stands for the tower.
        REQUIRE(document.archive->entity_count() == 21);
        CHECK(marked(fixture, *document.archive, 20));
        CHECK_FALSE(link_at(fixture, *document.archive, 20).has_value());
        CHECK(fixture.assets.state_of(asset(5)) == assets::asset_state::LOADED);
    }

    TEST_CASE("loading - a level with 300,000 parts in 10,000 copies loads") {
        // The limit of 250,000 parts is a prefab's, never a scene's.
        constexpr u32 COPIES = 10000;
        constexpr u32 PARTS = 30;
        REQUIRE(COPIES * PARTS > scene::MAX_PREFAB_PARTS);
        scene_fixture fixture = {};
        register_types(fixture);
        scene::prefab_file crate = new_prefab("crate");
        crate.entities.push_back(own(1));
        for (u32 part = 1; part < PARTS; ++part) {
            crate.entities.push_back(own(100 + part, "{}", under({1}, part)));
        }
        cook(fixture, asset(5), crate);
        scene::prefab_file file = new_level("crowd");
        for (u32 copy = 0; copy < COPIES; ++copy) {
            file.instances.push_back(copy_of(1000 + copy, 5, under({}, copy)));
        }
        cook(fixture, asset(7), file);

        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        const scene::scene_asset &document = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>());
        REQUIRE(document.archive->entity_count() == COPIES * PARTS);
        CHECK(document.roots.size() == COPIES);
        // The last part of the last copy is tied to that copy.
        const u32 last = COPIES * PARTS - 1;
        const std::optional<scene::prefab_link> link = link_at(fixture, *document.archive, last);
        REQUIRE(link.has_value());
        CHECK(link->owner == ecs::entity::archive_local(last - (PARTS - 1)));
    }

    TEST_CASE("loading - what a scene says about a part of a copy is there when it has loaded") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file level = garage();
        level.changes.push_back(values({20, 11, 2}, set_speed(9.0f)));
        level.changes.push_back(removed({50, 3}));
        cook(fixture, asset(7), level);

        open(fixture, asset(7));
        const ecs::entity rim = only_child(fixture, only_child(fixture, root_named(fixture, "car")));
        const ecs::entity spareRim = only_child(fixture, root_named(fixture, "spare"));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 9.0f);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(spareRim)).value == 2.0f);
        CHECK(fixture.active().tree().children_of(spareRim).empty());
    }

    TEST_CASE("loading - a duplicate of a copy keeps what waits in it") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        // The car's own cap is to hang on a hub, which the car's wheel does not have: it waits on the wheel.
        scene::prefab_file waitingCar = car();
        waitingCar.entities.push_back(own(13, named("cap"), under({11, 41})));
        cook(fixture, asset(2), waitingCar);
        scene::prefab_file file = new_level("level");
        file.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        cook(fixture, asset(7), file);

        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        REQUIRE(made.tree != nullptr);
        REQUIRE(made.tree->waiting.size() == 1);
        CHECK(made.tree->waiting[0].entry == entry_of(*made.tree, {13}));
        CHECK(made.tree->waiting[0].place == at({11, 41}));

        open(fixture, asset(7));
        scene::scene &level = fixture.active();
        const ecs::entity body = root_named(fixture, "car");
        REQUIRE_FALSE(body.is_null());
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity cap = child_named(fixture, front, "cap");
        REQUIRE_FALSE(cap.is_null());
        CHECK(scene::prefab::link_owner(level, cap) == body);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(cap)).assetGuid == id(13));

        SUBCASE("the whole car") {
            // The car's file says where the cap wants to be. The duplicate's cap is still part 13 of a copy of that
            // car, so it waits as the original's does, and both go home when a wheel with a hub comes.
            const core::result<ecs::entity> copied = level.duplicate_subtree(body);
            CONJURE_REQUIRE_OK(copied);
            const ecs::entity twin = copied.value();
            REQUIRE(twin != body);
            const ecs::entity twinFront = only_child(fixture, twin);
            const ecs::entity twinCap = child_named(fixture, twinFront, "cap");
            const ecs::entity twinRim = child_named(fixture, twinFront, "rim");
            REQUIRE_FALSE(twinCap.is_null());
            REQUIRE_FALSE(twinRim.is_null());
            CHECK(twinCap != cap);
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_instance>(twin)).prefab.id() == asset(2));
            CHECK(scene::prefab::link_owner(level, twin) == twin);
            CHECK(scene::prefab::link_owner(level, twinCap) == twin);
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(twinCap)).assetGuid == id(13));
            // The wheel inside is the duplicate's part 11, and the rim is that wheel's.
            CHECK(scene::prefab::link_owner(level, twinFront) == twin);
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(twinFront)).assetGuid == id(11));
            CHECK(scene::prefab::link_owner(level, twinRim) == twinFront);
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(twinRim)).assetGuid == id(2));
            // The original is as it was.
            CHECK(scene::prefab::link_owner(level, cap) == body);
            CHECK(level.tree().parent_of(cap) == front);
        }

        SUBCASE("only the wheel") {
            // The cap is the car's, and the car is not copied: beside the wheel's duplicate it is a part of the level
            // where one sees it, and waits for nothing. The rim is the wheel's, and stays so.
            const core::result<ecs::entity> copied = level.duplicate_subtree(front);
            CONJURE_REQUIRE_OK(copied);
            const ecs::entity twinWheel = copied.value();
            const ecs::entity twinCap = child_named(fixture, twinWheel, "cap");
            const ecs::entity twinRim = child_named(fixture, twinWheel, "rim");
            REQUIRE_FALSE(twinCap.is_null());
            REQUIRE_FALSE(twinRim.is_null());
            CHECK(fixture.world.get<scene::prefab_link>(twinCap) == nullptr);
            CHECK(scene::prefab::link_owner(level, twinCap).is_null());
            CHECK(scene::prefab::link_owner(level, twinRim) == twinWheel);
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::prefab_link>(twinRim)).assetGuid == id(2));
            CHECK(scene::prefab::link_owner(level, cap) == body);
        }
    }

    TEST_CASE("loading - a copy whose prefab is missing is a placeholder, and the rest of the scene loads") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(7), garage());         // the car, asset 2, is not there

        testing::log_capture logs = {};
        logs.allow_errors();
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        REQUIRE(loaded->state() == assets::asset_state::LOADED);
        const scene::scene_asset &document = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>());
        // The box, one entry that stands for the car, and the spare wheel with its two parts.
        CHECK(document.archive->entity_count() == 5);
        CHECK(document.roots == std::vector<core::uuid>{id(30), id(20), id(50)});
        // One warning for the file, in the words of the loader, and none beside it.
        CHECK(logs.contains(core::log_level::WARN, "missing or failed to load"));
        CHECK(logs.count(core::log_level::WARN) == 1);

        const scene::scene_component_ids &ids = fixture.active().ids();
        u32 stand = NO_ENTRY;
        for (u32 entry = 0; entry < document.archive->entity_count(); ++entry) {
            if (scene::detail::entry_guid(*document.archive, entry, ids) == id(20)) {
                stand = entry;
            }
        }
        REQUIRE(stand != NO_ENTRY);
        CHECK_FALSE(link_at(fixture, *document.archive, stand).has_value());
    }

    TEST_CASE("loading - a prefab from before version 2 is held by a version 2 file with its parts as they are") {
        scene_fixture fixture = {};
        register_types(fixture);
        scene::scene &target = fixture.active();

        // An older wheel, written the way files were before version 2.
        const ecs::entity hub = fixture.create("hub");
        const ecs::entity spoke = fixture.create("spoke", hub);
        CONJURE_REQUIRE_OK(fixture.world.add<test_speed>(spoke, test_speed{6.0f}));
        const core::result<scene::prefab_document> older = scene::prefab::build_document(target, hub, "older");
        CONJURE_REQUIRE_OK(older);
        const core::uuid hubId = target.guid_of(hub).value();
        const core::uuid spokeId = target.guid_of(spoke).value();
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(older.value(), out));
        cook_text(fixture, asset(1), assets::asset_type_traits<scene::prefab_asset>::id(), out.finish(), {});
        CONJURE_REQUIRE_OK(target.destroy_now(hub));
        cook(fixture, asset(2), car());

        // The older file is published with a table that names every part by its guid, and with its archive as it was.
        const core::result<assets::asset_handle> wheelHandle = fixture.assets.load_blocking(asset(1));
        CONJURE_REQUIRE_OK(wheelHandle);
        const scene::prefab_asset &plain = CONJURE_REQUIRE_NOT_NULL(wheelHandle->get<scene::prefab_asset>());
        REQUIRE(plain.tree != nullptr);
        CHECK(plain.tree->archive == plain.archive);
        REQUIRE(plain.tree->table.size() == 2);
        CHECK(plain.tree->table[0].path.ids == std::vector<core::uuid>{hubId});
        CHECK(plain.tree->table[1].path.ids == std::vector<core::uuid>{spokeId});
        CHECK(plain.tree->table[0].owner == NO_ENTRY);
        CHECK_FALSE(link_at(fixture, *plain.archive, 0).has_value());

        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        REQUIRE(made.tree != nullptr);
        REQUIRE(made.archive->entity_count() == 3);
        prefab_path inside = at({11});
        inside.ids.push_back(spokeId);
        u32 front = NO_ENTRY;
        u32 part = NO_ENTRY;
        for (u32 entry = 0; entry < made.tree->table.size(); ++entry) {
            if (made.tree->table[entry].path == at({11})) {
                front = entry;
            } else if (made.tree->table[entry].path == inside) {
                part = entry;
            }
        }
        REQUIRE(front != NO_ENTRY);
        REQUIRE(part != NO_ENTRY);
        CHECK(link_at(fixture, *made.archive, front) == scene::prefab_link{hubId, ecs::entity::archive_local(front)});
        CHECK(link_at(fixture, *made.archive, part) == scene::prefab_link{spokeId, ecs::entity::archive_local(front)});
        const auto speed = scene::detail::read_component<test_speed>(
          *made.archive, part, fixture.registry.id_of<test_speed>()
        );
        REQUIRE(speed.has_value());
        CHECK(speed->value == 6.0f);
    }

    TEST_CASE("loading - a level that holds only the car finds the wheel inside it, and follows its old names") {
        scene_fixture fixture = {};
        register_types(fixture);
        // The wheel's rim was the part 6 once, and the wheel's file says so.
        scene::prefab_file renamed = wheel();
        renamed.oldIds.push_back({at({6}), at({2})});
        cook(fixture, asset(1), renamed);
        cook(fixture, asset(2), car());
        // The level names the car and nothing else. What it says about the rim, it says under the rim's old name.
        scene::prefab_file file = new_level("level");
        file.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        file.entities.push_back(own(31, link(FIRST), under({}, 2048)));
        file.references.push_back({FIRST, at({20, 11, 6})});
        file.changes.push_back(values({20, 11, 6}, set_speed(9.0f)));
        cook(fixture, asset(7), file);
        // The same level with a wheel of its own beside the car, so that it names the wheel itself.
        scene::prefab_file both = file;
        both.name = "both";
        both.instances.push_back(copy_of(50, 1, under({}, 3072), "spare"));
        cook(fixture, asset(8), both);
        const ecs::component_id holderId = fixture.registry.id_of<test_entity_holder>();
        const scene::scene_component_ids ids = scene::scene_component_ids::resolve(fixture.registry);

        testing::log_capture logs = {};
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        // The wheel is loaded, so nothing is missing.
        CHECK(logs.count(core::log_level::WARN) == 0);
        const scene::scene_asset &document = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>());
        // The car's root, the wheel's root, rim, and nut, and the level's own part.
        REQUIRE(document.archive->entity_count() == 5);
        const u32 rim = entry_at_speed(fixture, *document.archive, 9.0f);
        REQUIRE(rim != NO_ENTRY);
        const u32 pointer = entry_with_guid(fixture, *document.archive, id(31));
        REQUIRE(pointer != NO_ENTRY);
        const auto holds = scene::detail::read_component<test_entity_holder>(*document.archive, pointer, holderId);
        REQUIRE(holds.has_value());
        CHECK(holds->other == ecs::entity::archive_local(rim));

        // The rim's guid comes from its first name, whichever file asks for the wheel.
        const core::result<assets::asset_handle> second = fixture.assets.load_blocking(asset(8));
        CONJURE_REQUIRE_OK(second);
        const scene::scene_asset &other = CONJURE_REQUIRE_NOT_NULL(second->get<scene::scene_asset>());
        const u32 otherRim = entry_at_speed(fixture, *other.archive, 9.0f);
        REQUIRE(otherRim != NO_ENTRY);
        const std::optional<core::uuid> guid = scene::detail::entry_guid(*document.archive, rim, ids);
        REQUIRE(guid.has_value());
        CHECK(guid == scene::detail::entry_guid(*other.archive, otherRim, ids));

        // A prefab with the car in it reaches the wheel the same way.
        scene::prefab_file hall = new_prefab("hall");
        hall.entities.push_back(own(60, named("hall")));
        hall.instances.push_back(copy_of(20, 2, under({60}), "car"));
        hall.changes.push_back(values({20, 11, 6}, set_speed(7.0f)));
        cook(fixture, asset(9), hall);
        const core::result<assets::asset_handle> third = fixture.assets.load_blocking(asset(9));
        CONJURE_REQUIRE_OK(third);
        CHECK(logs.count(core::log_level::WARN) == 0);
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(third->get<scene::prefab_asset>());
        REQUIRE(made.tree != nullptr);
        CHECK(entry_at_speed(fixture, *made.archive, 7.0f) == entry_of(*made.tree, {20, 11, 2}));

        // And a level that holds only that prefab finds the wheel two prefabs down.
        scene::prefab_file town = new_level("town");
        town.instances.push_back(copy_of(70, 9, under({}, 1024), "hall"));
        town.changes.push_back(values({70, 20, 11, 6}, set_speed(5.0f)));
        cook(fixture, asset(10), town);
        const core::result<assets::asset_handle> fourth = fixture.assets.load_blocking(asset(10));
        CONJURE_REQUIRE_OK(fourth);
        CHECK(logs.count(core::log_level::WARN) == 0);
        const scene::scene_asset &wide = CONJURE_REQUIRE_NOT_NULL(fourth->get<scene::scene_asset>());
        REQUIRE(wide.archive->entity_count() == 5);
        CHECK(entry_at_speed(fixture, *wide.archive, 5.0f) != NO_ENTRY);
        CHECK(entry_at_speed(fixture, *wide.archive, 7.0f) == NO_ENTRY);
    }

    TEST_CASE("loading - what a version 2 file is joined to is still what a file held") {
        scene_fixture fixture = {};
        register_types(fixture);
        register_kept_number(fixture);
        scene::scene &target = fixture.active();
        // An older prefab whose part holds the number of an entity that lived in the session that saved it.
        const ecs::entity stale = ecs::entity{5, 1};
        const ecs::entity old = fixture.create("old");
        const std::string plain = older_text(fixture, old, "older");
        CONJURE_REQUIRE_OK(target.destroy_now(old));
        const core::json::document parsed = text(plain);
        const core::json::value first = parsed.root()["archive"]["entities"][0];
        REQUIRE(first["components"].is_object());
        core::json::document components = core::json::document::from_value(first["components"]);
        components.set("test.kept_number", text(std::format(R"({{"other":{}}})", stale.to_u64())));
        core::json::document part = core::json::document::from_value(first);
        part.set("components", components);
        core::json::document parts = core::json::document::array();
        parts.push_back(part);
        core::json::document archive = core::json::document::from_value(parsed.root()["archive"]);
        archive.set("entities", parts);
        core::json::document whole = core::json::document::from_value(parsed.root());
        whole.set("archive", archive);
        cook_text(fixture, asset(1), assets::asset_type_traits<scene::prefab_asset>::id(), whole.to_string(), {});
        cook(fixture, asset(2), car());
        scene::prefab_file file = new_level("level");
        file.instances.push_back(copy_of(20, 1, under({}, 1024), "copy"));
        cook(fixture, asset(7), file);

        const core::result<assets::asset_handle> body = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(body);
        CHECK(CONJURE_REQUIRE_NOT_NULL(body->get<scene::prefab_asset>()).archive->source() ==
              ecs::archive_source::PERSISTED);
        const core::result<assets::asset_handle> level = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(level);
        CHECK(CONJURE_REQUIRE_NOT_NULL(level->get<scene::scene_asset>()).archive->source() ==
              ecs::archive_source::PERSISTED);

        // Entities that make the stale number name something alive, were it kept.
        for (u32 count = 0; count < 8; ++count) {
            static_cast<void>(fixture.create("filler"));
        }
        open(fixture, asset(7));
        const ecs::entity copy = root_named(fixture, "copy");
        REQUIRE_FALSE(copy.is_null());
        const kept_number &kept = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<kept_number>(copy));
        CHECK(kept.other == ecs::NULL_ENTITY.to_u64());
    }

    TEST_CASE("loading - a copy that a prefab from before version 2 holds flat is its prefab's copy when it loads") {
        scene_fixture fixture = {};
        register_types(fixture);
        scene::scene &target = fixture.active();
        // An older wheel.
        const ecs::entity hub = fixture.create("hub");
        const ecs::entity spoke = fixture.create("spoke", hub);
        static_cast<void>(spoke);
        cook_text(fixture, asset(1), assets::asset_type_traits<scene::prefab_asset>::id(),
          older_text(fixture, hub, "older wheel"), {});
        CONJURE_REQUIRE_OK(target.destroy_now(hub));
        const core::result<assets::asset_handle> wheelHandle = fixture.assets.load_blocking(asset(1));
        CONJURE_REQUIRE_OK(wheelHandle);

        // An older car with a seat of its own and a copy of that wheel, written flat with its marker.
        const ecs::entity body = fixture.create("body");
        const ecs::entity seat = fixture.create("seat", body);
        scene::instantiate_options below = {};
        below.parent = body;
        CONJURE_REQUIRE_OK(scene::prefab::instantiate(
          target, CONJURE_REQUIRE_NOT_NULL(wheelHandle->get<scene::prefab_asset>()), below
        ));
        static_cast<void>(seat);
        cook_text(fixture, asset(2), assets::asset_type_traits<scene::prefab_asset>::id(),
          older_text(fixture, body, "older car"), {asset(1)});
        CONJURE_REQUIRE_OK(target.destroy_now(body));
        const core::result<assets::cooked_blob> cooked = fixture.source->read(asset(2));
        CONJURE_REQUIRE_OK(cooked);
        // What the older car's file says about each part.
        const scene::scene_component_ids ids = scene::scene_component_ids::resolve(fixture.registry);
        const core::result<assets::asset_handle> carHandle = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(carHandle);
        const ecs::entity_archive &flat = *CONJURE_REQUIRE_NOT_NULL(carHandle->get<scene::prefab_asset>()).archive;
        REQUIRE(flat.entity_count() == 4);
        const u32 flatHub = entry_called(fixture, flat, "hub");
        const std::optional<core::uuid> seatId =
          scene::detail::entry_guid(flat, entry_called(fixture, flat, "seat"), ids);
        const std::optional<scene::prefab_link> hubLink = link_at(fixture, flat, flatHub);
        const std::optional<scene::prefab_link> spokeLink =
          link_at(fixture, flat, entry_called(fixture, flat, "spoke"));
        REQUIRE(seatId.has_value());
        REQUIRE(hubLink.has_value());
        REQUIRE(spokeLink.has_value());
        REQUIRE(marked(fixture, flat, flatHub));
        CHECK_FALSE(hubLink->assetGuid.is_null());
        CHECK(hubLink->assetGuid != spokeLink->assetGuid);

        scene::prefab_file file = new_level("level");
        file.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        cook(fixture, asset(7), file);
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        const ecs::entity_archive &archive = *CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>()).archive;
        REQUIRE(archive.entity_count() == 4);
        const u32 root = entry_called(fixture, archive, "car");
        const u32 seatEntry = entry_called(fixture, archive, "seat");
        const u32 hubEntry = entry_called(fixture, archive, "hub");
        const u32 spokeEntry = entry_called(fixture, archive, "spoke");
        REQUIRE(root != NO_ENTRY);
        REQUIRE(seatEntry != NO_ENTRY);
        REQUIRE(hubEntry != NO_ENTRY);
        REQUIRE(spokeEntry != NO_ENTRY);
        // The car's own part belongs to the copy of the car.
        CHECK(link_at(fixture, archive, seatEntry) == scene::prefab_link{*seatId, ecs::entity::archive_local(root)});
        // The older car was tied to the wheel when it loaded, so the wheel in it is the wheel's copy, as in a car
        // of today: its root is a part of the car's copy, under the id it has in the car, and the part below it
        // names the part of the wheel it is, and the wheel's copy it belongs to.
        const std::optional<core::uuid> wheelInCar = scene::detail::entry_guid(flat, flatHub, ids);
        CHECK(marked(fixture, archive, hubEntry));
        CHECK(link_at(fixture, archive, hubEntry) ==
              scene::prefab_link{wheelInCar.value_or(core::uuid()), ecs::entity::archive_local(root)});
        CHECK(link_at(fixture, archive, spokeEntry) ==
              scene::prefab_link{spokeLink->assetGuid, ecs::entity::archive_local(hubEntry)});

        // Loading wrote nothing: the older car's file is the file it was.
        const core::result<assets::cooked_blob> after = fixture.source->read(asset(2));
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value().payload == cooked.value().payload);
    }

    TEST_CASE("loading - an older car whose wheel is missing or can't be read keeps the links its file gave it") {
        // The older wheel and the older car that holds a copy of it flat, made where the wheel is there.
        std::string carText = "";
        {
            scene_fixture made = {};
            register_types(made);
            const ecs::entity hub = made.create("hub");
            static_cast<void>(made.create("spoke", hub));
            cook_text(made, asset(1), assets::asset_type_traits<scene::prefab_asset>::id(),
              older_text(made, hub, "older wheel"), {});
            CONJURE_REQUIRE_OK(made.active().destroy_now(hub));
            const core::result<assets::asset_handle> wheelHandle = made.assets.load_blocking(asset(1));
            CONJURE_REQUIRE_OK(wheelHandle);
            const ecs::entity body = made.create("body");
            static_cast<void>(made.create("seat", body));
            scene::instantiate_options below = {};
            below.parent = body;
            CONJURE_REQUIRE_OK(scene::prefab::instantiate(
              made.active(), CONJURE_REQUIRE_NOT_NULL(wheelHandle->get<scene::prefab_asset>()), below
            ));
            carText = older_text(made, body, "older car");
        }

        scene_fixture fixture = {};
        register_types(fixture);
        const assets::asset_type_id type = assets::asset_type_traits<scene::prefab_asset>::id();
        SUBCASE("the wheel is in no source") {}
        SUBCASE("the wheel's file is no prefab") {
            cook_text(fixture, asset(1), type, R"({"format":"conjure.prefab","version":1,"name":)", {});
        }
        cook_text(fixture, asset(2), type, carText, {asset(1)});
        conjure::testing::log_capture logs = {};
        logs.allow_errors();    // the manager says why the wheel did not load

        // What the file says about each part, read by the older format's reader alone.
        const core::json::document parsed = text(carText);
        const core::result<scene::prefab_document> file =
          scene::scene_serializer::parse_prefab(parsed.root(), fixture.registry);
        CONJURE_REQUIRE_OK(file);
        const ecs::entity_archive &said = *file.value().archive;
        REQUIRE(said.entity_count() == 4);
        const std::optional<scene::prefab_link> hubLink = link_at(fixture, said, entry_called(fixture, said, "hub"));
        const std::optional<scene::prefab_link> spokeLink =
          link_at(fixture, said, entry_called(fixture, said, "spoke"));
        REQUIRE(hubLink.has_value());
        REQUIRE(spokeLink.has_value());
        const scene::scene_component_ids ids = scene::scene_component_ids::resolve(fixture.registry);
        const std::optional<core::uuid> seatId =
          scene::detail::entry_guid(said, entry_called(fixture, said, "seat"), ids);
        REQUIRE(seatId.has_value());

        // The car loads with all four parts, the wheel's among them as the file has them.
        const core::result<assets::asset_handle> carHandle = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(carHandle);
        const ecs::entity_archive &flat = *CONJURE_REQUIRE_NOT_NULL(carHandle->get<scene::prefab_asset>()).archive;
        REQUIRE(flat.entity_count() == 4);
        const u32 flatHub = entry_called(fixture, flat, "hub");
        REQUIRE(flatHub != NO_ENTRY);
        CHECK(marked(fixture, flat, flatHub));
        CHECK(link_at(fixture, flat, flatHub) == hubLink);
        CHECK(link_at(fixture, flat, entry_called(fixture, flat, "spoke")) == spokeLink);

        // In a level the wheel is no copy the level knows: its parts say what the older file said, the part of
        // the wheel they came from, and name no copy.
        scene::prefab_file level = new_level("level");
        level.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        cook(fixture, asset(7), level);
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(loaded);
        const ecs::entity_archive &archive = *CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>()).archive;
        REQUIRE(archive.entity_count() == 4);
        const u32 root = entry_called(fixture, archive, "car");
        const u32 seatEntry = entry_called(fixture, archive, "seat");
        const u32 hubEntry = entry_called(fixture, archive, "hub");
        const u32 spokeEntry = entry_called(fixture, archive, "spoke");
        REQUIRE(root != NO_ENTRY);
        REQUIRE(seatEntry != NO_ENTRY);
        REQUIRE(hubEntry != NO_ENTRY);
        REQUIRE(spokeEntry != NO_ENTRY);
        CHECK(link_at(fixture, archive, seatEntry) == scene::prefab_link{*seatId, ecs::entity::archive_local(root)});
        CHECK(marked(fixture, archive, hubEntry));
        CHECK(link_at(fixture, archive, hubEntry) == hubLink);
        CHECK(link_at(fixture, archive, spokeEntry) == spokeLink);
    }

    TEST_CASE("loading - a scene file loaded by the serializer is joined with the prefabs it names") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<std::string> written = scene::write_prefab_file(garage());
        CONJURE_REQUIRE_OK(written);
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/garage.scene.json", written.value()));

        CONJURE_REQUIRE_OK(scene::scene_serializer::load_scene_file(
          fixture.active(), fs, "scenes/garage.scene.json", scene::SCENE_ID_AUTHORED, scene::guid_policy::KEEP
        ));
        REQUIRE(fixture.active().roots().size() == 3);
        const ecs::entity body = root_named(fixture, "car");
        const ecs::entity front = only_child(fixture, body);
        const ecs::entity rim = only_child(fixture, front);
        CHECK(scene::prefab::link_owner(fixture.active(), rim) == front);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 2.0f);
    }

    TEST_CASE("loading - a scene opened from its file takes the last good version of a prefab whose new one failed") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<assets::asset_handle> body = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(body);
        scene::prefab_file file = new_level("level");
        file.instances.push_back(copy_of(20, 2, under({}, 1024), "car"));
        const core::result<std::string> written = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(written);
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/level.scene.json", written.value()));

        // The car's new file cannot be read, and the scene is opened before that reload has run.
        testing::log_capture logs = {};
        logs.allow_errors();
        cook_text(fixture, asset(2), assets::asset_type_traits<scene::prefab_asset>::id(), "{", {asset(1)});
        fixture.assets.reload(asset(2));
        CONJURE_REQUIRE_OK(fixture.manager.load_file(fs, "scenes/level.scene.json"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "missing or failed to load"));
        const ecs::entity car = root_named(fixture, "car");
        REQUIRE_FALSE(car.is_null());
        const ecs::entity front = only_child(fixture, car);
        const ecs::entity rim = only_child(fixture, front);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<test_speed>(rim)).value == 2.0f);
    }

    TEST_CASE("loading - a scene opened from its file loads its prefabs once, though it replaces another scene") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        scene::prefab_file first = new_level("first");
        first.entities.push_back(own(30, named("box")));
        const core::result<std::string> firstText = scene::write_prefab_file(first);
        CONJURE_REQUIRE_OK(firstText);
        const core::result<std::string> secondText = scene::write_prefab_file(garage());
        CONJURE_REQUIRE_OK(secondText);
        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/first.scene.json", firstText.value()));
        CONJURE_REQUIRE_OK(fs.write_text_file("scenes/garage.scene.json", secondText.value()));
        CONJURE_REQUIRE_OK(fixture.manager.load_file(fs, "scenes/first.scene.json"));

        // Replacing the first scene collects what nothing holds. The garage's prefabs are held until the garage
        // holds them itself, so each was published once.
        CONJURE_REQUIRE_OK(fixture.manager.load_file(fs, "scenes/garage.scene.json"));
        REQUIRE(fixture.active().roots().size() == 3);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.assets.find_slot(asset(1))).version.load() == 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.assets.find_slot(asset(2))).version.load() == 1);
        CHECK(fixture.assets.state_of(asset(2)) == assets::asset_state::LOADED);
    }

    TEST_CASE("loading - two version 2 prefabs that hold each other fail as a circle") {
        scene_fixture fixture = {};
        register_types(fixture);
        scene::prefab_file towing = car(3);
        scene::prefab_file trailer = new_prefab("trailer");
        trailer.entities.push_back(own(70, named("trailer")));
        trailer.instances.push_back(copy_of(71, 2, under({70}), "towing"));
        cook(fixture, asset(2), towing);
        cook(fixture, asset(3), trailer);

        testing::log_capture logs = {};
        logs.allow_errors();
        CONJURE_CHECK_ERROR(fixture.assets.load_blocking(asset(2)), assets::assets_error::CYCLIC_DEPENDENCY);
        fixture.assets.flush();
        CHECK(fixture.assets.state_of(asset(2)) == assets::asset_state::FAILED);
        CHECK(fixture.assets.state_of(asset(3)) == assets::asset_state::FAILED);
    }

    TEST_CASE("loading - a prefab that joins to more parts than a prefab may have fails to load") {
        constexpr u32 COPIES = 8400;
        constexpr u32 PARTS = 30;
        REQUIRE(COPIES * PARTS + 1 > scene::MAX_PREFAB_PARTS);
        scene_fixture fixture = {};
        register_types(fixture);
        scene::prefab_file crate = new_prefab("crate");
        crate.entities.push_back(own(1));
        for (u32 part = 1; part < PARTS; ++part) {
            crate.entities.push_back(own(100 + part, "{}", under({1}, part)));
        }
        cook(fixture, asset(5), crate);
        scene::prefab_file pile = new_prefab("pile");
        pile.entities.push_back(own(2));
        for (u32 copy = 0; copy < COPIES; ++copy) {
            pile.instances.push_back(copy_of(1000 + copy, 5, under({2}, copy)));
        }
        cook(fixture, asset(6), pile);

        testing::log_capture logs = {};
        logs.allow_errors();
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(6));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.get_error().is(assets::assets_error::FINALISE_FAILED));
        CHECK(loaded.get_error().to_string().find("PREFAB_TOO_LARGE") != std::string::npos);
        CHECK(fixture.assets.state_of(asset(6)) == assets::asset_state::FAILED);
        CHECK(fixture.assets.state_of(asset(5)) == assets::asset_state::LOADED);
    }

    TEST_CASE("loading - a version 2 scene that is asked for twice, each time beside what is there, comes up twice") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        cook(fixture, asset(7), garage());

        const scene::load_request_id first = fixture.manager.request_load(asset(7), scene::load_mode::ADDITIVE);
        const scene::load_request_id second = fixture.manager.request_load(asset(7), scene::load_mode::ADDITIVE);
        CHECK(first.is_valid());
        CHECK(second.is_valid());
        fixture.assets.flush();
        fixture.manager.apply_pending_loads();
        CHECK(fixture.manager.pending_count() == 0);
        CHECK(fixture.manager.loaded_scenes().size() == 2);
        REQUIRE(fixture.active().roots().size() == 6);
        // Two rims in each garage, each tied to the wheel it hangs in.
        const std::vector<ecs::entity> rims = all_named(fixture, "rim");
        REQUIRE(rims.size() == 4);
        std::vector<ecs::entity> wheels = {};
        for (const ecs::entity rim : rims) {
            const ecs::entity owner = scene::prefab::link_owner(fixture.active(), rim);
            CHECK(owner == fixture.active().tree().parent_of(rim));
            CHECK(std::find(wheels.begin(), wheels.end(), owner) == wheels.end());
            wheels.push_back(owner);
        }
    }

    TEST_CASE("loading - a version 2 text of the other kind is refused") {
        scene_fixture fixture = {};
        register_types(fixture);
        const core::result<std::string> text = scene::write_prefab_file(wheel());
        CONJURE_REQUIRE_OK(text);
        cook_text(fixture, asset(7), assets::asset_type_traits<scene::scene_asset>::id(), text.value(), {});

        testing::log_capture logs = {};
        logs.allow_errors();
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(7));
        const bool failed = !loaded.has_value() || loaded->state() == assets::asset_state::FAILED;
        CHECK(failed);
    }

    TEST_CASE("loading - a module change swaps the tree of a prefab together with its archive") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        const std::shared_ptr<const ecs::entity_archive> before = made.archive;
        const ecs::component_id speedId = fixture.registry.id_of<test_speed>();
        REQUIRE(before->component_bytes(entry_of(*made.tree, {11, 2}), speedId).size() == sizeof(test_speed));

        testing::log_capture logs = {};
        const std::array<u16, 1> gone = {speedId.value};
        // The wheel and the car both hold a rim with a speed.
        CHECK(fixture.assets.release_component_values(gone, assets::component_release_reason::MODULE_CHANGE) == 2);
        const scene::prefab_asset &stripped = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        CHECK(stripped.componentValuesStripped);
        CHECK(stripped.archive != before);
        REQUIRE(stripped.tree != nullptr);
        CHECK(stripped.tree->archive == stripped.archive);
        CHECK(stripped.tree->table.size() == 4);
        CHECK(stripped.archive->component_bytes(entry_of(*stripped.tree, {11, 2}), speedId).empty());
        fixture.assets.flush();
    }

    TEST_CASE("reloading - a wheel that is published again reloads the car and the garage around it") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        cook(fixture, asset(7), garage());
        const core::result<assets::asset_handle> level = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(level);
        const assets::asset_handle body = fixture.assets.make_handle(asset(2));
        const ecs::component_id speedId = fixture.registry.id_of<test_speed>();
        const auto rim_speeds = [&](const ecs::entity_archive &archive) {
            std::vector<f32> speeds = {};
            for (u32 entry = 0; entry < archive.entity_count(); ++entry) {
                const auto speed = scene::detail::read_component<test_speed>(archive, entry, speedId);
                if (speed.has_value()) {
                    speeds.push_back(speed->value);
                }
            }
            return speeds;
        };
        const auto level_archive = [&]() -> const ecs::entity_archive & {
            return *CONJURE_REQUIRE_NOT_NULL(level->get<scene::scene_asset>()).archive;
        };
        REQUIRE(rim_speeds(level_archive()) == std::vector<f32>{2.0f, 2.0f});
        const u32 bodyBefore = body.version();
        const u32 levelBefore = level->version();

        // The garage names the car and the wheel, the car names the wheel: the wheel alone is asked to load again.
        cook(fixture, asset(1), faster_wheel(4.0f));
        fixture.assets.reload(asset(1));
        fixture.assets.flush();
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(body.get<scene::prefab_asset>());
        CHECK(rim_speeds(*made.archive) == std::vector<f32>{4.0f});
        CHECK(rim_speeds(level_archive()) == std::vector<f32>{4.0f, 4.0f});
        CHECK(body.version() == bodyBefore + 1);
        CHECK(level->version() == levelBefore + 1);
        CHECK(level->state() == assets::asset_state::LOADED);
    }

    TEST_CASE("reloading - a second change to the wheel while its reload is under way reaches the car") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        const ecs::component_id speedId = fixture.registry.id_of<test_speed>();
        const auto rim_speed = [&]() {
            const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
            const auto speed =
              scene::detail::read_component<test_speed>(*made.archive, entry_of(*made.tree, {11, 2}), speedId);
            return speed.has_value() ? speed->value : -1.0f;
        };
        REQUIRE(rim_speed() == 2.0f);

        cook(fixture, asset(1), faster_wheel(4.0f));
        fixture.assets.reload(asset(1));
        fixture.assets.update();
        cook(fixture, asset(1), faster_wheel(6.0f));
        fixture.assets.reload(asset(1));
        fixture.assets.flush();
        CHECK(rim_speed() == 6.0f);
        CHECK(loaded->state() == assets::asset_state::LOADED);
    }

    TEST_CASE("reloading - a car that loaded without its wheel gets the wheel when it is there after all") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(2), car());
        testing::log_capture logs = {};
        logs.allow_errors();
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        REQUIRE(loaded->state() == assets::asset_state::LOADED);
        // The car's root, and one entry that stands for the wheel.
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>()).archive->entity_count() == 2);

        cook(fixture, asset(1), wheel());
        fixture.assets.retry_failed(asset(1));
        fixture.assets.flush();
        const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
        REQUIRE(made.archive->entity_count() == 4);
        CHECK(find_entry(*made.tree, {11, 2}) != NO_ENTRY);
    }

    TEST_CASE("reloading - a car joined with a wheel that lost values is incomplete until the wheel is whole again") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        cook(fixture, asset(2), car());
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(asset(2));
        CONJURE_REQUIRE_OK(loaded);
        const assets::asset_handle inner = fixture.assets.make_handle(asset(1));
        const core::result<assets::cooked_blob> whole = fixture.source->read(asset(1));
        CONJURE_REQUIRE_OK(whole);
        const ecs::component_id speedId = fixture.registry.id_of<test_speed>();
        const std::array<u16, 1> gone = {speedId.value};
        const auto rim_has_speed = [&]() {
            const scene::prefab_asset &made = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>());
            return !made.archive->component_bytes(entry_of(*made.tree, {11, 2}), speedId).empty();
        };

        // A module unloads, and the wheel's file cannot be read while both decode again: the wheel keeps the
        // copy that lost its values, and the car is joined with that one.
        {
            testing::log_capture logs = {};
            logs.allow_errors();
            const u32 released =
              fixture.assets.release_component_values(gone, assets::component_release_reason::MODULE_CHANGE);
            REQUIRE(released == 2);
            fixture.source->add(assets::make_cooked_blob(whole->header, {}, {std::byte{'{'}}));
            fixture.assets.flush();
        }
        REQUIRE(inner.state() == assets::asset_state::LOADED);
        REQUIRE(loaded->state() == assets::asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(inner.slot()).componentValuesStripped.load());
        CHECK(CONJURE_REQUIRE_NOT_NULL(loaded->slot()).componentValuesStripped.load());
        CHECK(CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>()).componentValuesStripped);
        CHECK_FALSE(rim_has_speed());

        // The wheel's file is back: the wheel decodes whole, and the car follows it.
        cook(fixture, asset(1), wheel());
        fixture.assets.reload(asset(1));
        fixture.assets.flush();
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(inner.slot()).componentValuesStripped.load());
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(loaded->slot()).componentValuesStripped.load());
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::prefab_asset>()).componentValuesStripped);
        CHECK(rim_has_speed());
    }

    TEST_CASE("reloading - a level from before version 2 that only names a wheel that lost values stays whole") {
        scene_fixture fixture = {};
        register_types(fixture);
        cook(fixture, asset(1), wheel());
        // An older level: one part of its own, and the wheel among the assets it names.
        const ecs::entity box = fixture.create("box");
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(fixture.active(), out));
        cook_text(fixture, asset(7), assets::asset_type_traits<scene::scene_asset>::id(), out.finish(), {asset(1)});
        CONJURE_REQUIRE_OK(fixture.active().destroy_now(box));
        const core::result<assets::asset_handle> level = fixture.assets.load_blocking(asset(7));
        CONJURE_REQUIRE_OK(level);
        const assets::asset_handle inner = fixture.assets.make_handle(asset(1));
        REQUIRE(inner.state() == assets::asset_state::LOADED);
        const core::result<assets::cooked_blob> whole = fixture.source->read(asset(1));
        CONJURE_REQUIRE_OK(whole);
        const std::array<u16, 1> gone = {fixture.registry.id_of<test_speed>().value};

        // A module unloads and the wheel's file cannot be read again. Then the level loads once more, beside
        // the wheel that lost its values.
        {
            testing::log_capture logs = {};
            logs.allow_errors();
            static_cast<void>(
              fixture.assets.release_component_values(gone, assets::component_release_reason::MODULE_CHANGE)
            );
            fixture.source->add(assets::make_cooked_blob(whole->header, {}, {std::byte{'{'}}));
            fixture.assets.flush();
            fixture.assets.reload(asset(7));
            fixture.assets.flush();
        }
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(inner.slot()).componentValuesStripped.load());
        REQUIRE(level->state() == assets::asset_state::LOADED);
        // The level took nothing from the wheel: its own archive is whole, and it opens.
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(level->slot()).componentValuesStripped.load());
    }

    TEST_CASE("importer - a version 2 file names its prefabs and the assets of its changes as dependencies") {
        scene_fixture fixture = {};
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(scene::register_asset_types(fixture.assets.types(), importers, fixture.registry));
        const assets::asset_importer *importer = importers.find(scene::SCENE_IMPORTER_ID);
        REQUIRE(importer != nullptr);
        CHECK(importer->version() == 2);
        CHECK(CONJURE_REQUIRE_NOT_NULL(importers.find(scene::PREFAB_IMPORTER_ID)).version() == 2);

        // The car as the instance 20, whose wheel becomes the wide wheel (asset 4) in this scene. The scene gives the
        // rim of its spare wheel an asset, sets one on a part of its own, and holds a component nobody knows.
        const std::string ownText = std::format(
          R"({{"test.asset_holder":{{"asset":"{}"}},"com.studio.glow":{{"radius":3}}}})", asset(61).to_string()
        );
        const std::string added = std::format(
          R"({{"test.asset_holder":{{"add":{{"asset":"{}"}}}}}})", asset(62).to_string()
        );
        scene::prefab_file level = garage();
        level.entities.push_back(own(31, ownText, under({}, 4096)));
        level.changes.push_back(kind({20, 11}, asset(4)));
        level.changes.push_back(values({50, 2}, added));
        const core::result<std::string> text = scene::write_prefab_file(level);
        CONJURE_REQUIRE_OK(text);

        core::vfs::memory_file_system fs = {};
        CONJURE_REQUIRE_OK(fs.write_text_file("assets/garage.scene.json", text.value()));
        const std::vector<std::byte> source = fs.read_file("assets/garage.scene.json").value();
        assets::sub_asset_table subAssets = {};
        assets::import_context context(fs, "assets://garage.scene.json", "assets/garage.scene.json", source,
          core::json::value(), "windows", asset(7), subAssets, {});
        const core::result<assets::import_output> output = importer->import(context);
        CONJURE_REQUIRE_OK(output);
        REQUIRE(output.value().assets.size() == 1);
        const assets::imported_asset &primary = output.value().assets[0];
        CHECK(primary.type == assets::asset_type_traits<scene::scene_asset>::id());
        const std::vector<assets::asset_id> expected = {asset(1), asset(2), asset(4), asset(61), asset(62)};
        CHECK(primary.dependencies == expected);
        REQUIRE(context.warnings().size() == 1);
        CHECK(context.warnings()[0].find("com.studio.glow") != std::string::npos);

        // The payload is the file as it is written, and importing it again changes nothing.
        const std::string payload(reinterpret_cast<const char *>(primary.payload.data()), primary.payload.size());
        CHECK(payload == text.value());
        assets::import_context second(fs, "assets://garage.scene.json", "assets/garage.scene.json", primary.payload,
          core::json::value(), "windows", asset(7), subAssets, {});
        const core::result<assets::import_output> again = importer->import(second);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().assets[0].payload == primary.payload);

        // A prefab's text in a scene file is refused, as is a scene's text in a prefab file.
        const core::result<std::string> wheelText = scene::write_prefab_file(wheel());
        CONJURE_REQUIRE_OK(wheelText);
        CONJURE_REQUIRE_OK(fs.write_text_file("assets/wheel.scene.json", wheelText.value()));
        const std::vector<std::byte> wrong = fs.read_file("assets/wheel.scene.json").value();
        assets::import_context other(fs, "assets://wheel.scene.json", "assets/wheel.scene.json", wrong,
          core::json::value(), "windows", asset(8), subAssets, {});
        CONJURE_CHECK_ERROR(importer->import(other), assets::assets_error::IMPORT_FAILED);
    }

    TEST_CASE("importer - a value of a version 2 file that does not read fails the import") {
        scene_fixture fixture = {};
        import_desk desk(fixture);
        // What reads is taken, also where a change sets a field.
        scene::prefab_file good = garage();
        good.changes.push_back(values({50, 2}, set_speed(4.0f)));
        CONJURE_REQUIRE_OK(desk.import(asset(7), good));

        SUBCASE("on a part of its own") {
            scene::prefab_file bad = garage();
            bad.entities.push_back(own(31, R"({"test.speed":{"value":"fast"}})", under({}, 4096)));
            const core::result<assets::import_output> output = desk.import(asset(7), bad);
            CONJURE_CHECK_ERROR(output, assets::assets_error::IMPORT_FAILED);
            CHECK(output.get_error().message().find(id(31).to_string()) != std::string::npos);
        }
        SUBCASE("where a change sets a field of a copy's part") {
            scene::prefab_file bad = garage();
            bad.changes.push_back(values({50, 2}, R"({"test.speed":{"set":{"value":"fast"}}})"));
            CONJURE_CHECK_ERROR(desk.import(asset(7), bad), assets::assets_error::IMPORT_FAILED);
        }
        SUBCASE("where a change adds a component to a copy's part") {
            scene::prefab_file bad = garage();
            bad.changes.push_back(values({50, 1}, R"({"test.speed":{"add":{"value":"fast"}}})"));
            CONJURE_CHECK_ERROR(desk.import(asset(7), bad), assets::assets_error::IMPORT_FAILED);
        }
        SUBCASE("in the transform of an instance") {
            scene::prefab_file bad = garage();
            bad.instances[0].transform = text(R"({"position":"here"})");
            const core::result<assets::import_output> output = desk.import(asset(7), bad);
            CONJURE_CHECK_ERROR(output, assets::assets_error::IMPORT_FAILED);
            CHECK(output.get_error().message().find("transform") != std::string::npos);
        }
    }

    TEST_CASE("importer - a version 2 prefab that holds itself is refused as a circle") {
        scene_fixture fixture = {};
        import_desk desk(fixture);
        CONJURE_REQUIRE_OK(desk.import(asset(2), car()));

        SUBCASE("as an instance") {
            const core::result<assets::import_output> output = desk.import(asset(2), car(2));
            CONJURE_CHECK_ERROR(output, assets::assets_error::CYCLIC_DEPENDENCY);
            CHECK(output.get_error().message().find("holds a copy of itself") != std::string::npos);
        }
        SUBCASE("by an entry that makes a part of a copy an instance of it") {
            scene::prefab_file file = car();
            file.changes.push_back(kind({11, 2}, asset(2)));
            CONJURE_CHECK_ERROR(desk.import(asset(2), file), assets::assets_error::CYCLIC_DEPENDENCY);
        }
    }

    TEST_CASE("importer - a file from a newer build says which version this build reads up to") {
        scene_fixture fixture = {};
        import_desk desk(fixture);
        const core::result<std::string> written = scene::write_prefab_file(car());
        CONJURE_REQUIRE_OK(written);
        std::string newer = written.value();
        const usize key = newer.find(R"("version")");
        REQUIRE(key != std::string::npos);
        const usize number = newer.find('2', key);
        REQUIRE(number != std::string::npos);
        REQUIRE(number - key < 14);
        newer[number] = '3';
        const core::result<assets::import_output> output = desk.import(scene::PREFAB_IMPORTER_ID, asset(2), newer);
        CONJURE_CHECK_ERROR(output, assets::assets_error::IMPORT_FAILED);
        CHECK(output.get_error().message().find("this build reads up to 2") != std::string::npos);
    }
}
