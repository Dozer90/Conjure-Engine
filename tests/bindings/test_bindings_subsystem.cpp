#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "bindings_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/marshal.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/string_id.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_subsystem.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#include "bindings/entry_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "bindings/mesh_assignments.h"
    #include "conjure/assets/asset_database.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/core/vfs/file_system.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/world.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/material_asset.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// bindings_subsystem.h (docs/design/15_bindings.md 3.1, 10): startup step 16 fills and wraps the table before
// scripting's post_startup and has the runtime wrap the core entries before the game assembly loads (so the load's
// registrations are counted, through a hot reload and a second initialise too), does nothing without scripting,
// survives a failed startup, clears the residency when a scene unloads and resets the per-frame state in begin_frame.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    /// <summary>
    /// A subsystem added after the bindings whose startup fails, so the unwind runs the bindings' shutdown.
    /// </summary>
    class failing_subsystem final : public engine::engine_subsystem {
        public:
            failing_subsystem() = default;
            ~failing_subsystem() override = default;

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "failing";
            }

            [[nodiscard]] core::result<void> startup(engine::engine_context &) override {
                return core::make_error(bindings_error::INTERNAL, "provoked failure");
            }

            void shutdown(engine::engine_context &) override {}
    };

    void add_binary_source(engine::application &app, const assets::asset_id &id, std::string_view path) {
        std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<assets::binary_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = id;
        const std::string content = "bytes";
        const std::byte *begin = reinterpret_cast<const std::byte *>(content.data());
        owned->add(assets::make_cooked_blob(header, {}, std::vector<std::byte>(begin, begin + content.size())), path);
        if (app.context().assets->types().find("conjure.assets.binary") == nullptr) {
            CONJURE_REQUIRE_OK(assets::register_binary_asset_type(app.context().assets->types()));
        }
        app.context().assets->add_source(std::move(owned));
    }

    /// <summary>
    /// A scene asset of one root named held_root, whose guid is test_uuid(rootGuid) (two scenes loaded together
    /// need two guids).
    /// </summary>
    void add_scene_source(engine::application &app, const assets::asset_id &id, u64 rootGuid = 81) {
        std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<scene::scene_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = id;
        const std::string guid = test_uuid(rootGuid).to_string();
        const std::string text = "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"held\",\"settings\":{},"
          "\"roots\":[\"" + guid + "\"],\"archive\":{\"entities\":[{\"components\":{"
          "\"conjure.scene.name\":{\"value\":\"held_root\"},\"conjure.scene.guid\":{\"value\":\"" + guid + "\"}}}]}}";
        const std::byte *begin = reinterpret_cast<const std::byte *>(text.data());
        owned->add(assets::make_cooked_blob(header, {}, std::vector<std::byte>(begin, begin + text.size())));
        app.context().assets->add_source(std::move(owned));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The projectless application mounts an in-memory project. Exercise the real importer and cache.
    [[nodiscard]] assets::asset_id import_material(engine::engine_context &context, std::string_view name) {
        const std::string path = std::string(name) + ".cmat";
        CONJURE_REQUIRE_OK(context.filesystem->write_text_file("project://assets/" + path, "{}"));
        const auto added = context.assetDatabase->add_file("assets://" + path);
        CONJURE_REQUIRE_OK(added);
        const auto report = context.assetDatabase->import(std::array{added.value()}, *context.jobs);
        CONJURE_REQUIRE_OK(report);
        REQUIRE(report->sourcesImported == 1);
        return added.value();
    }

    [[nodiscard]] assets::asset_ref<renderer::material_asset> material_at(
      const engine::engine_context &context,
      ecs::entity target,
      usize index
    ) {
        const auto *mesh = std::as_const(*context.world).get<renderer::mesh_renderer_component>(target);
        REQUIRE(mesh != nullptr);
        return mesh->materials[index];
    }
#endif
}

