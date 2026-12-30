#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/assets/asset_source.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/marshal.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/engine/application.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/script_runtime.h"
#include "engine/subsystems/script_asset_holds.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <utility>

// scene_* and prefab_* (docs/design/15_bindings.md 10): deferred scene loads, additive loads, the path and
// root protocols, and prefab instantiation of resident assets with its failure paths.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr std::string_view SCENE_A = "assets://scenes/a.scene.json";
    constexpr std::string_view SCENE_B = "assets://scenes/b.scene.json";
    constexpr std::string_view SCENE_C = "assets://scenes/c.scene.json";

    struct scene_fixture_pair {
        bare_fixture base = {};
        assets::asset_id sceneA = {};
        assets::asset_id sceneB = {};

        scene_fixture_pair() {
            sceneA = base.publish_scene("alpha", 2, 10, SCENE_A);
            sceneB = base.publish_scene("beta", 3, 20, SCENE_B);
        }
    };

    // Drive exactly one phase at a time so a second Update cannot hide a late answer.
    constexpr std::string_view LEVEL_REQUEST = "Conjure.TestScripts.LevelRequestProbe";
    constexpr std::string_view LEVEL_RESULT = "Conjure.TestScripts.LevelResultProbe";

    void supply_level(managed_app &fixture, bool broken = false) {
        const std::string_view text = broken ? "{" :
          R"({"format":"conjure.scene","version":1,"name":"Next","settings":{},"roots":[],"archive":{"entities":[]}})";
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<scene::scene_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = test_uuid(40);
        const auto bytes = std::as_bytes(std::span(text.data(), text.size()));
        auto source = std::make_unique<assets::memory_asset_source>();
        source->add(assets::make_cooked_blob(header, {}, {bytes.begin(), bytes.end()}), SCENE_A);
        fixture.app().context().assets->add_source(std::move(source));
    }

    void tick_scripts(managed_app &fixture, scripting::script_phase phase = scripting::script_phase::UPDATE) {
        fixture.runtime().flush_pending();
        fixture.runtime().run_phase(phase, 0.016f);
    }

    struct prefab_fixture {
        bare_fixture base = {};
        assets::asset_id prefab = {};
        assets::asset_id unloaded = {};

        prefab_fixture() {
            const ecs::entity root = base.create("lamp");
            const ecs::entity bulb = base.create("bulb", root);
            CONJURE_REQUIRE_OK(base.active().set_local_transform(bulb, scene::local_transform::from_transform(
              math::transform::from_position(math::vec3(0.0f, 2.0f, 0.0f))
            )));
            prefab = base.publish_prefab(root, "lamp", 1, "assets://prefabs/lamp.prefab.json");
            unloaded = base.publish_prefab(root, "spare", 2);
            base.load_now(prefab);
            CONJURE_REQUIRE_OK(base.active().destroy_now(root));
        }
    };
}

