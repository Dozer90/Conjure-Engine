#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "scripting_test_support.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_fields.h"
#include "conjure/scripting/script_runtime.h"

#include <array>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    [[nodiscard]] script_entry make_entry(u64 classHash, std::string_view fieldsJson = "{}") {
        script_entry entry = {};
        entry.classHash = classHash;
        entry.fields = json(fieldsJson);
        return entry;
    }

    /// <summary>
    /// Game.Linked: target is an entity, links a list of entities, count a whole number.
    /// </summary>
    [[nodiscard]] script_class_info linked_class() {
        return make_class("Game.Linked", {}, {
          make_field("target", script_field_kind::ENTITY, "0"),
          make_field("links", script_field_kind::LIST, "[]", script_field_kind::ENTITY),
          make_field("count", script_field_kind::INT64, "0"),
        });
    }

    /// <summary>
    /// The text a scene file or a prefab holds of these entities.
    /// </summary>
    [[nodiscard]] std::string captured(
      scripting_fixture &fixture,
      std::span<const ecs::entity> entities,
      ecs::archive_options options = {}
    ) {
        core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(fixture.world, entities, options);
        CONJURE_REQUIRE_OK(archive);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::write_archive_json(archive.value(), out));
        return out.finish();
    }

    /// <summary>
    /// Loads such a text into the fixture's world: the new entities, in the order of the text.
    /// </summary>
    [[nodiscard]] std::vector<ecs::entity> loaded(
      scripting_fixture &fixture,
      const std::string &text,
      ecs::archive_source source = ecs::archive_source::SESSION
    ) {
        const auto document = json(text);
        const auto read = [&]() {
            return ecs::read_archive_json(document.root(), fixture.registry, source);
        };
        std::optional<core::result<ecs::entity_archive>> background = {};
        if (source == ecs::archive_source::PERSISTED) {
            core::jobs::dedicated_thread worker("archive-load", [&](std::stop_token) {
                background.emplace(read());
            });
            worker.join();
            REQUIRE(background.has_value());
        }
        auto parsed = background.has_value() ? std::move(*background) : read();
        CONJURE_REQUIRE_OK(parsed);
        const std::shared_ptr<const ecs::entity_archive> shared =
          std::make_shared<const ecs::entity_archive>(std::move(parsed).value());
        std::vector<ecs::entity> roots(1);
        std::vector<ecs::entity> created = {};
        CONJURE_REQUIRE_OK(fixture.world.instantiate_batch(shared, roots, nullptr, &created));
        return created;
    }

    /// <summary>
    /// The fields of an entity's only script.
    /// </summary>
    [[nodiscard]] core::json::document script_fields_of(scripting_fixture &fixture, ecs::entity entity) {
        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 1);
        return core::json::document::from_value(fixture.runtime.entry(scripts[0])->fields.root());
    }
}