TEST_SUITE("bindings/bindings_subsystem") {

    TEST_CASE("regression - code sweep F591 generic writes reject invalid poses before changing the entity") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const u32 type = fixture.active().ids().localTransform.value;
        scene::local_transform value = {};
        value.position.x = 42.0f;
        value.rotation = math::quat(0.0f, 0.0f, 0.0f, 0.0f);
        const auto check = [&](bool add, u64 id) {
#if !CONJURE_DISTRIBUTION
            const auto entry = add ? native_function_id::component_add : native_function_id::component_set;
            const u32 before = call_count(entry);
#endif
            if (add) {
                CHECK(api.component_add(id, type, &value) == 0);
                CHECK(last_error_message().starts_with("component_add: rotation (0, 0, 0, 0)"));
            } else {
                CHECK(api.component_set(id, type, &value) == 0);
                CHECK(last_error_message().starts_with("component_set: rotation (0, 0, 0, 0)"));
            }
            CHECK(last_error_code() == bindings_error::INVALID_ARGUMENT);
#if !CONJURE_DISTRIBUTION
            CHECK(call_count(entry) == before + 1u);
#endif
        };
        SUBCASE("live entities") {
            const u64 bare = api.entity_create(nullptr, 0);
            REQUIRE(bare != 0);
            check(true, bare);
            CHECK(api.component_has(bare, type) == 0);
            const ecs::entity existing = fixture.create("existing");
            check(false, existing.to_u64());
            const auto &local = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::local_transform>(existing));
            CHECK(local == scene::local_transform{});
        }
        SUBCASE("deferred writes to a reserved entity") {
            u64 reserved = 0;
            fixture.inside_scope([&](const conjure_query_scope &) {
                reserved = api.entity_create(nullptr, 0);
                REQUIRE(reserved != 0);
                check(true, reserved);
                check(false, reserved);
            });
            CHECK(api.entity_is_alive(reserved) == 1);
            CHECK(api.component_has(reserved, type) == 0);
        }
    }

    TEST_CASE("regression - code sweep F591 generic add and set normalise a copy of the pose") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const u32 type = fixture.active().ids().localTransform.value;
        const u64 entity = api.entity_create(nullptr, 0);
        REQUIRE(entity != 0);
        scene::local_transform value = {};
        value.rotation = math::quat(0.0f, 0.0f, 2.0f, 0.0f);
        REQUIRE(api.component_add(entity, type, &value) == 1);
        scene::local_transform read = {};
        REQUIRE(api.component_get(entity, type, &read) == 1);
        CHECK(read.rotation.y == 1.0f);
        CHECK(value.rotation.y == 2.0f);
        value.rotation = math::quat(-3.0f, 0.0f, 0.0f, 0.0f);
        REQUIRE(api.component_set(entity, type, &value) == 1);
        REQUIRE(api.component_get(entity, type, &read) == 1);
        CHECK(read.rotation.w == -1.0f);
        CHECK(value.rotation.w == -3.0f);
    }

    TEST_CASE("bindings_subsystem - startup fills the table before scripting's post_startup") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        scripting_bindings_subsystem *bindings = find_bindings(*app);
        REQUIRE(bindings != nullptr);
        CHECK(bindings->is_filled());
        CHECK(bindings->name() == "bindings");
        CHECK(bindings->context().world == app->context().world);
        CHECK(bindings->context().scenes == app->context().scenes);
        CHECK(bindings->context().physics == app->context().physics);
        CHECK(bindings->context().audio == app->context().audio);
        CHECK(bindings->context().modules != nullptr);
        CHECK(bindings->context().time == app->context().time);
        CHECK(scripting_bindings_subsystem::active_residency() == &bindings->residency());
        REQUIRE(app->context().scripting != nullptr);
        CHECK(app->context().scripting->status() == scripting::script_host_status::READY);
        conjure_native_api &api = app->context().scripting->native_api();
        for (void *const slot : scripting::native_api_slots(api)) {
            CHECK(slot != nullptr);
        }
        for (const native_entry_descriptor &descriptor : native_entry_descriptors()) {
            CAPTURE(function_name(descriptor.id));
            if (descriptor.ownedByBindings && group_compiled(descriptor.group)) {
                CHECK(is_implementation_installed(api, descriptor.id));
            }
#if !CONJURE_DISTRIBUTION
            CHECK(is_counting_installed(api, descriptor.id));          // the core entries too, after step 17
#endif
        }
        // The entries act on the application's world.
        reset_call_counters();
        const core::result<ecs::entity> player =
          app->context().scenes->active().create_entity(core::string_id("player"));
        CONJURE_REQUIRE_OK(player);
        conjure_transform local = {};
        CHECK(api.transform_get_local(player.value().to_u64(), &local) == 0);
        local.position.y = 3.0f;
        CHECK(api.transform_set_local(player.value().to_u64(), &local) == 0);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::transform_set_local) == 1);
