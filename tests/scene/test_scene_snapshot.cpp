#include "conjure/testing/doctest.h"
#include "conjure/testing/approx.h"
#include "scene_test_fixture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_snapshot.h"

#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace scene_test;
using scene::scene_error;

namespace {

    /// <summary>
    /// A component whose serializer owns its JSON form, as the script component's does: no reflection, the entity
    /// reference written as the packed id (to_u64) and rewired by a remapEntities hook.
    /// </summary>
    struct handle_holder {
        ecs::entity target = {};
        u32 extra = 0;
    };

    core::result<void> write_handle_holder(const void *component, core::json::writer &out) {
        const auto *value = static_cast<const handle_holder *>(component);
        out.begin_object();
        out.key("extra");
        out.value(value->extra);
        out.key("target");
        out.value(value->target.to_u64());
        out.end_object();
        return core::result<void>::success();
    }

    core::result<void> read_handle_holder(void *component, const core::json::value &in) {
        auto *value = static_cast<handle_holder *>(component);
        value->extra = static_cast<u32>(in["extra"].as_u64(value->extra));
        value->target = ecs::entity::from_u64(in["target"].as_u64(value->target.to_u64()));
        return core::result<void>::success();
    }

    void remap_handle_holder(void *component, const ecs::entity_remap &map) {
        auto *value = static_cast<handle_holder *>(component);
        value->target = map.remap(value->target);
    }

    [[nodiscard]] ecs::component_id register_handle_holder(ecs::component_registry &registry) {
        ecs::component_type_desc desc = {};
        desc.name = "test.handle_holder";
        desc.size = sizeof(handle_holder);
        desc.alignment = alignof(handle_holder);
        desc.serializer.writeJson = &write_handle_holder;
        desc.serializer.readJson = &read_handle_holder;
        desc.serializer.remapEntities = &remap_handle_holder;
        const core::result<ecs::component_id> registered = registry.register_described(desc);
        REQUIRE(registered.has_value());
        return registered.value();
    }

    /// <summary>
    /// Adds a component's bytes to a hand-built archive entry.
    /// </summary>
    template <typename T>
    void put_component(ecs::archive_entry &entry, ecs::component_id id, const T &value) {
        ecs::archive_component component = {};
        component.id = id;
        component.bytes.resize(sizeof(T));
        std::memcpy(component.bytes.data(), &value, sizeof(T));
        entry.mask.set(id);
        entry.components.push_back(std::move(component));
    }

    [[nodiscard]] std::string live_json(const scene::scene &source, ecs::entity entity, ecs::component_id id) {
        core::json::writer out = {};
        REQUIRE(ecs::component_to_json(source.world(), entity, id, out).has_value());
        const core::result<core::json::document> parsed = core::json::document::parse(out.finish());
        REQUIRE(parsed.has_value());
        return parsed.value().to_string();
    }

    /// <summary>
    /// The live entity_holder in the editor's protocol form: the reference as the referenced entity's guid string,
    /// null when it names no live entity with a guid.
    /// </summary>
    [[nodiscard]] std::string live_holder_json(const scene::scene &source, ecs::entity entity) {
        const test_entity_holder *holder = source.world().get<test_entity_holder>(entity);
        REQUIRE(holder != nullptr);
        core::json::document document = core::json::document::object();
        const bool live = !holder->other.is_null() && source.contains(holder->other);
        const std::optional<core::uuid> other = live ? source.guid_of(holder->other) : std::nullopt;
        if (other.has_value()) {
            document.set("other", other->to_string());
        } else {
            document.set("other", nullptr);
        }
        document.set("weight", holder->weight);
        return document.to_string();
    }
}