TEST_SUITE("scripting/script_component") {

    TEST_CASE("script_component - is trivially copyable and 4 bytes") {
        CHECK(sizeof(script_component) == 4);
        CHECK(std::is_trivially_copyable_v<script_component>);
        CHECK(std::is_standard_layout_v<script_component>);
        const script_component empty = {};
        CHECK(empty.setHandle == INVALID_SET_HANDLE);
        CHECK(INVALID_SET_HANDLE == 0);
        CHECK(INVALID_SLOT == -1);
        CHECK(ecs::component_name<script_component>::VALUE == SCRIPT_COMPONENT_NAME);
    }

    TEST_CASE("script_store - add and remove entries") {
        script_store store = {};
        const u32 handle = store.create_set(ecs::entity{3, 1});
        CHECK(handle != INVALID_SET_HANDLE);
        CHECK(store.size() == 1);
        REQUIRE(store.find(handle) != nullptr);
        CHECK(store.find(handle)->owner == ecs::entity{3, 1});
        CHECK(store.find(handle)->entries.empty());

        const script_entry_id first = store.add_entry(handle, make_entry(11, R"({"a":1})"));
        const script_entry_id second = store.add_entry(handle, make_entry(22));
        REQUIRE(first.is_valid());
        REQUIRE(second.is_valid());
        CHECK(first.entryIndex == 0);
        CHECK(second.entryIndex == 1);
        CHECK(first.setHandle == handle);
        REQUIRE(store.find_entry(first) != nullptr);
        CHECK(store.find_entry(first)->classHash == 11);
        CHECK(store.find_entry(first)->fields.root()["a"].as_i64() == 1);
        CHECK_FALSE(store.find_entry(first)->is_live());

        CHECK(store.remove_entry(first));
        CHECK(store.find(handle)->entries.size() == 1);
        CHECK(store.find_entry(first)->classHash == 22);     // the second entry shifted into index 0
        CHECK(store.find_entry(second) == nullptr);
        CHECK_FALSE(store.remove_entry(second));
        CHECK_FALSE(store.add_entry(INVALID_SET_HANDLE, make_entry(1)).is_valid());
        CHECK(store.find_entry({}) == nullptr);
    }

    TEST_CASE("script_store - an exact class already in the set takes no second slot") {
        script_store store = {};
        const u32 handle = store.create_set({});
        REQUIRE(store.add_entry(handle, make_entry(17)).is_valid());
        CHECK_FALSE(store.add_entry(handle, make_entry(17)).is_valid());
        CHECK(store.add_entry(handle, make_entry(29)).entryIndex == 1);
        CHECK(store.find(handle)->entries.size() == 2);
    }

    TEST_CASE("script_component - old files load the first missing or disabled copy with one named warning") {
        scripting_fixture fixture = {};
        std::string third = R"({"class":"Game.Motor","fields":{"speed":9}},)";
        auto source = ecs::archive_source::PERSISTED;
        SUBCASE("on the worker") {}
        SUBCASE("on the main thread") {
            source = ecs::archive_source::SESSION;
        }
        SUBCASE("with only one copy too many") {
            third.clear();
        }
        const std::string text =
          R"({"entities":[{"components":{"conjure.scene.name":{"value":"Cart"},)"
          R"("conjure.scripting.script_component":{"scripts":[)"
          R"({"class":"Game.Motor","enabled":false,"fields":{"speed":7}},)"
          R"({"class":"Game.Motor","fields":{"speed":8}},)" + third +
          R"({"class":"Game.Horn"}]}}}]})";
        log_capture logs = {};
        const auto copies = loaded(fixture, text, source);
        REQUIRE(copies.size() == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "'Cart' has the script 'Game.Motor' more than once"));
        const auto ids = fixture.runtime.scripts_of(copies[0]);
        REQUIRE(ids.size() == 2);
        const auto &first = CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(ids.front()));
        CHECK(first.fields.root()["speed"].as_i64() == 7);
        CHECK(first.has_flag(script_entry_flags::SWITCHED_OFF));
        CHECK_FALSE(fixture.runtime.add_script(copies[0], "Game.Motor", {}).is_valid());
        const auto saved = captured(fixture, copies);
        CHECK(saved.find("Game.Horn") != std::string::npos);
        CHECK(saved.find("Game.Motor") != std::string::npos);
        CHECK(saved.find("Game.Motor") == saved.rfind("Game.Motor"));
    }

    TEST_CASE("script_store - eight scripts per entity at most") {
        log_capture logs = {};
        script_store store = {};
        const u32 handle = store.create_set({});
        for (u32 index = 0; index < MAX_SCRIPTS_PER_ENTITY; ++index) {
            CAPTURE(index);
            CHECK(store.add_entry(handle, make_entry(index + 1)).is_valid());
        }
        CHECK_FALSE(store.add_entry(handle, make_entry(99)).is_valid());
        CHECK(store.find(handle)->entries.size() == MAX_SCRIPTS_PER_ENTITY);
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("script_store - set handle is invalid after free and never reused as-is") {
        script_store store = {};
        const u32 handle = store.create_set({});
        CHECK(store.contains(handle));
        CHECK(store.free_set(handle));
        CHECK_FALSE(store.contains(handle));
        CHECK(store.find(handle) == nullptr);
        CHECK_FALSE(store.free_set(handle));
        CHECK(store.size() == 0);

        const u32 reused = store.create_set({});
        CHECK(script_store::handle_index(reused) == script_store::handle_index(handle));
        CHECK(reused != handle);
        CHECK(script_store::handle_generation(reused) == script_store::handle_generation(handle) + 1);
        CHECK(store.find(handle) == nullptr);
        CHECK(store.find(reused) != nullptr);
        CHECK_FALSE(store.free_set(INVALID_SET_HANDLE));
        CHECK(store.find(script_store::make_handle(500, 1)) == nullptr);
        CHECK(script_store::make_handle(5, 3) == ((3u << 20) | 5u));
        CHECK(script_store::handle_generation(script_store::make_handle(5, 0xFFF)) == 0xFFF);
    }

    TEST_CASE("script_component - copies at the live set limit report the capacity once") {
        scripting_fixture fixture = {};
        script_store &store = fixture.runtime.store();
        const script_component source = {store.create_set({})};
        REQUIRE(store.add_entry(source.setHandle, make_entry(42)).is_valid());
        u32 last = INVALID_SET_HANDLE;
        for (u32 index = 1; index < script_store::MAX_SETS; ++index) {
            last = store.create_set({});
        }
        REQUIRE(store.size() == script_store::MAX_SETS);
        const auto ops = script_component_ops();
        script_component copy = {};
        log_capture logs = {};
        logs.allow_errors();
        {
            expect_assert guard = {};
            ops.copy(&copy, &source, 1);
            CHECK(copy.setHandle == INVALID_SET_HANDLE);
            ops.copy(&copy, &source, 1);
            CHECK(copy.setHandle == INVALID_SET_HANDLE);
        }
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, std::to_string(script_store::MAX_SETS)));
        REQUIRE(store.free_set(last));
        ops.copy(&copy, &source, 1);
        CHECK(store.contains(copy.setHandle));
        CHECK(copy.setHandle != source.setHandle);
        ops.destruct(&copy, 1);
    }

    TEST_CASE("script_store - reverse map follows slots through map, unmap and remove") {
        script_store store = {};
        const u32 handle = store.create_set({});
        const script_entry_id first = store.add_entry(handle, make_entry(1));
        const script_entry_id second = store.add_entry(handle, make_entry(2));
        const script_entry_id third = store.add_entry(handle, make_entry(3));
        store.map_slot(10, first);
        store.map_slot(11, second);
        store.map_slot(12, third);
        CHECK(store.mapped_slot_count() == 3);
        CHECK(store.find_entry(second)->managedSlot == 11);
        CHECK(store.resolve_slot(11) == second);
        CHECK_FALSE(store.resolve_slot(99).has_value());
        CHECK_FALSE(store.resolve_slot(-1).has_value());

        CHECK(store.remove_entry(first));
        CHECK(store.mapped_slot_count() == 2);
        CHECK_FALSE(store.resolve_slot(10).has_value());
        REQUIRE(store.resolve_slot(11).has_value());
        CHECK(store.resolve_slot(11)->entryIndex == 0);
        CHECK(store.find_entry(*store.resolve_slot(11))->classHash == 2);
        CHECK(store.resolve_slot(12)->entryIndex == 1);
        CHECK(store.find_entry(*store.resolve_slot(12))->classHash == 3);

        store.unmap_slot(12);
        CHECK_FALSE(store.resolve_slot(12).has_value());
        CHECK(store.find_entry(*store.resolve_slot(11))->is_live());
        CHECK_FALSE(store.find(handle)->entries[1].is_live());
        store.unmap_slot(-5);
        store.unmap_slot(1000);

        CHECK(store.free_set(handle));
        CHECK(store.mapped_slot_count() == 0);
        CHECK_FALSE(store.resolve_slot(11).has_value());
    }

    TEST_CASE("script_store - mapped_slot_count follows map, remap, unmap, remove_entry, free_set and clear") {
        script_store store = {};
        // The counter must always equal the number of valid records in the reverse map.
        const auto validRecords = [&store]() {
            usize valid = 0;
            for (i32 slot = 0; slot < 16; ++slot) {
                if (store.resolve_slot(slot).has_value()) {
                    ++valid;
                }
            }
            return valid;
        };
        const u32 handle = store.create_set({});
        const script_entry_id first = store.add_entry(handle, make_entry(1));
        const script_entry_id second = store.add_entry(handle, make_entry(2));
        const script_entry_id third = store.add_entry(handle, make_entry(3));
        CHECK(store.mapped_slot_count() == 0);

        store.map_slot(4, first);
        store.map_slot(5, second);
        CHECK(store.mapped_slot_count() == 2);
        store.map_slot(5, second);                  // the same mapping again
        CHECK(store.mapped_slot_count() == 2);
        store.map_slot(5, third);                   // slot 5 now names the third entry; the second still claims it
        CHECK(store.mapped_slot_count() == 2);
        CHECK(store.mapped_slot_count() == validRecords());

        store.unmap_slot(5);
        CHECK(store.mapped_slot_count() == 1);
        store.unmap_slot(5);                        // nothing left to unmap
        store.unmap_slot(12);                       // never mapped
        CHECK(store.mapped_slot_count() == 1);
        CHECK(store.mapped_slot_count() == validRecords());

        // Removing the first entry unmaps slot 4 and shifts the second down, whose stale claim on slot 5 is
        // written back into the reverse map.
        REQUIRE(store.find(handle)->entries[1].is_live());
        CHECK(store.remove_entry(first));
        CHECK(store.mapped_slot_count() == 1);
        CHECK(store.mapped_slot_count() == validRecords());
        REQUIRE(store.resolve_slot(5).has_value());
        CHECK(store.resolve_slot(5)->entryIndex == 0);
        CHECK(store.find_entry(*store.resolve_slot(5))->classHash == 2);

        CHECK(store.free_set(handle));
        CHECK(store.mapped_slot_count() == 0);
        CHECK(store.mapped_slot_count() == validRecords());

        const u32 other = store.create_set({});
        store.map_slot(9, store.add_entry(other, make_entry(4)));
        store.map_slot(10, store.add_entry(other, make_entry(5)));
        CHECK(store.mapped_slot_count() == 2);
        store.clear();
        CHECK(store.mapped_slot_count() == 0);
        CHECK(store.mapped_slot_count() == validRecords());
    }

    TEST_CASE("script_store - clone_set deep copies entries without slots") {
        script_store store = {};
        const u32 source = store.create_set(ecs::entity{1, 1});
        const script_entry_id id = store.add_entry(source, make_entry(7, R"({"hp": 3})"));
        store.map_slot(4, id);
        store.find_entry(id)->flags =
          script_entry_flags::CREATED | script_entry_flags::STARTED | script_entry_flags::CLASS_MISSING;
        store.find_entry(id)->entityFields = {"buddy"};

        const u32 copy = store.clone_set(source, ecs::entity{2, 1});
        REQUIRE(copy != INVALID_SET_HANDLE);
        CHECK(copy != source);
        const script_set *cloned = store.find(copy);
        REQUIRE(cloned != nullptr);
        CHECK(cloned->owner == ecs::entity{2, 1});
        REQUIRE(cloned->entries.size() == 1);
        CHECK(cloned->entries[0].classHash == 7);
        CHECK(cloned->entries[0].fields.root()["hp"].as_i64() == 3);
        CHECK(cloned->entries[0].entityFields == std::vector<std::string>{"buddy"});
        CHECK_FALSE(cloned->entries[0].is_live());
        CHECK(cloned->entries[0].has_flag(script_entry_flags::CLASS_MISSING));
        CHECK_FALSE(cloned->entries[0].has_flag(script_entry_flags::STARTED));
        CHECK_FALSE(cloned->entries[0].has_flag(script_entry_flags::CREATED));     // a copy runs OnCreate
        CHECK(store.find_entry(id)->is_live());
        CHECK(store.clone_set(INVALID_SET_HANDLE) == INVALID_SET_HANDLE);

        u32 visited = 0;
        store.for_each_set([&visited](u32, script_set &) {
            ++visited;
        });
        CHECK(visited == 2);
        store.clear();
        CHECK(store.size() == 0);
        CHECK(store.mapped_slot_count() == 0);
    }

    TEST_CASE("register_script_component - registers once with custom copy and destruct hooks") {
        ecs::component_registry registry = {};
        const core::result<ecs::component_id> first = register_script_component(registry);
        CONJURE_REQUIRE_OK(first);
        const core::result<ecs::component_id> second = register_script_component(registry);
        CONJURE_REQUIRE_OK(second);
        CHECK(first.value() == second.value());
        CHECK(registry.id_of<script_component>() == first.value());
        const ecs::component_info &info = registry.info(first.value());
        CHECK(info.size == 4);
        CHECK(info.alignment == 4);
        CHECK_FALSE(info.is_trivial());
        CHECK_FALSE(info.is_tag());
        CHECK(info.ops.copy != nullptr);
        CHECK(info.ops.destruct != nullptr);
        CHECK(info.ops.relocate == nullptr);
        CHECK(info.ops.constructDefault == nullptr);
        const ecs::component_ops ops = script_component_ops();
        CHECK(ops.copy == info.ops.copy);
        const ecs::component_serializer serializer = script_component_serializer();
        CHECK(serializer.writeJson != nullptr);
        CHECK(serializer.readJson != nullptr);
        CHECK(serializer.remapEntities != nullptr);
    }

    TEST_CASE("script_component - copying an entity deep copies the script set through the runtime") {
        scripting_fixture fixture = {};
        const ecs::entity source = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(source, 77, json(R"({"hp": 9})").root());
        REQUIRE(id.is_valid());

        const std::array<ecs::entity, 1> captured = {source};
        core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(fixture.world, captured);
        CONJURE_REQUIRE_OK(archive);
        const std::shared_ptr<const ecs::entity_archive> shared =
          std::make_shared<const ecs::entity_archive>(std::move(archive).value());
        const core::result<ecs::entity> copy = fixture.world.instantiate(shared);
        CONJURE_REQUIRE_OK(copy);

        const script_component *original = std::as_const(fixture.world).get<script_component>(source);
        const script_component *duplicate = std::as_const(fixture.world).get<script_component>(copy.value());
        REQUIRE(original != nullptr);
        REQUIRE(duplicate != nullptr);
        CHECK(original->setHandle != duplicate->setHandle);
        const script_set *copiedSet = fixture.runtime.store().find(duplicate->setHandle);
        REQUIRE(copiedSet != nullptr);
        CHECK(copiedSet->owner == copy.value());
        REQUIRE(copiedSet->entries.size() == 1);
        CHECK(copiedSet->entries[0].classHash == 77);
        CHECK(copiedSet->entries[0].fields.root()["hp"].as_i64() == 9);
        CHECK(fixture.runtime.store().size() == 3);     // source, archive copy, instantiated copy

        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(copy.value()));
        CHECK(fixture.runtime.store().find(duplicate->setHandle) == nullptr);
        CHECK(fixture.runtime.store().find(original->setHandle) != nullptr);
    }

    TEST_CASE("script_component - hooks without a runtime drop scripts instead of crashing") {
        log_capture logs = {};
        REQUIRE(script_runtime::active() == nullptr);
        script_component source = {};
        source.setHandle = script_store::make_handle(1, 1);
        script_component target = {};
        script_component_ops().copy(&target, &source, 1);
        CHECK(target.setHandle == INVALID_SET_HANDLE);
        CHECK(logs.count(core::log_level::WARN) == 1);
        script_component_ops().destruct(&source, 1);
        CHECK(source.setHandle == INVALID_SET_HANDLE);

        core::json::writer out = {};
        CONJURE_CHECK_OK(script_component_serializer().writeJson(&source, out));
        CHECK(out.finish() == R"({"scripts":[]})");
        const core::json::document in = json(R"({"scripts":[]})");
        CONJURE_CHECK_ERROR(
          script_component_serializer().readJson(&target, in.root()),
          core::error_code::INVALID_STATE
        );
        script_component_serializer().remapEntities(&target, ecs::entity_remap());
    }

    TEST_CASE("script_component - writing a set without a runtime fails instead of dropping its scripts") {
        REQUIRE(script_runtime::active() == nullptr);
        script_component source = {};
        source.setHandle = script_store::make_handle(1, 1);
        core::json::writer out = {};
        CONJURE_CHECK_ERROR(script_component_serializer().writeJson(&source, out), core::error_code::INVALID_STATE);

        // A component without a set has nothing to lose: it still writes the empty form.
        const script_component empty = {};
        core::json::writer emptyOut = {};
        CONJURE_CHECK_OK(script_component_serializer().writeJson(&empty, emptyOut));
        CHECK(emptyOut.finish() == R"({"scripts":[]})");
    }

    TEST_CASE("script_component - the serializer writes and reads the script set") {
        scripting_fixture fixture = {};
        fixture.load_fake_classes({make_class("Game.Linked", {}, {
          make_field("target", script_field_kind::ENTITY, "0"),
          make_field("hp", script_field_kind::INT32, "1"),
        })});
        const ecs::entity owner = fixture.create_entity();
        const ecs::entity friendEntity = fixture.create_entity();
        core::json::document fields = core::json::document::object();
        fields.set("target", friendEntity.to_u64());
        fields.set("hp", 5);
        const script_entry_id id = fixture.runtime.add_script(owner, hash_of("Game.Linked"), fields.root());
        REQUIRE(id.is_valid());

        const script_component *component = std::as_const(fixture.world).get<script_component>(owner);
        REQUIRE(component != nullptr);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(script_component_serializer().writeJson(component, out));
        const core::json::document written = json(out.finish());
        REQUIRE(written.root()["scripts"].size() == 1);
        CHECK(written.root()["scripts"][0]["class"].as_string() == "Game.Linked");
        CHECK(written.root()["scripts"][0]["hash"].as_u64() == hash_of("Game.Linked"));
        CHECK(written.root()["scripts"][0]["fields"]["hp"].as_i64() == 5);

        // Reading into a zero handle creates a new set; the owner is adopted by the ADDED observer later.
        script_component fresh = {};
        CONJURE_REQUIRE_OK(script_component_serializer().readJson(&fresh, written.root()));
        REQUIRE(fresh.setHandle != INVALID_SET_HANDLE);
        const script_set *readSet = fixture.runtime.store().find(fresh.setHandle);
        REQUIRE(readSet != nullptr);
        CHECK(readSet->owner.is_null());
        REQUIRE(readSet->entries.size() == 1);
        CHECK(readSet->entries[0].classHash == hash_of("Game.Linked"));
        CHECK(entity_from_json(readSet->entries[0].fields.root()["target"]) == friendEntity);

        // Remapping: a real target that is a remap target becomes archive-local, and back again.
        ecs::entity_remap map(std::vector<ecs::entity>{friendEntity});
        script_component_serializer().remapEntities(&fresh, map);
        CHECK(entity_from_json(readSet->entries[0].fields.root()["target"]) == ecs::entity::archive_local(0));
        script_component_serializer().remapEntities(&fresh, map);
        CHECK(entity_from_json(readSet->entries[0].fields.root()["target"]) == friendEntity);

        // Malformed input is refused and the set untouched.
        const core::json::document bad = json(R"({"scripts":[{"fields":{}}]})");
        CONJURE_CHECK_ERROR(
          script_component_serializer().readJson(&fresh, bad.root()),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(readSet->entries.size() == 1);
        const core::json::document notObject = json(R"([1])");
        CONJURE_CHECK_ERROR(
          script_component_serializer().readJson(&fresh, notObject.root()),
          core::error_code::INVALID_ARGUMENT
        );
        script_component_ops().destruct(&fresh, 1);
        CHECK(fixture.runtime.store().find(fresh.setHandle) == nullptr);
    }

    TEST_CASE("script_component - the serializer keeps entityFields sorted and once and refuses a malformed list") {
        scripting_fixture fixture = {};
        script_component component = {};
        const core::json::document marked =
          json(R"({"scripts":[{"hash":5,"entityFields":["links","link","links"],"fields":{"link":0}}]})");
        CONJURE_REQUIRE_OK(script_component_serializer().readJson(&component, marked.root()));
        const script_set *set = fixture.runtime.store().find(component.setHandle);
        REQUIRE(set != nullptr);
        REQUIRE(set->entries.size() == 1);
        CHECK(set->entries[0].entityFields == std::vector<std::string>{"link", "links"});

        core::json::writer out = {};
        CONJURE_REQUIRE_OK(script_component_serializer().writeJson(&component, out));
        const core::json::document written = json(out.finish());
        const core::json::value names = written.root()["scripts"][0]["entityFields"];
        REQUIRE(names.size() == 2);
        CHECK(names[0].as_string() == "link");
        CHECK(names[1].as_string() == "links");

        SUBCASE("an entry without marks writes no entityFields") {
            const core::json::document plain = json(R"({"scripts":[{"hash":5,"fields":{}}]})");
            CONJURE_REQUIRE_OK(script_component_serializer().readJson(&component, plain.root()));
            core::json::writer plainOut = {};
            CONJURE_REQUIRE_OK(script_component_serializer().writeJson(&component, plainOut));
            const core::json::document plainWritten = json(plainOut.finish());
            CHECK_FALSE(plainWritten.root()["scripts"][0]["entityFields"].is_valid());
        }
        SUBCASE("an empty list marks nothing and writes no entityFields") {
            const core::json::document empty = json(R"({"scripts":[{"hash":5,"entityFields":[],"fields":{}}]})");
            CONJURE_REQUIRE_OK(script_component_serializer().readJson(&component, empty.root()));
            CHECK(fixture.runtime.store().find(component.setHandle)->entries[0].entityFields.empty());
            core::json::writer emptyOut = {};
            CONJURE_REQUIRE_OK(script_component_serializer().writeJson(&component, emptyOut));
            const core::json::document emptyWritten = json(emptyOut.finish());
            CHECK_FALSE(emptyWritten.root()["scripts"][0]["entityFields"].is_valid());
        }
        SUBCASE("a list that is null or not an array, a name that is not a string and an empty name are refused") {
            constexpr std::array<std::string_view, 4> MALFORMED = {
              R"({"scripts":[{"hash":5,"entityFields":null,"fields":{}}]})",
              R"({"scripts":[{"hash":5,"entityFields":"link","fields":{}}]})",
              R"({"scripts":[{"hash":5,"entityFields":[1],"fields":{}}]})",
              R"({"scripts":[{"hash":5,"entityFields":[""],"fields":{}}]})",
            };
            for (const std::string_view text : MALFORMED) {
                CAPTURE(text);
                CONJURE_CHECK_ERROR(
                  script_component_serializer().readJson(&component, json(text).root()),
                  core::error_code::INVALID_ARGUMENT
                );
                // The set is untouched by a refused document.
                CHECK(fixture.runtime.store().find(component.setHandle)->entries[0].entityFields.size() == 2);
            }
        }
        script_component_ops().destruct(&component, 1);
    }

    TEST_CASE("regression - #424 a script whose class is not loaded keeps the class's name") {
        scripting_fixture fixture = {};
        const u64 gone = hash_of("Game.Gone");
        const auto rewritten = [](std::string_view text) {
            script_component component = {};
            CONJURE_REQUIRE_OK(script_component_serializer().readJson(&component, json(text).root()));
            // Through a copy, as a scene's archive reaches the world.
            script_component copy = {};
            script_component_ops().copy(&copy, &component, 1);
            core::json::writer out = {};
            CONJURE_REQUIRE_OK(script_component_serializer().writeJson(&copy, out));
            script_component_ops().destruct(&component, 1);
            script_component_ops().destruct(&copy, 1);
            return json(out.finish());
        };
        SUBCASE("beside its hash") {
            const core::json::document written =
              rewritten(std::format(R"({{"scripts":[{{"class":"Game.Gone","hash":{},"fields":{{}}}}]}})", gone));
            CHECK(written.root()["scripts"][0]["class"].as_string() == "Game.Gone");
            CHECK(written.root()["scripts"][0]["hash"].as_u64() == gone);
        }
        SUBCASE("alone") {
            const core::json::document written = rewritten(R"({"scripts":[{"class":"Game.Gone","fields":{}}]})");
            CHECK(written.root()["scripts"][0]["class"].as_string() == "Game.Gone");
            CHECK(written.root()["scripts"][0]["hash"].as_u64() == gone);
        }
        SUBCASE("a name that does not fit the hash is dropped, the hash stays") {
            const core::json::document written =
              rewritten(std::format(R"({{"scripts":[{{"class":"Game.Other","hash":{},"fields":{{}}}}]}})", gone));
            CHECK(written.root()["scripts"][0]["class"].as_string().empty());
            CHECK(written.root()["scripts"][0]["hash"].as_u64() == gone);
        }
        SUBCASE("a loaded class gives its name to an entry that has only the hash") {
            fixture.load_fake_classes({make_class("Game.Gone", {}, {})});
            const core::json::document written =
              rewritten(std::format(R"({{"scripts":[{{"class":"","hash":{},"fields":{{}}}}]}})", gone));
            CHECK(written.root()["scripts"][0]["class"].as_string() == "Game.Gone");
        }
    }

    TEST_CASE("regression - #424 entity references stay right through a load and a save without the class") {
        const script_class_info linked = linked_class();
        // Saved with the class: the class says which fields are references, so the file lists none.
        std::string text = {};
        {
            scripting_fixture fixture = {};
            fixture.load_fake_classes({linked});
            const ecs::entity holder = fixture.create_entity();
            const ecs::entity target = fixture.create_entity();
            core::json::document fields = core::json::document::object();
            fields.set("target", target.to_u64());
            fields.set("links", core::json::array({target.to_u64(), 0, holder.to_u64()}));
            fields.set("count", -1);
            REQUIRE(fixture.runtime.add_script(holder, linked.hash, fields.root()).is_valid());
            text = captured(fixture, std::array<ecs::entity, 2>{holder, target});
            CHECK(text.find("entityFields") == std::string::npos);
        }

        // Opened without it. A new entity goes before the others, so every archive index moves with the save.
        std::string moved = {};
        {
            scripting_fixture fixture = {};
            const std::vector<ecs::entity> created = loaded(fixture, text);
            REQUIRE(created.size() == 2);
            const core::json::document script = script_fields_of(fixture, created[0]);
            const core::json::value fields = script.root();
            CHECK(entity_from_json(fields["target"]) == created[1]);
            CHECK(entity_from_json(fields["links"][0]) == created[1]);
            CHECK(entity_from_json(fields["links"][1]).is_null());
            CHECK(entity_from_json(fields["links"][2]) == created[0]);
            CHECK(fields["count"].as_i64() == -1);
            const ecs::entity added = fixture.create_entity();
            moved = captured(fixture, std::array<ecs::entity, 3>{added, created[0], created[1]});
        }

        // Opened with the class again: the same entities, and nothing of the detour is left in the next save.
        scripting_fixture fixture = {};
        fixture.load_fake_classes({linked});
        const std::vector<ecs::entity> created = loaded(fixture, moved);
        REQUIRE(created.size() == 3);
        const core::json::document script = script_fields_of(fixture, created[1]);
        const core::json::value fields = script.root();
        CHECK(entity_from_json(fields["target"]) == created[2]);
        CHECK(entity_from_json(fields["links"][0]) == created[2]);
        CHECK(entity_from_json(fields["links"][1]).is_null());
        CHECK(entity_from_json(fields["links"][2]) == created[1]);
        CHECK(fields["count"].as_i64() == -1);
        CHECK(captured(fixture, std::array<ecs::entity, 2>{created[1], created[2]}) == text);
    }

    TEST_CASE("regression - #424 a list of references with a deleted or outside entity in it stays right without the "
              "class") {
        // A session archive still has the mix of local and real ids that older files held. That one real id
        // hid the references beside it.
        std::string text = {};
        ecs::entity gone = {};
        {
            scripting_fixture fixture = {};
            fixture.load_fake_classes({linked_class()});
            const ecs::entity holder = fixture.create_entity();
            const ecs::entity target = fixture.create_entity();
            for (int count = 0; count < 5; ++count) {
                gone = fixture.create_entity();
            }
            core::json::document fields = core::json::document::object();
            fields.set("links", core::json::array({gone.to_u64(), target.to_u64()}));
            REQUIRE(fixture.runtime.add_script(holder, hash_of("Game.Linked"), fields.root()).is_valid());
            text = captured(fixture, std::array<ecs::entity, 2>{holder, target}, {.keepExternalReferences = true});
        }
        constexpr std::string_view MARK = R"("entityFields":["links"],)";
        const usize mark = text.find(MARK);
        SUBCASE("a file that marks the list") {
            CHECK(mark != std::string::npos);
        }
        SUBCASE("a file written before lists were marked") {
            if (mark != std::string::npos) {
                text.erase(mark, MARK.size());
            }
        }

        {
            scripting_fixture fixture = {};
            const auto created = loaded(fixture, text, ecs::archive_source::PERSISTED);
            REQUIRE(created.size() == 2);
            const core::json::document fields = script_fields_of(fixture, created[0]);
            CHECK(entity_from_json(fields.root()["links"][0]).is_null());
            CHECK(entity_from_json(fields.root()["links"][1]) == created[1]);
        }

        std::string moved = {};
        {
            scripting_fixture fixture = {};
            const std::vector<ecs::entity> created = loaded(fixture, text);
            REQUIRE(created.size() == 2);
            const core::json::document fields = script_fields_of(fixture, created[0]);
            CHECK(entity_from_json(fields.root()["links"][0]) == gone);
            CHECK(entity_from_json(fields.root()["links"][1]) == created[1]);
            const ecs::entity added = fixture.create_entity();
            moved = captured(
              fixture,
              std::array<ecs::entity, 3>{added, created[0], created[1]},
              {.keepExternalReferences = true}
            );
        }

        scripting_fixture fixture = {};
        fixture.load_fake_classes({linked_class()});
        const std::vector<ecs::entity> created = loaded(fixture, moved);
        REQUIRE(created.size() == 3);
        const core::json::document fields = script_fields_of(fixture, created[1]);
        CHECK(entity_from_json(fields.root()["links"][0]) == gone);
        CHECK(entity_from_json(fields.root()["links"][1]) == created[2]);
    }

    TEST_CASE("regression - #429 persisted script fields cannot bind to a reused id") {
        scripting_fixture fixture = {};
        const ecs::entity holder = fixture.create_entity();
        const ecs::entity outside = fixture.create_entity();
        const std::array<std::string, 2> names = {"target", "links"};
        std::span<const std::string> marked = {};
        SUBCASE("with the class") {
            fixture.load_fake_classes({linked_class()});
        }
        SUBCASE("without the class") {
            marked = names;
        }
        const auto fields = core::json::object({
          {"target", outside.to_u64()},
          {"links", core::json::array({outside.to_u64(), holder.to_u64()})},
          {"count", outside.to_u64()},
          {"unknown", "kept"},
        });
        REQUIRE(fixture.runtime.add_script(holder, hash_of("Game.Linked"), fields.root(), marked).is_valid());
        const std::array<ecs::entity, 1> entities = {holder};
        const std::string session = captured(fixture, entities, {.keepExternalReferences = true});
        const std::string saved = captured(fixture, entities);
        CHECK(saved.find(R"("target":0)") != std::string::npos);
        CHECK(saved.find(R"("links":[0,)") != std::string::npos);
        CHECK(saved.find(std::format("\"count\":{}", outside.to_u64())) != std::string::npos);
        CHECK(saved.find(R"("unknown":"kept")") != std::string::npos);
        CHECK(script_fields_of(fixture, holder).root()["target"].as_u64() == outside.to_u64());

        const auto restored = loaded(fixture, session);
        REQUIRE(restored.size() == 1);
        CHECK(script_fields_of(fixture, restored[0]).root()["target"].as_u64() == outside.to_u64());

        // A legacy file still names an actual living entity in this world. Its number proves nothing.
        const auto created = loaded(fixture, session, ecs::archive_source::PERSISTED);
        REQUIRE(created.size() == 1);
        const auto read = script_fields_of(fixture, created[0]);
        CHECK(read.root()["target"].is_integer());
        CHECK(read.root()["target"].as_u64() == 0);
        CHECK(read.root()["links"][0].as_u64() == 0);
        CHECK(read.root()["links"][1].as_u64() == created[0].to_u64());
        CHECK(read.root()["count"].as_u64() == outside.to_u64());
        CHECK(read.root()["unknown"].as_string() == "kept");
    }

    TEST_CASE("regression - #429 a late class clears only unedited legacy file ids once") {
        scripting_fixture fixture = {};
        const auto holder = fixture.create_entity();
        const auto outside = fixture.create_entity();
        const auto other = fixture.create_entity();
        const auto old = outside.to_u64();
        // No class or local index distinguishes these numbers from ordinary data yet.
        const auto fields = core::json::object({
          {"target", old}, {"links", core::json::array({old, old, 0})}, {"count", old}, {"unknown", old}
        });
        REQUIRE(fixture.runtime.add_script(holder, "Game.Linked", fields.root()).is_valid());
        const std::array<ecs::entity, 1> source = {holder};
        const auto text = captured(fixture, source);
        REQUIRE(text.find("entityFields") == std::string::npos);
        const auto session = loaded(fixture, text);
        const auto file = loaded(fixture, text, ecs::archive_source::PERSISTED);
        REQUIRE(file.size() == 1);
        REQUIRE(session.size() == 1);
        CHECK(script_fields_of(fixture, file.front()).root() == fields.root());
        auto archive = ecs::entity_archive::capture(fixture.world, file, {.keepExternalReferences = true});
        CONJURE_REQUIRE_OK(archive);
        const auto copy = fixture.world.instantiate(
          std::make_shared<const ecs::entity_archive>(std::move(archive).value())
        );
        CONJURE_REQUIRE_OK(copy);
        fixture.load_fake_classes({});

        bool edited = false;
        SUBCASE("the original numbers belong to a living entity in this session") {}
        SUBCASE("an edit replaces the scalar and one element of the list before the class arrives") {
            edited = true;
            auto scripts = fixture.runtime.serialize_entity_scripts(file.front());
            CONJURE_REQUIRE_OK(scripts);
            REQUIRE(scripts->set_pointer("/scripts/0/fields/target", other.to_u64()));
            REQUIRE(scripts->set_pointer("/scripts/0/fields/links/1", other.to_u64()));
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(file.front(), scripts->root()));
        }
        fixture.null_host().add_fake_class(linked_class());
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        CHECK(script_fields_of(fixture, holder).root() == fields.root());
        CHECK(script_fields_of(fixture, session.front()).root() == fields.root());
        CHECK(script_fields_of(fixture, copy.value()).root()["target"].as_u64() == 0);
        const auto read = script_fields_of(fixture, file.front());
        const u64 wanted = edited ? other.to_u64() : 0;
        CHECK(read.root()["target"].as_u64() == wanted);
        REQUIRE(read.root()["links"].size() == 3);
        CHECK(read.root()["links"][0].as_u64() == 0);
        CHECK(read.root()["links"][1].as_u64() == wanted);
        CHECK(read.root()["links"][2].as_u64() == 0);
        CHECK(read.root()["count"].as_u64() == old);
        CHECK(read.root()["unknown"].as_u64() == old);

        // A later legitimate edit can even set the exact number that the old file held.
        const auto entries = fixture.runtime.scripts_of(file.front());
        REQUIRE(entries.size() == 1);
        CONJURE_REQUIRE_OK(fixture.runtime.set_field(entries.front(), hash_of("target"), fields.root()["target"]));
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        CHECK(script_fields_of(fixture, file.front()).root()["target"].as_u64() == old);
    }

    TEST_CASE("regression - F759 saving typed fields keeps repeated names and unknown values intact") {
        scripting_fixture fixture = {};
        fixture.load_fake_classes({make_class("Game.Saved", {}, {
          make_field("ratio", script_field_kind::FLOAT, "0.0"),
          make_field("speed", script_field_kind::FLOAT, "0.0"),
        })});
        const auto original = json(R"({
            "scripts":[{"class":"Game.Saved","fields":{
              "ratio":0.5,"ratio":0.10000000149011612,"speed":0.20000000298023224,"old":0.10000000149011612
            }}]
        })");
        const auto owner = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(owner, original.root()));
        const auto saved = fixture.runtime.serialize_entity_scripts(owner);
        CONJURE_REQUIRE_OK(saved);
        const auto fields = saved->root()["scripts"][0]["fields"];
        CHECK(fields["speed"].as_f64() == 0.2);
        CHECK(fields["old"].as_f64() == static_cast<f64>(0.1f));
        CHECK(fields["ratio"].as_f64() == 0.5);
        const auto restored = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(restored, saved->root()));
        const auto scripts = fixture.runtime.scripts_of(restored);
        REQUIRE(scripts.size() == 1);
        const auto &entry = CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(scripts.front()));
        std::vector<f32> ratios = {};
        for (const auto member : entry.fields.root().members()) {
            if (member.key == "ratio") {
                ratios.push_back(member.item.as_f32());
            }
        }
        REQUIRE(ratios.size() == 2);
        CHECK(ratios[0] == 0.5f);
        CHECK(ratios[1] == 0.1f);
    }

    TEST_CASE("script_component - component_to_json and component_from_json go through the registered serializer") {
        // register_script_component hands script_component_serializer() to the registry through
        // component_type_desc::serializer (R29), so the live-component JSON path (inspector, AI
        // protocol, R40) writes and reads the script set instead of the bare handle.
        scripting_fixture fixture = {};
        fixture.load_fake_classes({make_class("Game.Saved", {}, {make_field("hp", script_field_kind::INT32, "1")})});
        const ecs::entity owner = fixture.create_entity();
        const core::json::document fields = json(R"({"hp": 4})");
        const script_entry_id id = fixture.runtime.add_script(owner, hash_of("Game.Saved"), fields.root());
        REQUIRE(id.is_valid());
        const ecs::component_id scriptId = fixture.registry.id_of<script_component>();
        const ecs::component_info &info = fixture.registry.info(scriptId);
        CHECK(info.reflection == nullptr);
        CHECK(info.serializer.writeJson == script_component_serializer().writeJson);
        CHECK(info.serializer.readJson == script_component_serializer().readJson);
        CHECK(info.serializer.remapEntities == script_component_serializer().remapEntities);

        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::component_to_json(fixture.world, owner, scriptId, out));
        const core::json::document written = json(out.finish());
        REQUIRE(written.root()["scripts"].size() == 1);
        CHECK(written.root()["scripts"][0]["fields"]["hp"].as_i64() == 4);

        // Adding the component first lets the ADDED observer create the set with its owner; reading
        // the JSON then replaces that set's entries in place, so the owner survives the read.
        const ecs::entity restored = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.add<script_component>(restored));
        CONJURE_REQUIRE_OK(ecs::component_from_json(fixture.world, restored, scriptId, written.root()));
        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(restored);
        REQUIRE(scripts.size() == 1);
        CHECK(fixture.runtime.entry(scripts[0])->classHash == hash_of("Game.Saved"));
        CHECK(fixture.runtime.entry(scripts[0])->fields.root()["hp"].as_i64() == 4);
        const script_set *restoredSet = fixture.runtime.store().find(scripts[0].setHandle);
        REQUIRE(restoredSet != nullptr);
        CHECK(restoredSet->owner == restored);
        CHECK(restoredSet->owner != owner);
        CHECK(scripts[0].setHandle != id.setHandle);

        // The adopted set is live in PLAY mode like any other: one managed instance per entry.
        fixture.runtime.set_mode(script_mode::PLAY);
        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.entry(scripts[0])->is_live());
        CHECK(fixture.runtime.entry(id)->is_live());
        CHECK(fixture.null_host().live_slot_count() == 2);
        fixture.runtime.set_mode(script_mode::EDIT);
    }

    TEST_CASE("script_component - an entity_archive round trip through JSON restores class, fields and owner") {
        // capture -> write_archive_json -> read_archive_json -> instantiate: the scene file and prefab
        // path (R29), with the set written as JSON and rebuilt by readJson on the way back in.
        scripting_fixture fixture = {};
        fixture.load_fake_classes({make_class("Game.Saved", {}, {
          make_field("hp", script_field_kind::INT32, "1"),
          make_field("buddy", script_field_kind::ENTITY, "0"),
        })});
        const ecs::entity source = fixture.create_entity();
        const ecs::entity buddy = fixture.create_entity();    // captured with the source: must follow the copy
        core::json::document fields = core::json::document::object();
        fields.set("hp", 4);
        fields.set("buddy", buddy.to_u64());
        const script_entry_id id = fixture.runtime.add_script(source, hash_of("Game.Saved"), fields.root());
        REQUIRE(id.is_valid());

        const std::array<ecs::entity, 2> captured = {source, buddy};
        core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(fixture.world, captured);
        CONJURE_REQUIRE_OK(archive);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::write_archive_json(archive.value(), out));
        const std::string text = out.finish();
        const std::string_view expected =
          "\"conjure.scripting.script_component\":{\"scripts\":[{\"class\":\"Game.Saved\"";
        CHECK(text.find(expected) != std::string::npos);
        CHECK(text.find("\"hp\":4") != std::string::npos);
        CHECK(text.find("setHandle") == std::string::npos);
        // Review 3 regression: capture rewrites the script's entity field to the archive-local index
        // through the serializer hook, exactly as reflected fields are rewritten.
        CHECK(text.find(std::format("\"buddy\":{}", ecs::entity::archive_local(1).to_u64())) != std::string::npos);
        CHECK(text.find(std::format("\"buddy\":{}", buddy.to_u64())) == std::string::npos);

        core::result<ecs::entity_archive> parsed = ecs::read_archive_json(json(text).root(), fixture.registry);
        CONJURE_REQUIRE_OK(parsed);
        CONJURE_REQUIRE_OK(parsed.value().validate());
        CHECK(parsed.value().entity_count() == 2);
        const std::shared_ptr<const ecs::entity_archive> shared =
          std::make_shared<const ecs::entity_archive>(std::move(parsed).value());
        std::vector<ecs::entity> roots(1);
        std::vector<ecs::entity> created = {};
        CONJURE_REQUIRE_OK(fixture.world.instantiate_batch(shared, roots, nullptr, &created));
        REQUIRE(created.size() == 2);
        const ecs::entity copy = created[0];
        CHECK(copy != source);

        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(copy);
        REQUIRE(scripts.size() == 1);
        CHECK(scripts[0].setHandle != id.setHandle);
        const script_entry *entry = fixture.runtime.entry(scripts[0]);
        REQUIRE(entry != nullptr);
        CHECK(entry->classHash == hash_of("Game.Saved"));
        CHECK(entry->fields.root()["hp"].as_i64() == 4);
        // The copy's script points at the copied buddy, not the authoring one.
        CHECK(entity_from_json(entry->fields.root()["buddy"]) == created[1]);
        CHECK(created[1] != buddy);
        CHECK_FALSE(entry->has_flag(script_entry_flags::CLASS_MISSING));
        const script_set *copiedSet = fixture.runtime.store().find(scripts[0].setHandle);
        REQUIRE(copiedSet != nullptr);
        CHECK(copiedSet->owner == copy);
        CHECK(copiedSet->owner != source);
        // The source is untouched by the round trip; each archive owns a copy of the set (ops.copy at
        // capture, readJson at parse), so neither aliases a live one.
        CHECK(fixture.runtime.entry(id)->fields.root()["hp"].as_i64() == 4);
        CHECK(fixture.runtime.store().find(id.setHandle)->owner == source);
        CHECK(fixture.runtime.store().size() == 4);     // source, captured archive, parsed archive, instance
    }

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-I marked entity fields round-trip an archive without class") {
        // The null host of the feature_test replay knows no class: the marks alone make the references archive-local
        // on capture and real again on instantiation, and nothing else that holds a number is touched.
        scripting_fixture fixture = {};
        const ecs::entity source = fixture.create_entity();
        const ecs::entity buddy = fixture.create_entity();
        core::json::document fields = core::json::document::object();
        fields.set("link", buddy.to_u64());
        core::json::document links = core::json::document::array();
        links.push_back(buddy.to_u64());
        links.push_back(source.to_u64());
        fields.set("links", links);
        fields.set("count", buddy.to_u64());
        const std::array<std::string, 2> marked = {"links", "link"};
        const script_entry_id id =
          fixture.runtime.add_script(source, hash_of("Game.Unloaded"), fields.root(), marked);
        REQUIRE(id.is_valid());

        const std::array<ecs::entity, 2> captured = {source, buddy};
        core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(fixture.world, captured);
        CONJURE_REQUIRE_OK(archive);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::write_archive_json(archive.value(), out));
        const std::string text = out.finish();
        const u64 localBuddy = ecs::entity::archive_local(1).to_u64();
        const u64 localSource = ecs::entity::archive_local(0).to_u64();
        CHECK(text.find("\"entityFields\":[\"link\",\"links\"]") != std::string::npos);
        CHECK(text.find(std::format("\"link\":{}", localBuddy)) != std::string::npos);
        CHECK(text.find(std::format("\"links\":[{},{}]", localBuddy, localSource)) != std::string::npos);
        // An unmarked number is never taken for an entity.
        CHECK(text.find(std::format("\"count\":{}", buddy.to_u64())) != std::string::npos);

        core::result<ecs::entity_archive> parsed = ecs::read_archive_json(json(text).root(), fixture.registry);
        CONJURE_REQUIRE_OK(parsed);
        const std::shared_ptr<const ecs::entity_archive> shared =
          std::make_shared<const ecs::entity_archive>(std::move(parsed).value());
        std::vector<ecs::entity> roots(1);
        std::vector<ecs::entity> created = {};
        CONJURE_REQUIRE_OK(fixture.world.instantiate_batch(shared, roots, nullptr, &created));
        REQUIRE(created.size() == 2);
        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(created[0]);
        REQUIRE(scripts.size() == 1);
        const script_entry *entry = fixture.runtime.entry(scripts[0]);
        REQUIRE(entry != nullptr);
        CHECK(entry->entityFields == std::vector<std::string>{"link", "links"});
        CHECK(entity_from_json(entry->fields.root()["link"]) == created[1]);
        REQUIRE(entry->fields.root()["links"].size() == 2);
        CHECK(entity_from_json(entry->fields.root()["links"][0]) == created[1]);
        CHECK(entity_from_json(entry->fields.root()["links"][1]) == created[0]);
        CHECK(entry->fields.root()["count"].as_u64() == buddy.to_u64());
        // The authoring entry keeps its live references.
        CHECK(entity_from_json(fixture.runtime.entry(id)->fields.root()["link"]) == buddy);
    }

    TEST_CASE(
      "script_component - entity fields marked and saved under the null host load into the CLR instance as entities "
      "[dotnet]" * doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        constexpr std::string_view FIELD_KINDS = "Conjure.TestScripts.FieldKinds";
        // Written by the null host, which knows no class (the feature_test replay's case): the marks alone carry the
        // references into the file.
        std::string text = {};
        {
            scripting_fixture authoring = {};
            const ecs::entity source = authoring.create_entity();
            const ecs::entity target = authoring.create_entity();
            core::json::document fields = core::json::document::object();
            fields.set("Link", target.to_u64());
            core::json::document links = core::json::document::array();
            links.push_back(target.to_u64());
            fields.set("Links", links);
            const std::array<std::string, 2> marked = {"Link", "Links"};
            REQUIRE(authoring.runtime.add_script(source, hash_of(FIELD_KINDS), fields.root(), marked).is_valid());
            const std::array<ecs::entity, 2> captured = {source, target};
            core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(authoring.world, captured);
            CONJURE_REQUIRE_OK(archive);
            core::json::writer out = {};
            CONJURE_REQUIRE_OK(ecs::write_archive_json(archive.value(), out));
            text = out.finish();
        }

        log_capture logs = {};
        dotnet_fixture fixture = {};
        core::result<ecs::entity_archive> parsed = ecs::read_archive_json(json(text).root(), fixture.registry);
        CONJURE_REQUIRE_OK(parsed);
        const std::shared_ptr<const ecs::entity_archive> shared =
          std::make_shared<const ecs::entity_archive>(std::move(parsed).value());
        std::vector<ecs::entity> roots(1);
        std::vector<ecs::entity> created = {};
        CONJURE_REQUIRE_OK(fixture.world.instantiate_batch(shared, roots, nullptr, &created));
        REQUIRE(created.size() == 2);
        fixture.runtime.flush_pending();
        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(created[0]);
        REQUIRE(scripts.size() == 1);
        REQUIRE(fixture.runtime.entry(scripts[0]) != nullptr);
        REQUIRE(fixture.runtime.entry(scripts[0])->is_live());
        // fields_of reads the live instance: the managed Entity and List<Entity> hold the loaded target.
        const core::json::document live = fixture.fields_of(scripts[0]);
        CHECK(entity_from_json(live.root()["Link"]) == created[1]);
        REQUIRE(live.root()["Links"].size() == 1);
        CHECK(entity_from_json(live.root()["Links"][0]) == created[1]);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}