#endif
        CHECK(api.modules_count() > 0);
        CONJURE_REQUIRE_OK(app->step_frame());
        app->shutdown();
        CHECK_FALSE(bindings->is_filled());
        CHECK(scripting_bindings_subsystem::active_residency() == nullptr);
        CHECK(active_context().world == nullptr);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - a second wrap after startup leaves query scopes and fixups working") {
        // wrap_with_counters used to chain the query_end hook behind its own counting thunk when called on a
        // table whose query_end was already filled and wrapped (a second startup, a fixture, a tool); the
        // first scope close then recursed until the stack overflowed.
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        scripting::script_runtime &runtime = *app->context().scripting;
        conjure_native_api &api = runtime.native_api();
        const auto wrapped = api.query_end;
        wrap_with_counters(api);
        wrap_with_counters(api);
        CHECK(api.query_end == wrapped);
        CHECK(is_scope_hook_installed(api));
#if !CONJURE_DISTRIBUTION
        CHECK(is_counting_installed(api, native_function_id::query_end));
#endif
        reset_call_counters();
        scene::scene &active = app->context().scenes->active();
        const core::result<ecs::entity> parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        std::array<u32, 1> transformIds = {app->context().components->id_of<scene::local_transform>().value};
        std::array<uint64_t, 2> created = {};
        scripting::null_script_host &host = static_cast<scripting::null_script_host &>(runtime.host());
        bool scopeReady = false;
        host.set_phase_hook([&](scripting::script_phase, f32) {
            conjure_query_scope scope = {};
            const bool begun = api.query_begin(transformIds.data(), 1, nullptr, 0, &scope) == 0;
            CHECK(begun);
            if (!begun) {
                return;
            }
            scopeReady = app->context().world->is_locked();
            CHECK(scopeReady);
            if (scopeReady) {
                CHECK(api.entity_create_many(2, parent.value().to_u64(), created.data()) == 2);
            }
            api.query_end(scope.scope_id);
            CHECK_FALSE(app->context().world->is_locked());
        });
        runtime.run_phase(scripting::script_phase::UPDATE, 1.0f / 60.0f);
        host.set_phase_hook({});
        REQUIRE(scopeReady);
        for (const uint64_t packed : created) {
            CHECK(app->context().world->is_alive(marshal::to_entity(packed)));
            CHECK(active.tree().parent_of(marshal::to_entity(packed)) == parent.value());
        }
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::query_begin) == 1);
        CHECK(call_count(native_function_id::query_end) == 1);
#endif
        app->shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - a core refill outside initialise gets the hook and the counters back at begin_frame") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        scripting::script_runtime &runtime = *app->context().scripting;
        conjure_native_api &api = runtime.native_api();
        CHECK(is_scope_hook_installed(api));
        // A refill that bypasses on_core_entries_filled (a tool or a test calling fill_core_native_entries on the
        // live table) writes the raw core entries back: the hook and the core thunks are gone until the bindings'
        // begin_frame notices.
        scripting::fill_core_native_entries(api);
        CHECK_FALSE(is_scope_hook_installed(api));
        CHECK_FALSE(is_counting_installed(api, native_function_id::query_begin));
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(is_scope_hook_installed(api));
#if !CONJURE_DISTRIBUTION
        CHECK(is_counting_installed(api, native_function_id::query_begin));
        CHECK(is_counting_installed(api, native_function_id::query_end));
        CHECK(is_counting_installed(api, native_function_id::transform_set_local));