TEST_SUITE("scene/scene_snapshot") {

    TEST_CASE("scene_snapshot - capture restore preserves guids names hierarchy transforms") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        target.set_name("play");
        core::json::document settings = core::json::document::object();
        settings.set("ambient", 0.3);
        target.set_settings(settings);
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child", root);
        const ecs::entity leaf = fixture.create("leaf", child);
        const ecs::entity other = fixture.create("other");
        CONJURE_REQUIRE_OK(target.set_local_transform(child, at(1.0f, 2.0f, 3.0f)));
        CONJURE_REQUIRE_OK(target.set_tag(leaf, core::string_id("Leafy")));
        CONJURE_REQUIRE_OK(target.set_enabled(other, false));
        CONJURE_REQUIRE_OK(fixture.world.add<test_entity_holder>(leaf, test_entity_holder{root, 5}));
        const core::uuid rootGuid = target.guid_of(root).value();
        const core::uuid leafGuid = target.guid_of(leaf).value();
        fixture.step();

        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        const scene::scene_snapshot &snapshot = captured.value();
        CHECK(snapshot.entity_count() == 4);
        CHECK(snapshot.name == "play");
        CHECK(snapshot.rootEntries == std::vector<u32>{0, 3});
        CHECK(snapshot.rootOwners.size() == 2);
        CHECK(snapshot.structureVersion == target.structure_version());
        // TRANSIENT columns are not captured.
        CHECK(snapshot.archive.component_bytes(0, target.ids().worldTransform).empty());
        CHECK_FALSE(snapshot.archive.component_bytes(1, target.ids().parent).empty());

        CONJURE_REQUIRE_OK(scene::restore(target, snapshot));
        CHECK(fixture.world.entity_count() == 4);
        REQUIRE(target.roots().size() == 2);
        const ecs::entity newRoot = target.find_guid(rootGuid);
        const ecs::entity newLeaf = target.find_guid(leafGuid);
        REQUIRE(target.contains(newRoot));
        REQUIRE(target.contains(newLeaf));
        CHECK(target.roots()[0].entity == newRoot);
        CHECK(target.name_of(newRoot).view() == "root");
        CHECK(target.tree().depth_of(newLeaf) == 2);
        CHECK(target.tree().parent_of(target.tree().parent_of(newLeaf)) == newRoot);
        CHECK(target.tag_of(newLeaf).view() == "Leafy");
        CHECK(fixture.world.get<test_entity_holder>(newLeaf)->other == newRoot);
        CONJURE_CHECK_APPROX(target.world_transform_of(newLeaf).value().position, math::vec3(1.0f, 2.0f, 3.0f));
        CHECK_FALSE(target.is_enabled(target.find_path("other")));
        CHECK(target.name() == "play");
        CHECK(target.settings().root()["ambient"].as_f64() == doctest::Approx(0.3));
        fixture.step();
        CONJURE_CHECK_APPROX(translation_of(fixture.world_matrix(newLeaf)), math::vec3(1.0f, 2.0f, 3.0f));
    }

    TEST_CASE("scene_snapshot - restore after mutation reverts") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child", root);
        const core::uuid childGuid = target.guid_of(child).value();
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);

        // "Play": move, rename, add, destroy.
        CONJURE_REQUIRE_OK(target.set_local_transform(child, at(9.0f, 9.0f, 9.0f)));
        CONJURE_REQUIRE_OK(target.set_name(child, core::string_id("renamed")));
        const ecs::entity spawned = fixture.create("spawned", child);
        CONJURE_REQUIRE_OK(target.set_parent(child, ecs::NULL_ENTITY));
        CONJURE_REQUIRE_OK(target.destroy_now(root));
        fixture.step();
        CHECK(fixture.world.entity_count() == 2);

        // "Stop".
        CONJURE_REQUIRE_OK(scene::restore(target, captured.value()));
        CHECK(fixture.world.entity_count() == 2);
        CHECK_FALSE(target.contains(spawned));
        const ecs::entity restored = target.find_guid(childGuid);
        REQUIRE(target.contains(restored));
        CHECK(target.name_of(restored).view() == "child");
        CHECK(target.local_transform_of(restored).value().position == math::vec3(0.0f));
        CHECK(target.tree().depth_of(restored) == 1);
        CHECK(target.roots().size() == 1);
        CHECK(target.name_of(target.roots()[0].entity).view() == "root");
        CHECK(target.find_path("spawned").is_null());
    }

    TEST_CASE("scene_snapshot - 10k capture plus restore round trips") {
        // The 50 ms budget of 13_scene.md 3.14 is a benchmark matter (tests/benchmarks/bench_scene.cpp);
        // here only the outcome of a 10k round trip is checked.
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity root = fixture.create("root");
        std::vector<ecs::entity> leaves(9999);
        CONJURE_REQUIRE_OK(target.create_entities(9999, ecs::NULL_ENTITY, root, leaves));
        for (u32 index = 0; index < leaves.size(); index += 7) {
            CONJURE_REQUIRE_OK(target.set_local_transform(leaves[index], at(static_cast<f32>(index), 0.0f, 0.0f)));
        }
        fixture.step();

        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        CONJURE_REQUIRE_OK(scene::restore(target, captured.value()));
        CHECK(captured.value().entity_count() == 10000);
        CHECK(fixture.world.entity_count() == 10000);
        CHECK(target.guids().size() == 10000);
        REQUIRE(target.roots().size() == 1);
        const ecs::entity newRoot = target.roots()[0].entity;
        REQUIRE(target.tree().children_of(newRoot).size() == 9999);
        CONJURE_CHECK_APPROX(target.local_transform_of(target.tree().children_of(newRoot)[7]).value().position,
          math::vec3(7.0f, 0.0f, 0.0f));
        fixture.step();
    }

    TEST_CASE("scene_snapshot - move construction and assignment keep the contents") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        target.set_name("moved");
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child", root);
        const core::uuid childGuid = target.guid_of(child).value();
        core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        const u64 version = captured.value().structureVersion;

        scene::scene_snapshot moved(std::move(captured).value());
        CHECK(moved.entity_count() == 2);
        CHECK(moved.name == "moved");
        CHECK(moved.rootEntries == std::vector<u32>{0});
        CHECK(moved.structureVersion == version);

        scene::scene_snapshot assigned(fixture.registry);
        CHECK(assigned.entity_count() == 0);
        assigned = std::move(moved);
        CHECK(assigned.entity_count() == 2);
        CHECK(assigned.rootOwners == std::vector<scene::scene_id>{scene::SCENE_ID_AUTHORED});

        // The moved snapshot restores like the original.
        CONJURE_REQUIRE_OK(target.destroy_now(root));
        CONJURE_REQUIRE_OK(scene::restore(target, assigned));
        CHECK(fixture.world.entity_count() == 2);
        CHECK(target.contains(target.find_guid(childGuid)));
        CHECK(target.name() == "moved");
    }

    TEST_CASE("scene_snapshot - restore failure leaves empty scene") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity root = fixture.create("root");
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        // A snapshot whose archive holds a duplicate guid cannot be instantiated with KEEP.
        scene::scene_snapshot broken(fixture.registry);
        ecs::archive_entry first = {};
        ecs::archive_entry second = {};
        for (ecs::archive_entry *entry : {&first, &second}) {
            ecs::archive_component identity = {};
            identity.id = target.ids().guid;
            identity.bytes.resize(sizeof(scene::guid));
            const scene::guid value{test_uuid(1)};
            std::memcpy(identity.bytes.data(), &value, sizeof(value));
            entry->mask.set(identity.id);
            entry->components.push_back(std::move(identity));
        }
        broken.archive.push_entry(std::move(first));
        broken.archive.push_entry(std::move(second));
        broken.rootEntries = {0, 1};
        broken.rootOwners = {scene::SCENE_ID_AUTHORED, scene::SCENE_ID_AUTHORED};
        broken.name = "broken";
        CONJURE_CHECK_ERROR(scene::restore(target, broken), scene_error::DUPLICATE_GUID);
        CHECK(fixture.world.entity_count() == 0);
        CHECK(target.roots().empty());
        CHECK(target.guids().size() == 0);
        CHECK_FALSE(target.contains(root));
        CHECK(target.name() == "broken");
        // The good snapshot still restores afterwards.
        CONJURE_REQUIRE_OK(scene::restore(target, captured.value()));
        CHECK(fixture.world.entity_count() == 1);
    }

    TEST_CASE("scene_snapshot - restore advances structure_version past the captured value") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child", root);
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        CHECK(captured.value().structureVersion == target.structure_version());

        // The field is informational: the counter only moves forward, restore included.
        CONJURE_REQUIRE_OK(scene::restore(target, captured.value()));
        CHECK(target.structure_version() > captured.value().structureVersion);
        CHECK(fixture.world.entity_count() == 2);
        CONJURE_UNUSED(child);
    }

    TEST_CASE("scene_snapshot - roots owners preserved") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity a = fixture.create("a");
        const ecs::entity b = fixture.create("b");
        const ecs::entity c = fixture.create("c");
        const scene::scene_id ownerB = scene::scene_id{1, 7};
        const scene::scene_id ownerC = scene::scene_id{2, 7};
        CONJURE_REQUIRE_OK(target.set_root_owner(b, ownerB));
        CONJURE_REQUIRE_OK(target.set_root_owner(c, ownerC));
        CONJURE_REQUIRE_OK(target.set_root_order(std::vector<ecs::entity>{c, a, b}));
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        CHECK(captured.value().rootOwners == std::vector<scene::scene_id>{ownerC, scene::SCENE_ID_AUTHORED, ownerB});

        CONJURE_REQUIRE_OK(scene::restore(target, captured.value()));
        REQUIRE(target.roots().size() == 3);
        CHECK(target.name_of(target.roots()[0].entity).view() == "c");
        CHECK(target.roots()[0].owner == ownerC);
        CHECK(target.name_of(target.roots()[1].entity).view() == "a");
        CHECK(target.roots()[1].owner == scene::SCENE_ID_AUTHORED);
        CHECK(target.name_of(target.roots()[2].entity).view() == "b");
        CHECK(target.roots()[2].owner == ownerB);
        // An empty snapshot restores to an empty scene.
        target.clear();
        const core::result<scene::scene_snapshot> empty = scene::capture(target);
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value().entity_count() == 0);
        const ecs::entity late = fixture.create("late");
        CONJURE_REQUIRE_OK(scene::restore(target, empty.value()));
        CHECK_FALSE(target.contains(late));
        CHECK(target.roots().empty());
    }

    TEST_CASE("scene_snapshot - the guid index finds every entry of a capture") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child", root);
        const ecs::entity other = fixture.create("other");
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        const scene::scene_snapshot &snapshot = captured.value();
        CHECK(snapshot.guidIndex.size() == 3);
        const std::vector<ecs::entity> entities = {root, child, other};
        for (u32 index = 0; index < entities.size(); ++index) {
            CAPTURE(index);
            const core::uuid id = target.guid_of(entities[index]).value();
            CHECK(snapshot.contains(id));
            // Hierarchy order: root, child, then the second root.
            CHECK(snapshot.find_entry(id) == std::optional<u32>(index));
            CHECK(snapshot.entry_guid(index) == std::optional<core::uuid>(id));
        }
        CHECK_FALSE(snapshot.contains(test_uuid(404)));
        CHECK_FALSE(snapshot.find_entry(test_uuid(404)).has_value());
        CHECK_FALSE(snapshot.entry_guid(3).has_value());

        // The subtree of an entry, the entry first; a leaf is its own subtree; an unknown guid has none.
        const core::uuid rootGuid = target.guid_of(root).value();
        const core::uuid childGuid = target.guid_of(child).value();
        CHECK(snapshot.subtree_guids(rootGuid) == std::vector<core::uuid>{rootGuid, childGuid});
        CHECK(snapshot.subtree_guids(childGuid) == std::vector<core::uuid>{childGuid});
        CHECK(snapshot.subtree_guids(test_uuid(404)).empty());
        // Changes after the capture do not reach it.
        CONJURE_REQUIRE_OK(target.set_parent(child, ecs::NULL_ENTITY));
        CHECK(snapshot.subtree_guids(rootGuid).size() == 2);

        // An entity created after the capture is not in it: that is how the editor tells play-created entities.
        const ecs::entity late = fixture.create("late");
        CHECK_FALSE(snapshot.contains(target.guid_of(late).value()));

        // The index moves with the snapshot.
        core::result<scene::scene_snapshot> again = scene::capture(target);
        CONJURE_REQUIRE_OK(again);
        const scene::scene_snapshot moved(std::move(again).value());
        CHECK(moved.contains(target.guid_of(late).value()));
        CHECK(moved.guidIndex.size() == 4);
    }

    TEST_CASE("scene_snapshot - a hand-built snapshot answers by guid once index_guids ran") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        scene::scene_snapshot built(fixture.registry);
        for (const u64 index : {7ull, 3ull, 7ull}) {
            ecs::archive_entry entry = {};
            ecs::archive_component identity = {};
            identity.id = target.ids().guid;
            identity.bytes.resize(sizeof(scene::guid));
            const scene::guid value{test_uuid(index)};
            std::memcpy(identity.bytes.data(), &value, sizeof(value));
            entry.mask.set(identity.id);
            entry.components.push_back(std::move(identity));
            built.archive.push_entry(std::move(entry));
        }
        // An entry without a guid is not indexed.
        built.archive.push_entry(ecs::archive_entry{});
        CHECK_FALSE(built.contains(test_uuid(3)));

        built.index_guids();
        CHECK(built.guidIndex.size() == 3);
        CHECK(built.contains(test_uuid(3)));
        CHECK(built.find_entry(test_uuid(3)) == std::optional<u32>(1));
        // Two entries sharing a guid: the first in archive order wins.
        CHECK(built.find_entry(test_uuid(7)) == std::optional<u32>(0));
        CHECK_FALSE(built.entry_guid(3).has_value());
        // Indexing again starts over instead of appending.
        built.index_guids();
        CHECK(built.guidIndex.size() == 3);
    }

    TEST_CASE("scene_snapshot - a hand-built snapshot resolves outside references and parents in any order") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity outside = fixture.create("outside");
        const core::uuid outsideGuid = target.guid_of(outside).value();
        const ecs::component_id holderId = fixture.registry.id_of<test_entity_holder>();
        scene::scene_snapshot built(fixture.registry);
        // Children before their parents, which a capture never writes: 0 is a grandchild of 2, 1 its child.
        const std::array<u64, 3> guids = {21, 22, 23};
        const std::array<std::optional<u32>, 3> parents = {1u, 2u, std::nullopt};
        for (usize index = 0; index < guids.size(); ++index) {
            ecs::archive_entry entry = {};
            put_component(entry, target.ids().guid, scene::guid{test_uuid(guids[index])});
            if (parents[index].has_value()) {
                const scene::parent link{ecs::entity::archive_local(*parents[index]), 0};
                put_component(entry, target.ids().parent, link);
            }
            built.archive.push_entry(std::move(entry));
        }
        // The root holds a reference to a live entity outside the archive, as keepExternalReferences leaves it.
        ecs::archive_entry holder = {};
        put_component(holder, target.ids().guid, scene::guid{test_uuid(24)});
        put_component(holder, holderId, test_entity_holder{outside, 9});
        built.archive.push_entry(std::move(holder));
        built.index_guids();

        // The walk repeats until no entry joins: the grandchild before its parent is found all the same.
        const std::vector<core::uuid> whole = {test_uuid(23), test_uuid(21), test_uuid(22)};
        CHECK(built.subtree_guids(test_uuid(23)) == whole);
        CHECK(built.subtree_guids(test_uuid(22)) == std::vector<core::uuid>{test_uuid(22), test_uuid(21)});

        const core::result<core::json::document> named = built.component_json(test_uuid(24), holderId, target);
        CONJURE_REQUIRE_OK(named);
        CHECK(named.value().root()["other"].as_string() == outsideGuid.to_string());
        CHECK(named.value().root()["weight"].as_u64() == 9);
        // Once the entity is gone, nothing in 'live' carries it.
        CONJURE_REQUIRE_OK(target.destroy_now(outside));
        const core::result<core::json::document> orphaned = built.component_json(test_uuid(24), holderId, target);
        CONJURE_REQUIRE_OK(orphaned);
        CHECK(orphaned.value().root()["other"].is_null());
    }

    TEST_CASE("scene_snapshot - has_component reports what each entity held at capture") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity fast = fixture.create("fast");
        const ecs::entity hidden = fixture.create("hidden");
        CONJURE_REQUIRE_OK(fixture.world.add<test_speed>(fast, test_speed{4.0f}));
        CONJURE_REQUIRE_OK(target.set_enabled(hidden, false));
        fixture.step();
        const core::uuid fastGuid = target.guid_of(fast).value();
        const core::uuid hiddenGuid = target.guid_of(hidden).value();
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        const scene::scene_snapshot &snapshot = captured.value();
        const ecs::component_id speed = fixture.registry.id_of<test_speed>();

        CHECK(snapshot.has_component(fastGuid, speed));
        CHECK_FALSE(snapshot.has_component(hiddenGuid, speed));
        CHECK(snapshot.has_component(fastGuid, target.ids().localTransform));
        // A tag counts; a TRANSIENT component is never captured.
        CHECK(snapshot.has_component(hiddenGuid, target.ids().disabled));
        CHECK_FALSE(snapshot.has_component(fastGuid, target.ids().disabled));
        CHECK_FALSE(snapshot.has_component(fastGuid, target.ids().worldTransform));
        CHECK_FALSE(snapshot.has_component(test_uuid(1), speed));
        CHECK_FALSE(snapshot.has_component(fastGuid, ecs::component_id{}));

        // Changes after the capture do not reach it.
        CONJURE_REQUIRE_OK(fixture.world.remove<test_speed>(fast));
        CHECK(snapshot.has_component(fastGuid, speed));
    }

    TEST_CASE("scene_snapshot - component_json of an unchanged component equals its live JSON") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::component_id handleId = register_handle_holder(fixture.registry);
        const ecs::entity anchor = fixture.create("anchor");
        const ecs::entity holder = fixture.create("holder", anchor);
        const ecs::entity loose = fixture.create("loose");
        CONJURE_REQUIRE_OK(fixture.world.add<test_entity_holder>(holder, test_entity_holder{anchor, 5}));
        CONJURE_REQUIRE_OK(fixture.world.add<test_entity_holder>(loose, test_entity_holder{}));
        REQUIRE(fixture.world.add_raw(holder, handleId).has_value());
        auto *handle = static_cast<handle_holder *>(fixture.world.get_raw(holder, handleId, true));
        REQUIRE(handle != nullptr);
        handle->target = loose;
        handle->extra = 12;
        const core::uuid holderGuid = target.guid_of(holder).value();
        const core::uuid looseGuid = target.guid_of(loose).value();
        const ecs::component_id entityHolder = fixture.registry.id_of<test_entity_holder>();
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        const scene::scene_snapshot &snapshot = captured.value();

        SUBCASE("a reflected entity field becomes the referenced entry's guid") {
            const core::result<core::json::document> before =
              snapshot.component_json(holderGuid, entityHolder, target);
            CONJURE_REQUIRE_OK(before);
            CHECK(before.value().root()["other"].as_string() == target.guid_of(anchor).value().to_string());
            CHECK(before.value().root()["weight"].as_u64() == 5);
            CHECK(before.value().to_string() == live_holder_json(target, holder));
            // A null reference stays null.
            const core::result<core::json::document> empty = snapshot.component_json(looseGuid, entityHolder, target);
            CONJURE_REQUIRE_OK(empty);
            CHECK(empty.value().root()["other"].is_null());
            CHECK(empty.value().to_string() == live_holder_json(target, loose));
            // A changed value no longer matches.
            fixture.world.get<test_entity_holder>(holder)->weight = 6;
            CHECK(before.value().to_string() != live_holder_json(target, holder));
        }
        SUBCASE("a serializer-owned form names the live entity, as the live component does") {
            const core::result<core::json::document> before = snapshot.component_json(holderGuid, handleId, target);
            CONJURE_REQUIRE_OK(before);
            CHECK(before.value().root()["target"].as_u64() == loose.to_u64());
            CHECK(before.value().to_string() == live_json(target, holder, handleId));
            handle->extra = 13;
            CHECK(before.value().to_string() != live_json(target, holder, handleId));
        }
        SUBCASE("a reference to an entity destroyed after the capture") {
            CONJURE_REQUIRE_OK(target.destroy_now(loose));
            CONJURE_REQUIRE_OK(target.destroy_now(anchor));
            CHECK(fixture.world.entity_count() == 0);
            // The reflected form still names the entry the snapshot restores; the serializer-owned form has no live
            // entity to name.
            const core::result<core::json::document> reflected =
              snapshot.component_json(holderGuid, entityHolder, target);
            CONJURE_REQUIRE_OK(reflected);
            CHECK(reflected.value().root()["other"].is_string());
            const core::result<core::json::document> owned = snapshot.component_json(holderGuid, handleId, target);
            CONJURE_REQUIRE_OK(owned);
            CHECK(owned.value().root()["target"].as_u64() == ecs::NULL_ENTITY.to_u64());
            CHECK(owned.value().root()["extra"].as_u64() == 12);
            // After the restore both forms match the live components again.
            CONJURE_REQUIRE_OK(scene::restore(target, snapshot));
            const ecs::entity restored = target.find_guid(holderGuid);
            REQUIRE(target.contains(restored));
            CHECK(live_holder_json(target, restored) == reflected.value().to_string());
            const core::result<core::json::document> again = snapshot.component_json(holderGuid, handleId, target);
            CONJURE_REQUIRE_OK(again);
            CHECK(again.value().to_string() == live_json(target, restored, handleId));
        }
    }

    TEST_CASE("scene_snapshot - component_json refuses what the snapshot does not hold") {
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        const ecs::entity plain = fixture.create("plain");
        const ecs::entity hidden = fixture.create("hidden");
        CONJURE_REQUIRE_OK(target.set_enabled(hidden, false));
        fixture.step();
        const core::uuid plainGuid = target.guid_of(plain).value();
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);
        const scene::scene_snapshot &snapshot = captured.value();

        CONJURE_CHECK_ERROR(
          snapshot.component_json(test_uuid(9), target.ids().localTransform, target),
          scene_error::GUID_NOT_FOUND
        );
        CONJURE_CHECK_ERROR(
          snapshot.component_json(plainGuid, fixture.registry.id_of<test_speed>(), target),
          ecs::ecs_error::COMPONENT_NOT_PRESENT
        );
        CONJURE_CHECK_ERROR(
          snapshot.component_json(plainGuid, ecs::component_id{200}, target),
          ecs::ecs_error::UNKNOWN_COMPONENT
        );
        // A tag reads as an empty object; a plain component as its serialised fields.
        const core::result<core::json::document> tag =
          snapshot.component_json(target.guid_of(hidden).value(), target.ids().disabled, target);
        CONJURE_REQUIRE_OK(tag);
        CHECK(tag.value().to_string() == "{}");
        const core::result<core::json::document> name = snapshot.component_json(plainGuid, target.ids().name, target);
        CONJURE_REQUIRE_OK(name);
        CHECK(name.value().root()["value"].as_string() == "plain");
    }

    TEST_CASE("regression - #424 a snapshot is restored after a C# struct of it was redefined") {
        // A reload while playing: the snapshot of before Play still has the struct's old bytes.
        scene_fixture fixture = {};
        scene::scene &target = fixture.active();
        ecs::dynamic_component_desc desc = {};
        desc.name = core::string_id("Game.Health");
        desc.size = 4;
        desc.alignment = 4;
        const std::array<ecs::dynamic_field_desc, 1> before = {
            ecs::dynamic_field_desc{core::string_id::intern("points"), core::reflect::type_id_of<i32>(), 0},
        };
        desc.fields = before;
        const core::result<ecs::component_id> id = fixture.registry.register_dynamic(desc);
        CONJURE_REQUIRE_OK(id);
        const ecs::entity holder = fixture.create("holder");
        const core::uuid guid = target.guid_of(holder).value();
        const i32 points = 42;
        CONJURE_REQUIRE_OK(
          fixture.world.add_raw(holder, id.value(), std::as_bytes(std::span<const i32>(&points, 1)))
        );
        const core::result<scene::scene_snapshot> captured = scene::capture(target);
        CONJURE_REQUIRE_OK(captured);

        const std::array<ecs::dynamic_field_desc, 2> after = {
            ecs::dynamic_field_desc{core::string_id::intern("armour"), core::reflect::type_id_of<i32>(), 0},
            ecs::dynamic_field_desc{core::string_id::intern("points"), core::reflect::type_id_of<i32>(), 4},
        };
        desc.fields = after;
        desc.size = 8;
        CONJURE_REQUIRE_OK(fixture.world.remove_from_all(id.value()));
        CONJURE_REQUIRE_OK(fixture.registry.redefine_dynamic(id.value(), desc));

        const core::result<core::json::document> json = captured.value().component_json(guid, id.value(), target);
        CONJURE_REQUIRE_OK(json);
        CHECK(json.value().root()["points"].as_i64() == 42);
        CHECK(json.value().root()["armour"].as_i64(-1) == 0);
        CONJURE_REQUIRE_OK(scene::restore(target, captured.value()));
        const ecs::entity restored = target.find_guid(guid);
        REQUIRE(target.contains(restored));
        const void *raw = std::as_const(fixture.world).get_raw(restored, id.value());
        REQUIRE(raw != nullptr);
        std::array<i32, 2> values = {};
        std::memcpy(values.data(), raw, sizeof(values));
        CHECK(values == std::array<i32, 2>{0, 42});
    }
}