TEST_SUITE("bindings/prefab_scene_bindings") {

    TEST_CASE("prefab - immediate and deferred instances retain their source through the last root") {
        prefab_fixture fixture = {};
        auto &base = fixture.base;
        auto &scripts = CONJURE_REQUIRE_NOT_NULL(base.runtime.get());
        engine::script_asset_holds holds = {};
        holds.attach(base.assets, nullptr, scripts);
        const auto prefab = uuid_of(fixture.prefab);
        std::array<uint64_t, 2> roots = {};
        const auto many = [&]() {
            REQUIRE(base.api().prefab_instantiate_many(&prefab, 0, 2, roots.data()) == 2);
        };
        SUBCASE("single") {
            REQUIRE(base.api().prefab_instantiate(&prefab, 0, nullptr, &roots[1]) == 0);
        }
        SUBCASE("multiple") {
            many();
        }
        SUBCASE("deferred") {
            base.inside_scope([&](const conjure_query_scope &) { many(); });
        }
        base.assets.pin(fixture.prefab, false);
        holds.update();
        if (roots[0] != 0) {
            CONJURE_REQUIRE_OK(base.active().destroy_now(marshal::to_entity(roots[0])));
            holds.update();
        }
        base.assets.collect();
        CHECK(base.assets.state_of(fixture.prefab) == assets::asset_state::LOADED);
        CONJURE_REQUIRE_OK(base.active().destroy_now(marshal::to_entity(roots[1])));
        holds.update();
        base.assets.collect();
        CHECK(base.assets.state_of(fixture.prefab) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("prefab - unchanged ids restore a cleared slot without walking unrelated requests") {
        prefab_fixture fixture = {};
        auto &base = fixture.base;
        auto &scripts = CONJURE_REQUIRE_NOT_NULL(base.runtime.get());
        engine::script_asset_holds holds = {};
        holds.attach(base.assets, nullptr, scripts);
        const auto type = base.active().ids().prefabInstance;
        const auto install = [&](assets::asset_id id) {
            const auto owner = base.create("holder");
            scene::prefab_instance marker = {};
            marker.prefab = assets::asset_ref<scene::prefab_asset>(id);
            CONJURE_REQUIRE_OK(base.world.add<scene::prefab_instance>(owner, marker));
            scripts.on_asset_write(owner, type, true);
            return owner;
        };
        const auto lamp = install(fixture.prefab);
        (void) install(fixture.unloaded);
        holds.update();
        REQUIRE(base.assets.state_of(fixture.unloaded) == assets::asset_state::QUEUED);
        scripts.give_up(fixture.unloaded);
        REQUIRE(base.assets.cancel_load(fixture.unloaded));
        auto &marker = CONJURE_REQUIRE_NOT_NULL(base.world.get<scene::prefab_instance>(lamp));
        marker.prefab = assets::asset_ref<scene::prefab_asset>(fixture.prefab);
        scripts.on_asset_write(lamp, type, true);
        holds.update();
        CHECK(marker.prefab.slot() == base.assets.find_slot(fixture.prefab));
        CHECK(base.assets.state_of(fixture.unloaded) == assets::asset_state::UNLOADED);
        marker.prefab = assets::asset_ref<scene::prefab_asset>(fixture.unloaded);
        scripts.on_asset_write(lamp, type, true);
        holds.update();
        CHECK(base.assets.state_of(fixture.unloaded) == assets::asset_state::QUEUED);
    }

    TEST_CASE("scene - C# keeps a live script through a replacement [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        auto &app = fixture.app();
        const auto root = fixture.create("runner");
        const auto other = fixture.create("gone");
        const auto probe = fixture.attach(root, "Conjure.TestScripts.KeepRootProbe", 3);
        const i64 before = fixture.field_i64(probe, "Updates");
        REQUIRE(before > 0);
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file("empty.scene.json",
          R"({"format":"conjure.scene","version":1,"name":"Empty","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
        CONJURE_REQUIRE_OK(app.context().scenes->load_file(files, "empty.scene.json"));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.context().world->is_alive(root));
        CHECK_FALSE(app.context().world->is_alive(other));
        CHECK(fixture.field_i64(probe, "Updates") > before);
    }

    TEST_CASE("scene - Keep in OnCreate carries the same script through replacement [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        auto &app = fixture.app();
        const auto root = fixture.create("traveller");
        const auto other = fixture.create("gone");
        const auto probe = fixture.attach(root, "Conjure.TestScripts.KeepOnCreateProbe", 3);
        REQUIRE(fixture.field_i64(probe, "Creates") == 1);
        const i64 before = fixture.field_i64(probe, "Updates");
        REQUIRE(before > 0);
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file("empty.scene.json",
          R"({"format":"conjure.scene","version":1,"name":"Empty","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
        CONJURE_REQUIRE_OK(app.context().scenes->load_file(files, "empty.scene.json"));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.context().world->is_alive(other));
        REQUIRE(app.context().world->is_alive(root));
        CHECK(fixture.field_i64(probe, "Creates") == 1);
        CHECK(fixture.field_i64(probe, "Updates") > before);
    }

    TEST_CASE("scene - a kept C# transition gets its answer after starts and before the first tick [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        supply_level(fixture);
        auto &context = fixture.app().context();
        const auto root = fixture.create("fade");
        const auto caller = fixture.attach(root, LEVEL_REQUEST, 0, R"({"Keep":1})");
        tick_scripts(fixture);
        CHECK(fixture.field_i64(caller, "Refusals") == 1);
        CHECK(fixture.field_i64(caller, "Waiting") == 1);
        REQUIRE(context.scenes->pending_count() == 1);
        context.assets->flush();
        tick_scripts(fixture);
        CHECK(fixture.field_i64(caller, "Ready") == 0);
        context.scenes->apply_pending_loads();
        REQUIRE(context.world->is_alive(root));
        const auto next = fixture.attach(fixture.create("receiver"), LEVEL_RESULT, 0);
        tick_scripts(fixture, scripting::script_phase::FIXED_UPDATE);
        CHECK(fixture.field_i64(next, "WaitingAtStart") == 1);
        CHECK(fixture.field_i64(next, "ReadyAtFirstTick") == 1);
        tick_scripts(fixture);
        CHECK(fixture.field_i64(caller, "Ready") == 1);
        CHECK(fixture.field_string(caller, "Reason").empty());
    }

    TEST_CASE("scene - C# gets both replacements in one tick and keeps the answers after unload [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        supply_level(fixture);
        auto &context = fixture.app().context();
        const auto caller = fixture.attach(fixture.create("fade"), LEVEL_REQUEST, 0, R"({"Keep":1,"Repeat":1})");
        tick_scripts(fixture);
        REQUIRE(context.scenes->pending_count() == 2);
        context.assets->flush();
        context.scenes->apply_pending_loads();
        tick_scripts(fixture);
        const auto first = fixture.field_string(caller, "EarlierReason");
        CHECK(first == "The game closed 'assets://scenes/a.scene.json' before it was ready. Try loading it again.");
        CHECK(fixture.field_i64(caller, "Ready") == 1);
        const auto loaded = context.scenes->loaded_scenes();
        REQUIRE(loaded.size() == 1);
        context.scenes->request_unload(loaded[0].id);
        context.scenes->apply_pending_loads();
        CHECK(context.scenes->loaded_scenes().empty());
        tick_scripts(fixture);
        CHECK(fixture.field_string(caller, "EarlierReason") == first);
        CHECK(fixture.field_i64(caller, "Ready") == 1);
    }

    TEST_CASE("scene - a new C# script can read a shared answer after the requester dies [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        supply_level(fixture);
        auto &context = fixture.app().context();
        const auto old = fixture.create("door");
        static_cast<void>(fixture.attach(old, LEVEL_REQUEST, 0));
        tick_scripts(fixture);
        context.assets->flush();
        context.scenes->apply_pending_loads();
        CHECK_FALSE(context.world->is_alive(old));
        const auto next = fixture.attach(fixture.create("receiver"), LEVEL_RESULT, 0);
        tick_scripts(fixture);
        CHECK(fixture.field_i64(next, "WaitingAtStart") == 1);
        CHECK(fixture.field_i64(next, "ReadyAtFirstTick") == 1);
    }

    TEST_CASE("scene - C# sees the damaged level reason and the original scene stays [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        managed_app fixture = {};
        supply_level(fixture, true);
        auto &context = fixture.app().context();
        const auto old = fixture.create("door");
        const auto caller = fixture.attach(old, LEVEL_REQUEST, 0);
        tick_scripts(fixture);
        context.assets->flush();
        context.scenes->apply_pending_loads();
        REQUIRE(context.world->is_alive(old));
        tick_scripts(fixture);
        CHECK(fixture.field_i64(caller, "Ready") == 0);
        CHECK(fixture.field_string(caller, "Reason") ==
          "Could not open 'assets://scenes/a.scene.json'. Check the scene file and try again.");
        CHECK(logs.contains(core::log_level::ERR, "scene asset " + test_uuid(40).to_string() + " failed to load:"));
    }

    TEST_CASE("scene - Stop cancels a shared C# request before the next Play [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        supply_level(fixture);
        auto &context = fixture.app().context();
        const auto old = fixture.create("door");
        static_cast<void>(fixture.attach(old, LEVEL_REQUEST, 0));
        tick_scripts(fixture);
        REQUIRE(context.scenes->pending_count() == 1);
        fixture.runtime().set_mode(scripting::script_mode::EDIT);
        CONJURE_REQUIRE_OK(context.scenes->active().destroy_now(old));
        context.scenes->restore_records({});
        fixture.runtime().set_mode(scripting::script_mode::PLAY);
        const auto next = fixture.attach(fixture.create("receiver"), LEVEL_RESULT, 0);
        tick_scripts(fixture);
        CHECK(fixture.field_i64(next, "WaitingAtStart") == 0);
        CHECK(fixture.field_i64(next, "ReadyAtFirstTick") == 0);
        CHECK(fixture.field_string(next, "Reason") ==
          "Play ended before 'assets://scenes/a.scene.json' was ready. Start Play and try again.");
    }

    TEST_CASE("scene - tracked path and reference keep separate answers through unload and a short read") {
        scene_fixture_pair fixture = {};
        auto &base = fixture.base;
        auto &api = base.api();
        const auto path = utf8(SCENE_A);
        const auto asset = uuid_of(fixture.sceneB);
        uint32_t first = 0;
        uint32_t second = 0;
        REQUIRE(api.scene_request_tracked(path.data, path.length, nullptr, 0, &first) == 0);
        REQUIRE(api.scene_request_tracked(nullptr, 0, &asset, 1, &second) == 0);
        REQUIRE(first != 0);
        REQUIRE(second != first);
        // Not yet loaded, so this does not cancel the pending replacement.
        REQUIRE(api.scene_request_unload(path.data, path.length) == 0);
        int32_t done = -1;
        CHECK(api.scene_load_result(first, &done, nullptr, 0) == 0);
        CHECK(done == 0);
        base.assets.flush();
        base.step();
        REQUIRE(api.scene_loaded_count() == 2);
        REQUIRE(api.scene_request_unload(path.data, path.length) == 0);
        base.step();
        char prefix = 0;
        const int32_t size = api.scene_load_result(first, &done, &prefix, 1);
        CHECK(done == 1);
        CHECK(size > 1);
        done = 0;
        CHECK(api.scene_load_result(second, &done, nullptr, 0) == 0);
        CHECK(done == 1);
        const auto reason = read_string([&](char *buffer, int32_t capacity) {
            return api.scene_load_result(first, &done, buffer, capacity);
        });
        REQUIRE_FALSE(reason.empty());
        CHECK(reason.front() == prefix);
        CHECK(reason.size() == static_cast<usize>(size));
        CHECK(reason == "The game closed 'assets://scenes/a.scene.json' before it was ready. Try loading it again.");
        const auto retired = read_string([&](char *buffer, int32_t capacity) {
            return api.scene_load_result(first, &done, buffer, capacity);
        });
        CHECK(retired == "This request has ended. Try loading the level again.");
    }

    TEST_CASE("scene - invalid tracked load arguments never enqueue a request") {
        scene_fixture_pair fixture = {};
        auto &api = fixture.base.api();
        const auto path = utf8(SCENE_A);
        const auto asset = uuid_of(fixture.sceneB);
        const auto invalid = to_status(bindings_error::INVALID_ARGUMENT);
        uint32_t request = 0;
        int32_t done = 0;
        CHECK(api.scene_request_tracked(path.data, path.length, &asset, 0, &request) == invalid);
        CHECK(api.scene_request_tracked(nullptr, 0, &asset, 0, nullptr) == invalid);
        CHECK(api.scene_request_tracked(nullptr, 3, nullptr, 0, &request) == invalid);
        CHECK(api.scene_load_result(0, &done, nullptr, 0) == invalid);
        CHECK(api.scene_load_result(1, nullptr, nullptr, 0) == invalid);
        CHECK(api.scene_load_result(1, &done, nullptr, 1) == invalid);
        CHECK(api.scene_load_result(1, &done, nullptr, -1) == invalid);
        CHECK(fixture.base.scenes.pending_count() == 0);
    }

    TEST_CASE("scene - keep accepts a live root and follows deferred replacement until unmarked") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity root = fixture.base.create("runner");
        const ecs::entity child = fixture.base.create("bag", root);
        CHECK(api.scene_keep(0, 1) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.scene_keep(child.to_u64(), 1) == to_status(bindings_error::INVALID_ARGUMENT));
        REQUIRE(api.scene_keep(root.to_u64(), 1) == 0);
        const utf8_argument first = utf8(SCENE_A);
        REQUIRE(api.scene_request_load(first.data, first.length, 0) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        CHECK(fixture.base.world.is_alive(child));
        CHECK(api.scene_entity_count() == 4);
        REQUIRE(api.scene_keep(root.to_u64(), 0) == 0);
        const utf8_argument second = utf8(SCENE_B);
        REQUIRE(api.scene_request_load(second.data, second.length, 0) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        CHECK_FALSE(fixture.base.world.is_alive(root));
        CHECK_FALSE(fixture.base.world.is_alive(child));
        CHECK(api.scene_entity_count() == 3);
    }

    TEST_CASE("scene - request_load applies at FRAME_BEGIN, not immediately") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const utf8_argument path = utf8(SCENE_A);
        const u32 before = fixture.base.world.entity_count();
        CHECK(api.scene_is_loaded(path.data, path.length) == 0);
        CHECK(api.scene_request_load(path.data, path.length, 0) == 0);
        CHECK(api.scene_is_load_pending(path.data, path.length) == 1);
        CHECK(api.scene_is_loaded(path.data, path.length) == 0);
        CHECK(fixture.base.world.entity_count() == before);
        fixture.base.assets.flush();
        CHECK(fixture.base.world.entity_count() == before);          // resident, still waiting for FRAME_BEGIN
        fixture.base.step();
        CHECK(api.scene_is_load_pending(path.data, path.length) == 0);
        CHECK(api.scene_is_loaded(path.data, path.length) == 1);
        CHECK(api.scene_loaded_count() == 1);
        CHECK(api.scene_entity_count() == static_cast<int32_t>(before + 2));
        CHECK(api.scene_structure_version() > 1);
    }

    TEST_CASE("regression - #268 a script's scene_request_load inside a frame raises no hitch WARN") {
        log_capture logs = {};
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const utf8_argument path = utf8(SCENE_A);
        fixture.base.assets.begin_frame(1);
        CHECK(api.scene_request_load(path.data, path.length, 1) == 0);
        fixture.base.assets.end_frame();
        fixture.base.assets.begin_frame(2);
        fixture.base.assets.flush();
        fixture.base.step();
        CHECK(api.scene_is_loaded(path.data, path.length) == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
        // The frame does report a blocking load, so the silence above is the entry's.
        CONJURE_REQUIRE_OK(fixture.base.assets.load_blocking(fixture.sceneB));
        CHECK(logs.count(core::log_level::WARN) == 1);
        fixture.base.assets.end_frame();
    }

    TEST_CASE("scene - a registered level opened as a file can be queried and unloaded after Keep") {
        scene_fixture_pair fixture = {};
        auto &base = fixture.base;
        auto &api = base.api();
        const auto path = utf8(SCENE_A);
        const auto next = utf8(SCENE_B);
        core::vfs::mount_table files = {};
        CONJURE_REQUIRE_OK(files.mount("assets", std::make_shared<core::vfs::memory_file_system>()));
        CONJURE_REQUIRE_OK(files.create_directories("assets://scenes"));
        CONJURE_REQUIRE_OK(files.write_text_file(SCENE_A, R"({
          "format":"conjure.scene","version":1,"name":"Home","settings":{},
          "roots":["22222222-0000-4000-8000-000000000001","22222222-0000-4000-8000-000000000002"],
          "archive":{"entities":[
            {"components":{"conjure.scene.guid":{"value":"22222222-0000-4000-8000-000000000001"}}},
            {"components":{"conjure.scene.guid":{"value":"22222222-0000-4000-8000-000000000002"}}}
          ]}
        })"));
        const auto opened = base.scenes.load_file(files, SCENE_A);
        CONJURE_REQUIRE_OK(opened);
        const auto info = base.scenes.info(opened.value());
        REQUIRE(info.has_value());
        REQUIRE(info->asset.is_null());
        REQUIRE(info->roots.size() == 2);
        const auto player = info->roots[0];
        const auto enemy = info->roots[1];
        REQUIRE(api.scene_keep(player.to_u64(), 1) == 0);
        REQUIRE(api.scene_request_load(next.data, next.length, 1) == 0);
        base.assets.flush();
        base.step();
        REQUIRE(api.scene_loaded_count() == 2);
        const auto active = read_string([&](char *buffer, int32_t capacity) {
            return api.scene_active_path(buffer, capacity);
        });
        CHECK(active == SCENE_A);
        CHECK(api.scene_is_loaded(path.data, path.length) == 1);
        REQUIRE(api.scene_request_unload(path.data, path.length) == 0);
        CHECK(base.world.is_alive(enemy));
        base.step();
        CHECK_FALSE(base.world.is_alive(enemy));
        CHECK(base.world.is_alive(player));
        CHECK(api.scene_loaded_count() == 1);
        CHECK(api.scene_is_loaded(path.data, path.length) == 0);
        CHECK(api.scene_is_loaded(next.data, next.length) == 1);
    }

    TEST_CASE("scene - additive load keeps the existing entities") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity authored = fixture.base.create("authored");
        const utf8_argument pathA = utf8(SCENE_A);
        const utf8_argument pathB = utf8(SCENE_B);
        REQUIRE(api.scene_request_load(pathA.data, pathA.length, 1) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        REQUIRE(api.scene_request_load(pathB.data, pathB.length, 1) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        CHECK(api.scene_loaded_count() == 2);
        CHECK(fixture.base.world.is_alive(authored));
        CHECK(api.scene_entity_count() == 1 + 2 + 3);
        // A REPLACE load retires everything.
        const conjure_uuid asset = uuid_of(fixture.sceneA);
        REQUIRE(api.scene_request_load_asset(&asset, 0) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        CHECK(api.scene_loaded_count() == 1);
        CHECK_FALSE(fixture.base.world.is_alive(authored));
        CHECK(api.scene_entity_count() == 2);
        CHECK(api.scene_request_load_asset(nullptr, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        const conjure_uuid null = {};
        CHECK(api.scene_request_load_asset(&null, 0) == to_status(bindings_error::INVALID_ARGUMENT));
    }

    TEST_CASE("scene - is_load_pending until the batch completes") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const utf8_argument path = utf8(SCENE_B);
        CHECK(api.scene_is_load_pending(path.data, path.length) == 0);
        REQUIRE(api.scene_request_load(path.data, path.length, 1) == 0);
        CHECK(api.scene_is_load_pending(path.data, path.length) == 1);
        fixture.base.step();                                          // the asset is not resident yet: still pending
        CHECK(api.scene_is_load_pending(path.data, path.length) == 1);
        fixture.base.assets.flush();
        fixture.base.step();
        CHECK(api.scene_is_load_pending(path.data, path.length) == 0);
        CHECK(api.scene_is_loaded(path.data, path.length) == 1);
        const utf8_argument unknown = utf8("assets://scenes/missing.scene.json");
        CHECK(api.scene_is_load_pending(unknown.data, unknown.length) == 0);
        CHECK(api.scene_is_load_pending(nullptr, 3) == to_status(bindings_error::INVALID_ARGUMENT));
    }

    TEST_CASE("scene - an unknown path is SCENE_NOT_FOUND and unloading an unloaded scene is a no-op") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const utf8_argument unknown = utf8("assets://scenes/missing.scene.json");
        CHECK(api.scene_request_load(unknown.data, unknown.length, 0) == to_status(bindings_error::SCENE_NOT_FOUND));
        CHECK(last_error_message() == "scene_request_load: assets://scenes/missing.scene.json");
        CHECK(api.scene_request_unload(unknown.data, unknown.length) == to_status(bindings_error::SCENE_NOT_FOUND));
        CHECK(api.scene_is_loaded(unknown.data, unknown.length) == 0);
        const utf8_argument known = utf8(SCENE_A);
        CHECK(api.scene_request_unload(known.data, known.length) == 0);      // known asset, not loaded: no-op
        CHECK(api.scene_request_load(nullptr, 5, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.scene_is_loaded(nullptr, 5) == to_status(bindings_error::INVALID_ARGUMENT));

        REQUIRE(api.scene_request_load(known.data, known.length, 0) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        REQUIRE(api.scene_is_loaded(known.data, known.length) == 1);
        CHECK(api.scene_request_unload(known.data, known.length) == 0);
        CHECK(api.scene_is_loaded(known.data, known.length) == 1);           // applied at FRAME_BEGIN
        fixture.base.step();
        CHECK(api.scene_is_loaded(known.data, known.length) == 0);
        CHECK(api.scene_loaded_count() == 0);
    }

    TEST_CASE("scene - loaded paths and roots follow the string and count protocols") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const utf8_argument pathA = utf8(SCENE_A);
        const utf8_argument pathB = utf8(SCENE_B);
        REQUIRE(api.scene_request_load(pathA.data, pathA.length, 1) == 0);
        REQUIRE(api.scene_request_load(pathB.data, pathB.length, 1) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        REQUIRE(api.scene_loaded_count() == 2);
        // Without an asset database the uuid is the only name an asset-loaded scene has (cooked projects).
        const std::string first = read_string([&](char *buffer, int32_t capacity) {
            return api.scene_loaded_path(0, buffer, capacity);
        });
        CHECK(first == fixture.sceneA.to_string());
        const std::string active = read_string([&](char *buffer, int32_t capacity) {
            return api.scene_active_path(buffer, capacity);
        });
        CHECK(active == fixture.sceneA.to_string());                      // the first loaded scene
        CHECK(api.scene_loaded_path(0, nullptr, 0) == static_cast<int32_t>(first.size()));
        CHECK(api.scene_loaded_path(2, nullptr, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.scene_loaded_path(-1, nullptr, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.scene_loaded_path(0, nullptr, -1) == to_status(bindings_error::INVALID_ARGUMENT));
        std::array<uint64_t, 2> some = {};
        CHECK(api.scene_roots(some.data(), 2) == 5);
        CHECK(api.scene_roots(nullptr, 0) == 5);
        CHECK(some[0] == fixture.base.active().roots()[0].entity.to_u64());
        CHECK(api.scene_roots(some.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
    }

    TEST_CASE("regression - sweep-2026-11-12 F438: active_path is the first loaded scene, not the latest additive") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const assets::asset_id sceneC = fixture.base.publish_scene("gamma", 1, 30, SCENE_C);
        const utf8_argument pathA = utf8(SCENE_A);
        const utf8_argument pathB = utf8(SCENE_B);
        const utf8_argument pathC = utf8(SCENE_C);
        const auto activePath = [&]() {
            return read_string([&](char *buffer, int32_t capacity) {
                return api.scene_active_path(buffer, capacity);
            });
        };
        const auto apply = [&]() {
            fixture.base.assets.flush();
            fixture.base.step();
        };

        REQUIRE(api.scene_request_load(pathB.data, pathB.length, 0) == 0);
        apply();
        CHECK(activePath() == fixture.sceneB.to_string());
        // Additive loads never change the active scene.
        REQUIRE(api.scene_request_load(pathA.data, pathA.length, 1) == 0);
        apply();
        REQUIRE(api.scene_loaded_count() == 2);
        CHECK(activePath() == fixture.sceneB.to_string());
        REQUIRE(api.scene_request_load(pathC.data, pathC.length, 1) == 0);
        apply();
        REQUIRE(api.scene_loaded_count() == 3);
        CHECK(activePath() == fixture.sceneB.to_string());
        // Unloading the active scene hands the role to the oldest remaining one (A, loaded before C).
        REQUIRE(api.scene_request_unload(pathB.data, pathB.length) == 0);
        apply();
        REQUIRE(api.scene_loaded_count() == 2);
        CHECK(activePath() == fixture.sceneA.to_string());
        const std::string second = read_string([&](char *buffer, int32_t capacity) {
            return api.scene_loaded_path(1, buffer, capacity);
        });
        CHECK(second == sceneC.to_string());
        // A REPLACE load unloads everything before it and becomes the active scene.
        REQUIRE(api.scene_request_load(pathB.data, pathB.length, 0) == 0);
        apply();
        REQUIRE(api.scene_loaded_count() == 1);
        CHECK(activePath() == fixture.sceneB.to_string());
    }

    TEST_CASE("regression - a recovered scene that was never saved has an empty path") {
        scene_fixture_pair fixture = {};
        conjure_native_api &api = fixture.base.api();
        const utf8_argument path = utf8(SCENE_A);
        REQUIRE(api.scene_request_load(path.data, path.length, 0) == 0);
        fixture.base.assets.flush();
        fixture.base.step();
        REQUIRE(api.scene_loaded_count() == 1);
        // As the editor leaves the record of such a scene: loaded, with no file and no asset.
        scene::scene_records records = fixture.base.scenes.capture_records();
        REQUIRE(records.scenes.size() == 1);
        records.scenes.front().info.path.clear();
        records.scenes.front().info.asset = {};
        fixture.base.scenes.restore_records(records);
        REQUIRE(api.scene_loaded_count() == 1);
        CHECK(api.scene_active_path(nullptr, 0) == 0);
        CHECK(api.scene_loaded_path(0, nullptr, 0) == 0);
    }

    TEST_CASE("scene - active_path is empty without a loaded scene") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        std::array<char, 16> buffer = {};
        CHECK(api.scene_active_path(buffer.data(), 16) == 0);
        CHECK(api.scene_active_path(buffer.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.scene_loaded_count() == 0);
        CHECK(api.scene_entity_count() == 0);
        CHECK(api.scene_structure_version() >= 1);
    }

    TEST_CASE("prefab - instantiate requires a resident prefab") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const conjure_uuid spare = uuid_of(fixture.unloaded);
        uint64_t root = 0;
        CHECK(api.prefab_instantiate(&spare, 0, nullptr, &root) == to_status(bindings_error::ASSET_NOT_LOADED));
        CHECK(root == 0);
        CHECK(api.prefab_instantiate(nullptr, 0, nullptr, &root) == to_status(bindings_error::INVALID_ARGUMENT));
        const conjure_uuid loaded = uuid_of(fixture.prefab);
        CHECK(api.prefab_instantiate(&loaded, 0, nullptr, nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        const conjure_uuid null = {};
        CHECK(api.prefab_instantiate(&null, 0, nullptr, &root) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.prefab_instantiate(&loaded, 999, nullptr, &root) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        // A uuid no source knows is refused without binding a slot for it (05: slots are never freed).
        const u32 slotsBefore = fixture.base.assets.stats().slots;
        const conjure_uuid unknown = uuid_of(test_uuid(4242));
        CHECK(api.prefab_instantiate(&unknown, 0, nullptr, &root) == to_status(bindings_error::ASSET_NOT_LOADED));
        std::array<uint64_t, 2> roots = {};
        CHECK(api.prefab_instantiate_many(&unknown, 0, 2, roots.data()) == to_status(bindings_error::ASSET_NOT_LOADED));
        CHECK(fixture.base.assets.stats().slots == slotsBefore);
    }

    TEST_CASE("regression - F661 single and batch spawns use the published prefab during reload") {
        prefab_fixture fixture = {};
        bare_fixture &base = fixture.base;
        const conjure_uuid prefab = uuid_of(fixture.prefab);
        // The replacement lamp has no bulb. Until publication both entry points must still copy the bulb.
        const ecs::entity lamp = base.create("replacement");
        CHECK(base.publish_prefab(lamp, "lamp", 1, "assets://prefabs/lamp.prefab.json") == fixture.prefab);
        base.assets.reload(fixture.prefab);
        CHECK(base.assets.state_of(fixture.prefab) == assets::asset_state::RELOADING);
        std::array<uint64_t, 3> roots = {};
        CHECK(base.api().prefab_instantiate(&prefab, 0, nullptr, &roots[0]) == 0);
        CHECK(base.api().prefab_instantiate_many(&prefab, 0, 2, &roots[1]) == 2);

        base.assets.flush();
        CHECK(base.assets.state_of(fixture.prefab) == assets::asset_state::LOADED);
        uint64_t latest = 0;
        REQUIRE(base.api().prefab_instantiate(&prefab, 0, nullptr, &latest) == 0);
        CHECK(base.active().tree().children_of(marshal::to_entity(latest)).empty());
        for (const uint64_t root : roots) {
            CAPTURE(root);
            REQUIRE(root != 0);
            CHECK(base.active().tree().children_of(marshal::to_entity(root)).size() == 1);
        }
    }

    TEST_CASE("regression - code sweep F591 an invalid prefab root pose creates or queues nothing") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const conjure_uuid prefab = uuid_of(fixture.prefab);
        const auto count = fixture.base.world.entity_count();
        conjure_transform value = {};
        value.position.x = 42.0f;
        value.scale = {1.0f, 1.0f, 1.0f};
        uint64_t root = 0;
        const auto instantiate = [&]() {
            CHECK(api.prefab_instantiate(&prefab, 0, &value, &root) == to_status(bindings_error::INVALID_ARGUMENT));
            CHECK(last_error_message().starts_with("prefab_instantiate: rotation (0, 0, 0, 0)"));
            CHECK(root == 0);
        };
        SUBCASE("immediate") {
            instantiate();
        }
        SUBCASE("deferred") {
            fixture.base.inside_scope([&](const conjure_query_scope &) { instantiate(); });
        }
        CHECK(fixture.base.world.entity_count() == count);
    }

    TEST_CASE("regression - code sweep F591 both prefab paths normalise the root without changing the input") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const conjure_uuid prefab = uuid_of(fixture.prefab);
        conjure_transform value = {};
        value.rotation.z = 3.0f;
        value.scale = {1.0f, 1.0f, 1.0f};
        uint64_t root = 0;
        SUBCASE("immediate") {
            REQUIRE(api.prefab_instantiate(&prefab, 0, &value, &root) == 0);
        }
        SUBCASE("deferred") {
            fixture.base.inside_scope([&](const conjure_query_scope &) {
                REQUIRE(api.prefab_instantiate(&prefab, 0, &value, &root) == 0);
            });
        }
        CHECK(value.rotation.z == 3.0f);
        conjure_transform read = {};
        REQUIRE(api.transform_get_local(root, &read) == 0);
        CHECK(read.rotation.z == 1.0f);
    }

    TEST_CASE("prefab - instantiate with a local transform and a parent") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity holder = fixture.base.create("holder");
        const conjure_uuid prefab = uuid_of(fixture.prefab);
        conjure_transform local = {};
        local.position = {5.0f, 0.0f, 0.0f};
        local.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        local.scale = {1.0f, 1.0f, 1.0f};
        uint64_t root = 0;
        CHECK(api.prefab_instantiate(&prefab, holder.to_u64(), &local, &root) == 0);
        REQUIRE(root != 0);
        const ecs::entity instance = marshal::to_entity(root);
        CHECK(fixture.base.active().tree().parent_of(instance) == holder);
        REQUIRE(fixture.base.active().tree().children_of(instance).size() == 1);
        const ecs::entity bulb = fixture.base.active().tree().children_of(instance)[0];
        conjure_transform read = {};
        CHECK(api.transform_get_local(root, &read) == 0);
        CHECK(read.position.x == 5.0f);
        CHECK(api.transform_get_world(bulb.to_u64(), &read) == 0);
        CHECK(read.position.x == 5.0f);
        CHECK(read.position.y == 2.0f);
        CHECK(api.prefab_is_instance_root(root) == 1);
        CHECK(api.prefab_is_instance_root(bulb.to_u64()) == 0);
        CONJURE_CHECK_OK(fixture.base.active().validate());
    }

    TEST_CASE("prefab - instantiate_many yields distinct roots") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity holder = fixture.base.create("holder");
        const conjure_uuid prefab = uuid_of(fixture.prefab);
        std::array<uint64_t, 5> roots = {};
        CHECK(api.prefab_instantiate_many(&prefab, holder.to_u64(), 5, roots.data()) == 5);
        for (usize index = 0; index < roots.size(); ++index) {
            CAPTURE(index);
            REQUIRE(roots[index] != 0);
            for (usize other = index + 1; other < roots.size(); ++other) {
                CHECK(roots[index] != roots[other]);
            }
            CHECK(fixture.base.active().tree().parent_of(marshal::to_entity(roots[index])) == holder);
            CHECK(api.prefab_is_instance_root(roots[index]) == 1);
        }
        CHECK(fixture.base.active().tree().children_of(holder).size() == 5);
        CHECK(api.prefab_instantiate_many(&prefab, 0, 0, roots.data()) == 0);
        CHECK(api.prefab_instantiate_many(&prefab, 0, -1, roots.data()) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.prefab_instantiate_many(&prefab, 0, 2, nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        const conjure_uuid spare = uuid_of(fixture.unloaded);
        CHECK(api.prefab_instantiate_many(&spare, 0, 2, roots.data()) == to_status(bindings_error::ASSET_NOT_LOADED));
    }

    TEST_CASE("prefab - source_of and is_instance_root") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const conjure_uuid prefab = uuid_of(fixture.prefab);
        uint64_t root = 0;
        REQUIRE(api.prefab_instantiate(&prefab, 0, nullptr, &root) == 0);
        conjure_uuid source = {};
        CHECK(api.prefab_source_of(root, &source) == 0);
        CHECK(marshal::to_uuid(source) == fixture.prefab);
        const ecs::entity plain = fixture.base.create("plain");
        CHECK(api.prefab_source_of(plain.to_u64(), &source) == to_status(bindings_error::COMPONENT_MISSING));
        CHECK(last_error_message() == "prefab_source_of: prefab_instance");
        CHECK(api.prefab_is_instance_root(plain.to_u64()) == 0);
        CHECK(api.prefab_source_of(root, nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.prefab_source_of(999, &source) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.prefab_is_instance_root(999) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("prefab - a loaded asset of another type is ASSET_TYPE_MISMATCH") {
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const assets::asset_id scene = fixture.base.publish_scene("notaprefab", 1, 30, "assets://scenes/n.scene.json");
        fixture.base.load_now(scene);
        const conjure_uuid wrong = uuid_of(scene);
        uint64_t root = 0;
        CHECK(api.prefab_instantiate(&wrong, 0, nullptr, &root) == to_status(bindings_error::ASSET_TYPE_MISMATCH));
        CHECK(root == 0);
    }

    TEST_CASE("prefab - a payload that failed to load is ASSET_NOT_LOADED") {
        log_capture logs = {};
        logs.allow_errors();
        prefab_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const assets::asset_id broken = test_uuid(40);
        const std::string garbage = "not json at all";
        fixture.base.add_blob(
          broken,
          assets::asset_type_traits<scene::prefab_asset>::id(),
          std::as_bytes(std::span<const char>(garbage.data(), garbage.size()))
        );
        const core::result<assets::asset_handle> loaded = fixture.base.assets.load_blocking(broken);
        CHECK_FALSE(loaded.has_value());
        CHECK(fixture.base.assets.state_of(broken) == assets::asset_state::FAILED);
        const conjure_uuid id = uuid_of(broken);
        uint64_t root = 0;
        CHECK(api.prefab_instantiate(&id, 0, nullptr, &root) == to_status(bindings_error::ASSET_NOT_LOADED));
        CHECK(root == 0);
    }
}