#endif
        // The re-installed hook applies the scene fixups of a locked entry at the scope close again.
        scene::scene &active = app->context().scenes->active();
        std::array<u32, 1> transformIds = {app->context().components->id_of<scene::local_transform>().value};
        uint64_t created = 0;
        scripting::null_script_host &host = static_cast<scripting::null_script_host &>(runtime.host());
        bool begun = false;
        host.set_phase_hook([&](scripting::script_phase, f32) {
            conjure_query_scope scope = {};
            begun = api.query_begin(transformIds.data(), 1, nullptr, 0, &scope) == 0;
            CHECK(begun);
            if (!begun) {
                return;
            }
            CHECK(api.entity_create_many(1, 0, &created) == 1);
            CHECK(bindings::detail::pending_fixup_count() == 1);
            api.query_end(scope.scope_id);
            CHECK(bindings::detail::pending_fixup_count() == 0);
        });
        runtime.run_phase(scripting::script_phase::UPDATE, 1.0f / 60.0f);
        host.set_phase_hook({});
        REQUIRE(begun);
        CHECK(app->context().world->is_alive(marshal::to_entity(created)));
        CHECK(active.tree().parent_of(marshal::to_entity(created)).is_null());
        app->shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-H the game assembly load at startup is counted") {
        // The registrations script_runtime::initialise's game assembly load makes used to run through the raw core
        // entries: the core slots were wrapped only in the bindings' post_startup, after scripting's had loaded the
        // assembly, so script_register_class and script_register_field read 0 calls although they were called.
        log_capture logs = {};
        temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(
          "Game.classes.json",
          R"({"classes":[{"name":"Game.Counted","fields":[{"name":"speed","kind":"FLOAT"},)"
          R"({"name":"count","kind":"INT32"}]}]})"
        ));
        engine::engine_config config = headless_config();
        config.scripting.gameAssembly = directory.file("Game.dll");
        std::unique_ptr<engine::application> app = make_app(config);
        reset_call_counters();
        CONJURE_REQUIRE_OK(app->initialise());
        scripting_bindings_subsystem *bindings = find_bindings(*app);
        REQUIRE(bindings != nullptr);
        REQUIRE(app->context().scripting != nullptr);
        scripting::script_runtime &runtime = *app->context().scripting;
        REQUIRE(runtime.is_assembly_loaded());
        REQUIRE(runtime.classes().find("Game.Counted") != nullptr);
        CHECK(runtime.on_core_entries_filled.is_bound());
        CHECK(is_scope_hook_installed(runtime.native_api()));
#if !CONJURE_DISTRIBUTION
        // One class with two fields: one register_class and two register_field calls, each counted once.
        CHECK(call_count(native_function_id::script_register_class) == 1);
        CHECK(call_count(native_function_id::script_register_field) == 2);
#endif

        SUBCASE("a hot reload calls through the same thunks and counts each call once") {
            CONJURE_REQUIRE_OK(runtime.reload_game_assembly(directory.file("Game.dll")));
            CHECK(is_scope_hook_installed(runtime.native_api()));
#if !CONJURE_DISTRIBUTION
            CHECK(call_count(native_function_id::script_register_class) == 2);
            CHECK(call_count(native_function_id::script_register_field) == 4);
#endif
        }

        SUBCASE("a runtime initialised again after shutdown is wrapped before its load, without a frame") {
            runtime.shutdown();
            scripting::script_runtime_config again = {};
            again.host.backend = scripting::script_backend::NULL_HOST;
            again.gameAssemblyPath = directory.file("Game.dll");
            CONJURE_REQUIRE_OK(runtime.initialise(again));
            CHECK(is_scope_hook_installed(runtime.native_api()));
#if !CONJURE_DISTRIBUTION
            CHECK(is_counting_installed(runtime.native_api(), native_function_id::script_register_class));
            CHECK(call_count(native_function_id::script_register_class) == 2);
            CHECK(call_count(native_function_id::script_register_field) == 4);
#endif
        }

        SUBCASE("the bindings' shutdown unbinds the hook, and a second shutdown is safe") {
            bindings->shutdown(app->context());
            CHECK_FALSE(runtime.on_core_entries_filled.is_bound());
            bindings->shutdown(app->context());
            CHECK_FALSE(runtime.on_core_entries_filled.is_bound());
        }

        app->shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_subsystem - startup without scripting is a no-op") {
        log_capture logs = {};
        engine::engine_config config = headless_config();
        config.scripting.enabled = false;
        std::unique_ptr<engine::application> app = make_app(config);
        CONJURE_REQUIRE_OK(app->initialise());
        scripting_bindings_subsystem *bindings = find_bindings(*app);
        REQUIRE(bindings != nullptr);
        CHECK_FALSE(bindings->is_filled());
        CHECK(bindings->context().world == nullptr);
        CHECK(scripting_bindings_subsystem::active_residency() == nullptr);
        CONJURE_REQUIRE_OK(app->step_frame());
        app->shutdown();
    }

    TEST_CASE("bindings_subsystem - shutdown is safe after a failed startup and when called twice") {
        log_capture logs = {};
        logs.allow_errors();
        std::unique_ptr<engine::application> app = make_app(headless_config());
        app->add_subsystem(std::make_unique<failing_subsystem>());
        const core::result<void> started = app->initialise();
        CHECK_FALSE(started.has_value());
        CHECK(app->state() == engine::application_state::CREATED);
        CHECK(scripting_bindings_subsystem::active_residency() == nullptr);
        CHECK(active_context().world == nullptr);
        app->shutdown();
        app->shutdown();
        // A fresh subsystem can also be shut down without ever starting.
        scripting_bindings_subsystem untouched = {};
        engine::engine_context context = {};
        untouched.shutdown(context);
        untouched.shutdown(context);
        untouched.begin_frame(context);
        CHECK_FALSE(untouched.is_filled());
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("bindings_subsystem - #445 a scene unload collects script-assigned materials immediately") {
        auto app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &context = app->context();
        auto &scenes = *context.scenes;
        const auto sceneId = test_uuid(82);
        add_scene_source(*app, sceneId);
        const auto loaded = scenes.load(sceneId, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(loaded);
        const auto info = scenes.info(loaded.value());
        REQUIRE(info.has_value());
        REQUIRE(info->roots.size() == 1);
        const ecs::entity root = info->roots.front();
        CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(root));
        const auto material = import_material(context, "held");
        const auto id = marshal::from_uuid(material);
        auto &api = context.scripting->native_api();
        REQUIRE(api.render_mesh_set_asset(root.to_u64(), 7, &id) == 0);
        context.assets->flush();
        CONJURE_REQUIRE_NOT_NULL(find_bindings(*app)).begin_frame(context);
        CONJURE_UNUSED(context.assets->collect());
        REQUIRE(context.assets->state_of(material) == assets::asset_state::LOADED);
        REQUIRE(material_at(context, root, 7).id() == material);
        SUBCASE("unload an enabled Mesh Renderer") {
            CONJURE_REQUIRE_OK(scenes.unload(loaded.value()));
        }
        SUBCASE("unload an already disabled Mesh Renderer") {
            const auto type = context.world->registry().id_of<renderer::mesh_renderer_component>();
            CONJURE_REQUIRE_OK(context.world->set_component_enabled(root, type, false));
            CONJURE_REQUIRE_OK(scenes.unload(loaded.value()));
        }
        // No further frame or explicit collection. Unload itself must release the last hold.
        CHECK(context.assets->state_of(material) == assets::asset_state::UNLOADED);
        app->shutdown();
    }

    TEST_CASE("bindings_subsystem - #445 switching off cancels only the pending material") {
        auto app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &context = app->context();
        auto &world = *context.world;
        auto &api = context.scripting->native_api();
        auto &bindings = CONJURE_REQUIRE_NOT_NULL(find_bindings(*app));
        const auto entity = world.create_entity();
        CONJURE_REQUIRE_OK(entity);
        const auto target = entity.value();
        const auto type = world.registry().id_of<renderer::mesh_renderer_component>();
        CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(target));
        const auto previous = import_material(context, "before");
        const auto replacement = import_material(context, "after");
        const auto first = marshal::from_uuid(previous);
        const auto second = marshal::from_uuid(replacement);
        REQUIRE(api.render_mesh_set_asset(target.to_u64(), 0, &first) == 0);
        context.assets->flush();
        bindings.begin_frame(context);
        REQUIRE(material_at(context, target, 0).id() == previous);
        REQUIRE(api.render_mesh_set_asset(target.to_u64(), 0, &second) == 0);
        REQUIRE(material_at(context, target, 0).id() == previous);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, type, false));
        context.assets->flush();
        bindings.begin_frame(context);
        CONJURE_UNUSED(context.assets->collect());
        CHECK(context.assets->state_of(previous) == assets::asset_state::LOADED);
        CHECK(context.assets->state_of(replacement) == assets::asset_state::UNLOADED);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, type, true));
        CHECK(material_at(context, target, 0).id() == previous);
        CHECK(material_at(context, target, 0).get() != nullptr);
        app->shutdown();
    }

    TEST_CASE("bindings_subsystem - #445 a failed reimport still allows the last good material") {
        log_capture logs = {};
        logs.allow_errors();
        auto app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &context = app->context();
        const auto material = import_material(context, "door");
        const auto entity = context.world->create_entity();
        CONJURE_REQUIRE_OK(entity);
        const auto target = entity.value();
        CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(target));
        {
            const auto held = context.assets->load_blocking(material);
            CONJURE_REQUIRE_OK(held);
            CONJURE_REQUIRE_OK(context.filesystem->write_text_file("project://assets/door.cmat", "{"));
            const auto failed = context.assetDatabase->import(std::array{material}, *context.jobs);
            CONJURE_REQUIRE_OK(failed);
            REQUIRE(failed->sourcesFailed == 1);
            REQUIRE(context.assetDatabase->status_of(material) == assets::asset_record_status::IMPORT_FAILED);
            REQUIRE(context.assets->state_of(material) == assets::asset_state::LOADED);
            const auto id = marshal::from_uuid(material);
            REQUIRE(context.scripting->native_api().render_mesh_set_asset(target.to_u64(), 3, &id) == 0);
            const auto applied = material_at(context, target, 3);
            REQUIRE(applied.id() == material);
            REQUIRE(applied.get() != nullptr);
            CHECK(applied.get() == held->get<renderer::material_asset>());
        }
        CONJURE_UNUSED(context.assets->collect());
        CHECK(material_at(context, target, 3).get() != nullptr);
        app->shutdown();
    }

    TEST_CASE("bindings_subsystem - #445 10000 settled assignments require zero frame lookups") {
        auto app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &context = app->context();
        auto &bindings = CONJURE_REQUIRE_NOT_NULL(find_bindings(*app));
        auto &api = context.scripting->native_api();
        const auto &assignments = CONJURE_REQUIRE_NOT_NULL(active_context().meshAssignments);
        const auto material = import_material(context, "shared");
        const auto id = marshal::from_uuid(material);
        constexpr usize COUNT = 10'000;
        std::vector<ecs::entity> targets = {};
        targets.reserve(COUNT);
        for (usize i = 0; i < COUNT; ++i) {
            const auto created = context.world->create_entity();
            CONJURE_REQUIRE_OK(created);
            targets.push_back(created.value());
            CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(created.value()));
            REQUIRE(api.render_mesh_set_asset(created->to_u64(), 1, &id) == 0);
        }
        REQUIRE(assignments.queued_count() == COUNT);
        context.assets->flush();
        bindings.begin_frame(context);
        CONJURE_UNUSED(context.assets->collect());
        for (const auto target : targets) {
            const auto applied = material_at(context, target, 1);
            REQUIRE(applied.id() == material);
            REQUIRE(applied.get() != nullptr);
        }
        // The frame guard uses this exact count. Zero bypasses the entire assignment update.
        for (u32 frame = 0; frame < 3; ++frame) {
            CHECK(assignments.queued_count() == 0);
            bindings.begin_frame(context);
        }
        const auto other = marshal::from_uuid(import_material(context, "next"));
        REQUIRE(api.render_mesh_set_asset(targets.back().to_u64(), 1, &other) == 0);
        CHECK(assignments.queued_count() == 1);
        context.assets->flush();
        bindings.begin_frame(context);
        CHECK(assignments.queued_count() == 0);
        CHECK(material_at(context, targets.front(), 1).id() == material);
        CHECK(material_at(context, targets.back(), 1).id() == marshal::to_uuid(other));
        app->shutdown();
    }
#endif

    TEST_CASE("bindings_subsystem - a scene unload clears the residency") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        scripting_bindings_subsystem *bindings = find_bindings(*app);
        REQUIRE(bindings != nullptr);
        const assets::asset_id blob = test_uuid(7);
        add_binary_source(*app, blob, "assets://data/held.bytes");
        conjure_native_api &api = app->context().scripting->native_api();
        const conjure_uuid id = marshal::from_uuid(blob);
        CHECK(api.asset_load(&id, 0, 1) == 0);
        CHECK(bindings->residency().size() == 1);
        // A loaded scene unloads: on_before_unload fires and the residency empties.
        const assets::asset_id sceneId = test_uuid(8);
        add_scene_source(*app, sceneId);
        const core::result<scene::scene_id> loaded = app->context().scenes->load(sceneId, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(bindings->residency().size() == 1);
        CONJURE_REQUIRE_OK(app->context().scenes->unload(loaded.value()));
        CHECK(bindings->residency().size() == 0);
        app->shutdown();
    }

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-G an additive unload keeps the residency of the others") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        scripting_bindings_subsystem *bindings = find_bindings(*app);
        REQUIRE(bindings != nullptr);
        const assets::asset_id blob = test_uuid(7);
        add_binary_source(*app, blob, "assets://data/held.bytes");
        const assets::asset_id firstScene = test_uuid(8);
        const assets::asset_id secondScene = test_uuid(9);
        add_scene_source(*app, firstScene, 81);
        add_scene_source(*app, secondScene, 82);
        scene::scene_manager &scenes = *app->context().scenes;
        const core::result<scene::scene_id> first = scenes.load(firstScene, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(first);
        const core::result<scene::scene_id> second = scenes.load(secondScene, scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(second);
        conjure_native_api &api = app->context().scripting->native_api();
        const conjure_uuid id = marshal::from_uuid(blob);
        REQUIRE(api.asset_load(&id, 0, 1) == 0);
        REQUIRE(bindings->residency().size() == 1);

        SUBCASE("the holds outlive an additive unload and end when the last scene leaves nothing behind") {
            // A hold carries no scene: the scripts of the scene that stays may still use it.
            CONJURE_REQUIRE_OK(scenes.unload(second.value()));
            CHECK(bindings->residency().size() == 1);
            CHECK(bindings->residency().holds(blob));
            CONJURE_REQUIRE_OK(scenes.unload(first.value()));
            CHECK(bindings->residency().size() == 0);
        }
        SUBCASE("an entity of no scene record keeps the holds past the last record's unload") {
            // A runtime-spawned or unsaved authored entity belongs to no record (SCENE_ID_AUTHORED) and its scripts
            // may still use the hold, so the last record's unload is not the end of everything.
            CONJURE_REQUIRE_OK(scenes.active().create_entity(core::string_id("spawned")));
            CONJURE_REQUIRE_OK(scenes.unload(second.value()));
            CONJURE_REQUIRE_OK(scenes.unload(first.value()));
            CHECK(scenes.loaded_scenes().empty());
            CHECK(bindings->residency().holds(blob));
            scenes.unload_all();
            CHECK(bindings->residency().size() == 0);
        }
        SUBCASE("an entity spawned under the last scene's root dies with it and ends the holds") {
            const std::optional<scene::loaded_scene_info> info = scenes.info(first.value());
            REQUIRE(info.has_value());
            REQUIRE(info->roots.size() == 1);
            CONJURE_REQUIRE_OK(scenes.active().create_entity(core::string_id("child"), info->roots[0]));
            CONJURE_REQUIRE_OK(scenes.unload(second.value()));
            CHECK(bindings->residency().holds(blob));
            CONJURE_REQUIRE_OK(scenes.unload(first.value()));
            CHECK(bindings->residency().size() == 0);
        }
        SUBCASE("unload_all ends the holds") {
            scenes.unload_all();
            CHECK(bindings->residency().size() == 0);
        }
        app->shutdown();
    }

    TEST_CASE("bindings_subsystem - begin_frame clears the last error and the rate-limit bits") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        conjure_native_api &api = app->context().scripting->native_api();
        conjure_transform local = {};
        CHECK(api.transform_get_local(999, &local) == to_status(bindings_error::ENTITY_NOT_ALIVE));
#if !CONJURE_DISTRIBUTION
        CHECK(bindings::detail::failure_logged_this_frame(native_function_id::transform_get_local));
#endif
        CHECK(last_error_code() == bindings_error::ENTITY_NOT_ALIVE);
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK_FALSE(bindings::detail::failure_logged_this_frame(native_function_id::transform_get_local));
        CHECK(last_error_code() == bindings_error::NONE);
        CHECK(last_error_message().empty());
        app->shutdown();
    }

    TEST_CASE("bindings_subsystem - the engine's frame index reaches diagnostics_check") {
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        conjure_native_api &api = app->context().scripting->native_api();
        CONJURE_REQUIRE_OK(app->step_frame());
        CONJURE_REQUIRE_OK(app->step_frame());
        const utf8_argument name = utf8("frames.counted");
        CHECK(api.diagnostics_check(name.data, name.length, 1, nullptr, 0) == 0);
        const std::vector<engine::diagnostics::check_record> records = app->context().checks->records();
        REQUIRE(records.size() == 1);
        CHECK(records[0].frame == app->time().frameIndex);
        CHECK(app->context().checks->all_passed());
        app->shutdown();
    }
}
