#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "scripting_test_support.h"

#include "conjure/core/delegate.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/result.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/world.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_fields.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/scripting/scripting_error.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    constexpr std::string_view PLAYER = "Game.Player";
    constexpr std::string_view ENEMY = "Game.Enemy";

    [[nodiscard]] script_class_info player_class() {
        const std::initializer_list<script_callback> callbacks = {
          script_callback::CREATE, script_callback::UPDATE, script_callback::COLLISION_ENTER
        };
        return make_class(PLAYER, callbacks, {
          make_field("speed", script_field_kind::FLOAT, "2.5"),
          make_field("name", script_field_kind::STRING, "\"p\""),
          make_field("target", script_field_kind::ENTITY, "0"),
        });
    }

    [[nodiscard]] script_class_info enemy_class() {
        return make_class(ENEMY, {script_callback::UPDATE, script_callback::TRIGGER_ENTER}, {
          make_field("hp", script_field_kind::INT32, "10"),
        });
    }

    /// <summary>
    /// A fixture with both classes loaded; mode chosen by the test.
    /// </summary>
    struct loaded_fixture : scripting_fixture {
        loaded_fixture(std::initializer_list<std::string_view> others = {}) {
            std::vector<script_class_info> types = {player_class(), enemy_class()};
            for (const auto name : others) {
                auto type = enemy_class();
                type.fullName = name;
                type.hash = hash_of(name);
                types.push_back(std::move(type));
            }
            load_fake_classes(std::move(types));
        }

        [[nodiscard]] i32 slot_of(script_entry_id id) const {
            const script_entry *entryValue = runtime.entry(id);
            return entryValue == nullptr ? INVALID_SLOT : entryValue->managedSlot;
        }
    };

    /// <summary>
    /// What a Distribution runtime host does once its startup has ended (engine::application, CONVENTIONS.md section
    /// 9), in every configuration: the runtime-loading gate enforced and its startup window closed. The process
    /// defaults come back when it goes: the build's enforcement and an open window.
    /// </summary>
    class closed_loading_gate {
        public:
            closed_loading_gate() {
                core::runtime_loading::set_enforced(true);
                core::runtime_loading::close_startup_window();
            }

            ~closed_loading_gate() {
                core::runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
                core::runtime_loading::open_startup_window();
            }

            closed_loading_gate(const closed_loading_gate &) = delete;
            closed_loading_gate &operator=(const closed_loading_gate &) = delete;
    };

    /// <summary>
    /// The entities whose instance ran the create hook (OnCreate) and the reload hook (OnReload), in call order.
    /// A case declares it before its fixture, so it outlives the hooks that point at it.
    /// </summary>
    struct lifecycle_tally {
        std::vector<ecs::entity> created = {};
        std::vector<ecs::entity> reloaded = {};

        void install(null_script_host &host) {
            host.set_create_hook([this](const conjure_create_request &request, i32) {
                created.push_back(ecs::entity::from_u64(request.entity));
            });
            host.set_reload_hook([this](const conjure_create_request &request, i32) {
                reloaded.push_back(ecs::entity::from_u64(request.entity));
            });
        }

        [[nodiscard]] usize created_count(ecs::entity entity) const {
            return static_cast<usize>(std::count(created.begin(), created.end(), entity));
        }

        [[nodiscard]] usize reloaded_count(ecs::entity entity) const {
            return static_cast<usize>(std::count(reloaded.begin(), reloaded.end(), entity));
        }
    };

    /// <summary>
    /// An entity_name_source over a plain list, standing in for the bindings' scene source: it keeps the names of
    /// one world while 'keeping' is true and counts every call the runtime makes. A case declares it before its
    /// fixture, so it outlives the runtime that points at it.
    /// </summary>
    class fake_name_source final : public entity_name_source {
        public:
            const ecs::world *keptWorld = nullptr;
            bool keeping = true;
            std::vector<std::pair<ecs::entity, std::string>> names = {};
            u32 assigns = 0;
            mutable u32 reads = 0;                          // counted by the const name_of
            u32 finds = 0;

        public:
            fake_name_source() = default;
            ~fake_name_source() override = default;

            fake_name_source(const fake_name_source &) = delete;
            fake_name_source &operator=(const fake_name_source &) = delete;

        public:
            [[nodiscard]] bool keeps_names_of(const ecs::world &world) const noexcept override {
                return keeping && &world == keptWorld;
            }

            [[nodiscard]] std::string_view name_of(ecs::entity entity) const noexcept override {
                ++reads;
                for (const std::pair<ecs::entity, std::string> &named : names) {
                    if (named.first == entity) {
                        return named.second;
                    }
                }
                return {};
            }

            [[nodiscard]] ecs::entity find(std::string_view name) override {
                ++finds;
                for (const std::pair<ecs::entity, std::string> &named : names) {
                    if (named.second == name) {
                        return named.first;
                    }
                }
                return ecs::NULL_ENTITY;
            }

            void assign(ecs::entity entity, std::string_view name) override {
                ++assigns;
                std::erase_if(names, [entity](const std::pair<ecs::entity, std::string> &named) {
                    return named.first == entity;
                });
                if (!name.empty()) {
                    names.emplace_back(entity, std::string(name));
                }
            }
    };

    /// <summary>
    /// The create request the recorder holds for an entity (nullptr when there is none).
    /// </summary>
    [[nodiscard]] const null_host_recorder::create_record *create_of(const null_script_host &host, ecs::entity entity) {
        for (const null_host_recorder::create_record &record : host.recorder().creates()) {
            if (record.entity == entity.to_u64()) {
                return &record;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// What an on_core_entries_filled hook saw, and the runtime it reads the host from. The hook installs
    /// counted_register_class over script_register_class, which counts and forwards to the entry it replaced.
    /// </summary>
    struct core_entries_probe {
        script_runtime *runtime = nullptr;
        u32 hookCalls = 0;
        bool coreFilled = false;            // every core slot was set when the hook ran
        bool hostReady = false;             // the host had run its handshake already
        usize loadsBefore = 0;              // assemblies the null host had loaded already
        bool replacedOwnWrap = false;       // the slot the hook replaced was its own wrap (a double wrap)
    };

    using register_class_entry = void (*)(const conjure_script_class_desc *desc);

    register_class_entry sReplacedRegisterClass = nullptr;
    u32 sCountedRegisterClassCalls = 0;

    void counted_register_class(const conjure_script_class_desc *desc) {
        ++sCountedRegisterClassCalls;
        sReplacedRegisterClass(desc);
    }

    /// <summary>
    /// The hook of the on_core_entries_filled cases: records what it saw into 'probe' and wraps
    /// script_register_class.
    /// </summary>
    [[nodiscard]] core::delegate<void(conjure_native_api &)> probing_hook(core_entries_probe &probe) {
        core_entries_probe *target = &probe;
        return core::delegate<void(conjure_native_api &)>::bind([target](conjure_native_api &table) {
            ++target->hookCalls;
            const std::span<void *const> coreSlots = native_api_slots(table).first(NATIVE_API_CORE_ENTRY_COUNT);
            target->coreFilled = std::all_of(coreSlots.begin(), coreSlots.end(), [](void *slot) {
                return slot != nullptr;
            });
            script_host &host = target->runtime->host();
            target->hostReady = host.status() == script_host_status::READY;
            target->loadsBefore = static_cast<null_script_host &>(host).recorder().loaded_assemblies().size();
            target->replacedOwnWrap = table.script_register_class == &counted_register_class;
            sReplacedRegisterClass = table.script_register_class;
            table.script_register_class = &counted_register_class;
        });
    }
}

TEST_SUITE("scripting/script_runtime") {

    TEST_CASE("script_runtime - edit mode stores JSON and creates no instances") {
        loaded_fixture fixture = {};
        CHECK(fixture.runtime.mode() == script_mode::EDIT);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), json(R"({"speed": 9})").root());
        REQUIRE(id.is_valid());
        fixture.runtime.flush_pending();
        CHECK(fixture.null_host().live_slot_count() == 0);
        CHECK(fixture.runtime.stats().liveInstances == 0);
        const script_entry *entryValue = fixture.runtime.entry(id);
        REQUIRE(entryValue != nullptr);
        CHECK_FALSE(entryValue->is_live());
        CHECK(entryValue->fields.root()["speed"].as_i64() == 9);
        CHECK(fixture.world.has<script_component>(entity));
        CHECK(fixture.runtime.scripts_of(entity).size() == 1);
        CHECK(fixture.runtime.scripts_of(entity)[0] == id);
        CHECK(fixture.runtime.frame_block().in_play_mode == 0);
    }

    TEST_CASE("script_runtime - entering play creates every entry in one batch") {
        loaded_fixture fixture = {};
        std::vector<script_entry_id> ids = {};
        for (int index = 0; index < 3; ++index) {
            const ecs::entity entity = fixture.create_entity();
            ids.push_back(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
            ids.push_back(fixture.runtime.add_script(entity, hash_of(ENEMY), {}));
        }
        fixture.null_host().reset_recorder();
        fixture.runtime.set_mode(script_mode::PLAY);
        CHECK(fixture.runtime.mode() == script_mode::PLAY);
        CHECK(fixture.runtime.frame_block().in_play_mode == 1);
        CHECK(fixture.null_host().recorder().count("create_instances") == 1);
        CHECK(fixture.null_host().recorder().creates().size() == 6);
        CHECK(fixture.null_host().live_slot_count() == 6);
        CHECK(fixture.runtime.stats().liveInstances == 6);
        for (const script_entry_id id : ids) {
            CHECK(fixture.slot_of(id) != INVALID_SLOT);
            CHECK(fixture.runtime.entry_of_slot(fixture.slot_of(id)) == id);
        }
        // The initial blob carries the defaults of the class.
        const auto &firstCreate = fixture.null_host().recorder().creates()[0];
        CHECK(firstCreate.classHash == hash_of(PLAYER));
        CHECK((firstCreate.flags & CREATE_FLAG_ALREADY_STARTED) == 0);
        const core::result<core::json::document> decoded = blob_to_json(player_class(), firstCreate.fields);
        CONJURE_REQUIRE_OK(decoded);
        CHECK(decoded.value().root()["speed"].as_f64() == doctest::Approx(2.5));
        CHECK(decoded.value().root()["name"].as_string() == "p");

        // Setting the same mode again is a no-op.
        fixture.runtime.set_mode(script_mode::PLAY);
        CHECK(fixture.null_host().recorder().count("create_instances") == 1);
    }

    TEST_CASE("script_runtime - add_script in play mode creates after the flush") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        REQUIRE(id.is_valid());
        CHECK(fixture.slot_of(id) == INVALID_SLOT);
        CHECK(fixture.runtime.stats().pendingCreates == 1);
        fixture.runtime.flush_pending();
        CHECK(fixture.slot_of(id) == 0);
        CHECK(fixture.runtime.stats().pendingCreates == 0);
        CHECK(fixture.null_host().slot_entity(0) == entity.to_u64());
        CHECK(fixture.null_host().slot_class(0) == hash_of(PLAYER));
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F631: add_script on a locked world defers a first script without asserting"
    ) {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity fresh = fixture.create_entity();
        const ecs::entity holder = fixture.create_entity();
        REQUIRE(fixture.runtime.add_script(holder, hash_of(PLAYER), {}).is_valid());
        script_entry_id deferred = {};
        {
            const ecs::iteration_scope lock = fixture.world.lock_iteration();
            // No script_component yet: adding one is structural, so the component is recorded for the flush (an
            // assert before F631, a refusal with a WARN before code sweep F069).
            deferred = fixture.runtime.add_script(fresh, hash_of(PLAYER), {});
            CHECK(deferred.is_valid());
            CHECK_FALSE(fixture.world.has<script_component>(fresh));
            // The holder's set exists: a further script only joins it.
            CHECK(fixture.runtime.add_script(holder, hash_of(ENEMY), {}).is_valid());
        }
        // The end of the next phase flushes the deferred requests and creates the instance.
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.world.has<script_component>(fresh));
        CHECK(fixture.slot_of(deferred) != INVALID_SLOT);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F069: AddScript inside a query scope adds the script when the scope closes") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const conjure_native_api &api = fixture.runtime.native_api();
        const ecs::entity holder = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(holder));
        const ecs::entity fresh = fixture.create_entity();
        const ecs::entity other = fixture.create_entity();
        const std::array<u32, 1> scoped = {fixture.registry.id_of<test_position>().value};
        script_entry_id first = {};
        script_entry_id second = {};
        script_entry_id otherFirst = {};
        script_entry_id otherSecond = {};
        script_entry_id onReserved = {};
        ecs::entity reserved = {};
        bool opened = false;
        bool componentInside = true;
        fixture.null_host().set_phase_hook([&](script_phase phase, f32) {
            if (phase != script_phase::UPDATE) {
                return;
            }
            conjure_query_scope scope = {};
            opened = api.query_begin(scoped.data(), 1, nullptr, 0, &scope) == 0;
            // Two fresh entities, interleaved: each script joins its own entity's waiting set.
            first = fixture.runtime.add_script(fresh, hash_of(PLAYER), {});
            otherFirst = fixture.runtime.add_script(other, hash_of(ENEMY), {});
            second = fixture.runtime.add_script(fresh, hash_of(ENEMY), {});
            otherSecond = fixture.runtime.add_script(other, hash_of(PLAYER), {});
            reserved = ecs::entity::from_u64(api.entity_create(nullptr, 0));
            onReserved = fixture.runtime.add_script(reserved, hash_of(ENEMY), {});
            componentInside = fixture.world.has<script_component>(fresh);
            api.query_end(scope.scope_id);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});

        REQUIRE(opened);
        CHECK_FALSE(componentInside);
        REQUIRE(first.is_valid());
        REQUIRE(second.is_valid());
        REQUIRE(otherFirst.is_valid());
        REQUIRE(otherSecond.is_valid());
        REQUIRE(onReserved.is_valid());
        // Both scripts of the scope share the one set the flush gave the entity, in call order.
        CHECK(first.setHandle == second.setHandle);
        CHECK(first.entryIndex == 0);
        CHECK(second.entryIndex == 1);
        const script_component &component =
          CONJURE_REQUIRE_NOT_NULL(std::as_const(fixture.world).get<script_component>(fresh));
        CHECK(component.setHandle == first.setHandle);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(first)).classHash == hash_of(PLAYER));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(second)).classHash == hash_of(ENEMY));
        // The other entity has a set of its own, held by its own component, with its scripts in call order.
        CHECK(otherFirst.setHandle != first.setHandle);
        CHECK(otherFirst.setHandle == otherSecond.setHandle);
        CHECK(otherFirst.entryIndex == 0);
        CHECK(otherSecond.entryIndex == 1);
        const script_component &otherComponent =
          CONJURE_REQUIRE_NOT_NULL(std::as_const(fixture.world).get<script_component>(other));
        CHECK(otherComponent.setHandle == otherFirst.setHandle);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(otherFirst)).classHash == hash_of(ENEMY));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(otherSecond)).classHash == hash_of(PLAYER));
        // The end of the phase created the instances, as for a script added outside a scope.
        CHECK(fixture.slot_of(first) != INVALID_SLOT);
        CHECK(fixture.slot_of(second) != INVALID_SLOT);
        CHECK(fixture.null_host().slot_entity(fixture.slot_of(first)) == fresh.to_u64());
        CHECK(fixture.slot_of(otherFirst) != INVALID_SLOT);
        CHECK(fixture.slot_of(otherSecond) != INVALID_SLOT);
        CHECK(fixture.null_host().slot_entity(fixture.slot_of(otherFirst)) == other.to_u64());
        CHECK(fixture.null_host().slot_entity(fixture.slot_of(otherSecond)) == other.to_u64());
        // The entity entity_create reserved in the scope exists with its script, as before.
        CHECK(fixture.world.is_alive(reserved));
        CHECK(fixture.slot_of(onReserved) != INVALID_SLOT);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE(
      "regression - code sweep F069: a deferred AddScript on an entity destroyed in the same scope leaks no set"
    ) {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const conjure_native_api &api = fixture.runtime.native_api();
        const ecs::entity holder = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(holder));
        const ecs::entity addedFirst = fixture.create_entity();
        const ecs::entity destroyedFirst = fixture.create_entity();
        const std::array<u32, 1> scoped = {fixture.registry.id_of<test_position>().value};
        const auto count_sets = [&fixture]() {
            u32 count = 0;
            fixture.runtime.store().for_each_set([&count](u32, script_set &) {
                ++count;
            });
            return count;
        };
        const u32 setsBefore = count_sets();
        bool added = false;
        fixture.null_host().set_phase_hook([&](script_phase phase, f32) {
            if (phase != script_phase::UPDATE) {
                return;
            }
            conjure_query_scope scope = {};
            static_cast<void>(api.query_begin(scoped.data(), 1, nullptr, 0, &scope));
            // Either order: the destroy wins over the recorded component, whose destruct frees the set.
            added = fixture.runtime.add_script(addedFirst, hash_of(PLAYER), {}).is_valid();
            CHECK(api.entity_destroy(addedFirst.to_u64()) == 1);
            CHECK(api.entity_destroy(destroyedFirst.to_u64()) == 1);
            added = fixture.runtime.add_script(destroyedFirst, hash_of(PLAYER), {}).is_valid() && added;
            CHECK(count_sets() == setsBefore + 2);
            api.query_end(scope.scope_id);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});

        CHECK(added);
        CHECK_FALSE(fixture.world.is_alive(addedFirst));
        CHECK_FALSE(fixture.world.is_alive(destroyedFirst));
        CHECK(count_sets() == setsBefore);
        CHECK(fixture.runtime.stats().pendingCreates == 0);
        CHECK(fixture.runtime.stats().liveInstances == 0);
    }

    TEST_CASE("script_runtime - OnCreate happens before the first phase and the start flag follows the phases") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        fixture.null_host().reset_recorder();
        fixture.runtime.run_phase(script_phase::LATE_UPDATE, 0.1f);
        // The pending create was flushed when the phase ended, after the managed phase call.
        const std::vector<std::string> &calls = fixture.null_host().recorder().calls();
        REQUIRE(calls.size() == 2);
        CHECK(calls[0] == "run_phase");
        CHECK(calls[1] == "create_instances");
        CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));

        fixture.runtime.run_phase(script_phase::LATE_UPDATE, 0.1f);
        CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));
        CHECK(fixture.null_host().slot_phase_count(fixture.slot_of(id), script_phase::UPDATE) == 1);
        CHECK(fixture.runtime.frame_block().current_phase == static_cast<uint8_t>(script_phase::COUNT));
        CHECK(fixture.runtime.current_phase() == script_phase::COUNT);
    }

    TEST_CASE("script_runtime - a fixed update also starts entries and run_phase ignores COUNT") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::COUNT, 0.1f);
        CHECK(fixture.null_host().recorder().count("run_phase") == 0);
        fixture.runtime.run_phase(script_phase::FIXED_UPDATE, 0.1f);
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));
        CHECK(fixture.null_host().recorder().phases().back().deltaTime == 0.1f);
    }

    TEST_CASE("script_runtime - startup evidence survives a destroy in the first eligible dispatch") {
        loaded_fixture fixture = {};
        auto &runtime = fixture.runtime;
        runtime.set_mode(script_mode::PLAY);
        const auto entity = fixture.create_entity();
        REQUIRE(runtime.add_script(entity, hash_of(PLAYER), {}).is_valid());
        CONJURE_REQUIRE_OK(runtime.set_entry_enabled(entity, 0, false));
        runtime.flush_pending();
        runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK_FALSE(runtime.stats().dispatchedStart);
        CONJURE_REQUIRE_OK(runtime.set_entry_enabled(entity, 0, true));
        runtime.run_phase(script_phase::LATE_UPDATE, 0.1f);
        CHECK_FALSE(runtime.stats().dispatchedStart);
        runtime.request_entity_destroy(entity);
        runtime.run_phase(script_phase::FIXED_UPDATE, 0.1f);
        CHECK_FALSE(fixture.world.is_alive(entity));
        CHECK(runtime.stats().liveInstances == 0);
        CHECK(runtime.stats().dispatchedStart);
        runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(runtime.stats().dispatchedStart);
        runtime.shutdown();
        CHECK_FALSE(runtime.stats().dispatchedStart);
    }

    TEST_CASE("script_runtime - Entity.Destroy from a script runs OnDestroy while the entity is alive") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        const i32 slot = fixture.slot_of(id);
        REQUIRE(slot >= 0);

        fixture.runtime.request_entity_destroy(entity);
        CHECK(fixture.world.is_alive(entity));            // deferred to the flush
        CHECK(fixture.runtime.stats().pendingEntityDestroys == 1);
        fixture.null_host().reset_recorder();
        fixture.runtime.flush_pending();
        CHECK_FALSE(fixture.world.is_alive(entity));
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK(fixture.null_host().recorder().destroys()[0].slot == slot);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        CHECK(fixture.null_host().live_slot_count() == 0);
        CHECK(fixture.runtime.store().size() == 0);
        CHECK(fixture.runtime.stats().liveInstances == 0);

        // An entity without live scripts goes at once; a dead one is ignored.
        const ecs::entity plain = fixture.create_entity();
        fixture.runtime.request_entity_destroy(plain);
        CHECK_FALSE(fixture.world.is_alive(plain));
        fixture.runtime.request_entity_destroy(plain);
        CHECK(fixture.runtime.stats().pendingEntityDestroys == 0);
    }

    TEST_CASE("script_runtime - a native remove defers OnDestroy to the next flush") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        const i32 slot = fixture.slot_of(id);
        fixture.null_host().reset_recorder();

        SUBCASE("component removed") {
            CONJURE_REQUIRE_OK(fixture.world.remove<script_component>(entity));
            CHECK(fixture.world.is_alive(entity));
        }
        SUBCASE("entity destroyed natively") {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(entity));
        }
        CHECK(fixture.null_host().recorder().destroys().empty());
        CHECK(fixture.runtime.stats().pendingDestroys == 1);
        CHECK(fixture.runtime.store().size() == 0);       // the set went with the component
        fixture.runtime.flush_pending();
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK(fixture.null_host().recorder().destroys()[0].slot == slot);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        CHECK(fixture.null_host().live_slot_count() == 0);
    }

    TEST_CASE("script_runtime - leaving play calls OnDestroy exactly once per instance") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id player = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        const script_entry_id enemy = fixture.runtime.add_script(entity, hash_of(ENEMY), {});
        fixture.runtime.flush_pending();
        fixture.null_host().reset_recorder();
        fixture.runtime.set_mode(script_mode::EDIT);
        CHECK(fixture.null_host().recorder().count("destroy_instances") == 1);
        CHECK(fixture.null_host().recorder().destroys().size() == 2);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        CHECK(fixture.null_host().live_slot_count() == 0);
        CHECK(fixture.slot_of(player) == INVALID_SLOT);
        CHECK(fixture.slot_of(enemy) == INVALID_SLOT);
        CHECK(fixture.world.is_alive(entity));
        CHECK(fixture.runtime.scripts_of(entity).size() == 2);
        fixture.runtime.set_mode(script_mode::EDIT);
        CHECK(fixture.null_host().recorder().count("destroy_instances") == 1);
        fixture.runtime.destroy_all(true);
        CHECK(fixture.null_host().recorder().count("destroy_instances") == 1);
    }

    TEST_CASE("script_runtime - collision records resolve both sides with flipped normals") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity a = fixture.create_entity();
        const ecs::entity b = fixture.create_entity();
        const script_entry_id playerA = fixture.runtime.add_script(a, hash_of(PLAYER), {});
        const script_entry_id playerB = fixture.runtime.add_script(b, hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        fixture.null_host().reset_recorder();

        collision_event event = {};
        event.a = a;
        event.b = b;
        event.normal = math::vec3(1.0f, 0.0f, 0.0f);
        event.impulse = 4.0f;
        event.kind = collision_kind::COLLISION_ENTER;
        const std::array<collision_event, 1> events = {event};
        fixture.runtime.dispatch_collision_events(events);

        CHECK(fixture.null_host().recorder().count("dispatch_collisions") == 1);
        const auto &records = fixture.null_host().recorder().collisions();
        REQUIRE(records.size() == 2);
        CHECK(records[0].slot == fixture.slot_of(playerA));
        CHECK(records[0].other == b.to_u64());
        CHECK(records[0].kind == collision_kind::COLLISION_ENTER);
        CHECK(records[0].impulse == 4.0f);
        CHECK(records[1].slot == fixture.slot_of(playerB));
        CHECK(records[1].other == a.to_u64());

        // An empty span and a world without scripted participants send nothing.
        fixture.runtime.dispatch_collision_events({});
        collision_event unrelated = {};
        unrelated.a = fixture.create_entity();
        unrelated.b = fixture.create_entity();
        const std::array<collision_event, 1> unrelatedEvents = {unrelated};
        fixture.runtime.dispatch_collision_events(unrelatedEvents);
        CHECK(fixture.null_host().recorder().count("dispatch_collisions") == 1);
    }

    TEST_CASE("script_runtime - collision dispatch skips classes without the callback") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity a = fixture.create_entity();
        const ecs::entity b = fixture.create_entity();
        const script_entry_id enemyA = fixture.runtime.add_script(a, hash_of(ENEMY), {});   // TRIGGER_ENTER only
        static_cast<void>(fixture.runtime.add_script(b, hash_of(PLAYER), {}));    // COLLISION_ENTER only
        fixture.runtime.flush_pending();
        fixture.null_host().reset_recorder();

        collision_event event = {};
        event.a = a;
        event.b = b;
        event.kind = collision_kind::TRIGGER_ENTER;
        const std::array<collision_event, 1> events = {event};
        fixture.runtime.dispatch_collision_events(events);
        const auto &records = fixture.null_host().recorder().collisions();
        REQUIRE(records.size() == 1);
        CHECK(records[0].slot == fixture.slot_of(enemyA));
        CHECK(records[0].kind == collision_kind::TRIGGER_ENTER);

        event.kind = collision_kind::COLLISION_EXIT;
        const std::array<collision_event, 1> exits = {event};
        fixture.runtime.dispatch_collision_events(exits);
        CHECK(records.size() == 1);
    }

    TEST_CASE("script_runtime - reload preserves serialised fields and recreates instances") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(
          entity,
          hash_of(PLAYER),
          json(R"({"speed": 7.5})").root()
        );
        fixture.runtime.flush_pending();
        const i32 oldSlot = fixture.slot_of(id);

        // The live instance changed its speed: the null host echoes the blob the test overrides.
        const core::json::document liveFields = json(R"({"speed": 11.0, "name": "live"})");
        const core::result<usize> needed = json_to_blob(player_class(), liveFields.root(), {});
        CONJURE_REQUIRE_OK(needed);
        std::vector<u8> changed(needed.value());
        const core::result<usize> written = json_to_blob(player_class(), liveFields.root(), changed);
        CONJURE_REQUIRE_OK(written);
        REQUIRE(written.value() == changed.size());
        fixture.null_host().set_collect_override(oldSlot, changed);
        fixture.null_host().reset_recorder();

        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        const std::vector<std::string> &calls = fixture.null_host().recorder().calls();
        const std::vector<std::string> expected = {
          "load_game_assembly", "collect_fields", "destroy_instances", "unload_game_assembly", "create_instances"
        };
        CHECK(calls == expected);
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK_FALSE(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        const script_entry *entryValue = fixture.runtime.entry(id);
        REQUIRE(entryValue != nullptr);
        CHECK(entryValue->is_live());
        CHECK(entryValue->fields.root()["speed"].as_f64() == doctest::Approx(11.0));
        CHECK(entryValue->fields.root()["name"].as_string() == "live");
        CHECK(fixture.runtime.stats().reloadCount == 1);
        CHECK(fixture.runtime.stats().liveInstances == 1);
        const core::result<core::json::document> recreated = blob_to_json(
          player_class(),
          fixture.null_host().recorder().creates()[0].fields
        );
        CONJURE_REQUIRE_OK(recreated);
        CHECK(recreated.value().root()["speed"].as_f64() == doctest::Approx(11.0));
    }

    TEST_CASE("script_runtime - reload keeps the started flag so OnStart does not run again") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id started = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        const script_entry_id fresh = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        REQUIRE(fixture.runtime.entry(started)->has_flag(script_entry_flags::STARTED));
        REQUIRE_FALSE(fixture.runtime.entry(fresh)->has_flag(script_entry_flags::STARTED));

        fixture.null_host().reset_recorder();
        bool reloadedFired = false;
        fixture.runtime.on_reloaded = core::delegate<void()>::bind([&reloadedFired]() {
            reloadedFired = true;
        });
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        CHECK(reloadedFired);
        const auto &creates = fixture.null_host().recorder().creates();
        REQUIRE(creates.size() == 2);
        u32 alreadyStarted = 0;
        for (const auto &create : creates) {
            if ((create.flags & CREATE_FLAG_ALREADY_STARTED) != 0) {
                ++alreadyStarted;
            }
        }
        CHECK(alreadyStarted == 1);
        CHECK(fixture.runtime.entry(started)->has_flag(script_entry_flags::STARTED));
        CHECK_FALSE(fixture.runtime.entry(fresh)->has_flag(script_entry_flags::STARTED));
    }

    TEST_CASE("script_runtime - reload does not run OnCreate again") {
        lifecycle_tally tally = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id created = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        tally.install(fixture.null_host());
        fixture.runtime.flush_pending();
        REQUIRE(tally.created_count(entity) == 1);
        REQUIRE(fixture.runtime.entry(created)->has_flag(script_entry_flags::CREATED));
        REQUIRE(create_of(fixture.null_host(), entity) != nullptr);
        REQUIRE((create_of(fixture.null_host(), entity)->flags & CREATE_FLAG_ALREADY_CREATED) == 0);

        SUBCASE("a created entry is recreated with ALREADY_CREATED and a queued one still runs OnCreate") {
            const ecs::entity queuedEntity = fixture.create_entity();
            const script_entry_id queued = fixture.runtime.add_script(queuedEntity, hash_of(PLAYER), {});
            REQUIRE_FALSE(fixture.runtime.entry(queued)->has_flag(script_entry_flags::CREATED));
            fixture.null_host().reset_recorder();

            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            const null_host_recorder::create_record *recreated = create_of(fixture.null_host(), entity);
            const null_host_recorder::create_record *firstCreate = create_of(fixture.null_host(), queuedEntity);
            REQUIRE(recreated != nullptr);
            REQUIRE(firstCreate != nullptr);
            CHECK((recreated->flags & CREATE_FLAG_ALREADY_CREATED) != 0);
            CHECK((firstCreate->flags & CREATE_FLAG_ALREADY_CREATED) == 0);
            CHECK(tally.created_count(entity) == 1);
            CHECK(tally.reloaded_count(entity) == 1);
            CHECK(tally.created_count(queuedEntity) == 1);
            CHECK(tally.reloaded_count(queuedEntity) == 0);
            CHECK(fixture.runtime.entry(created)->has_flag(script_entry_flags::CREATED));
            CHECK(fixture.runtime.entry(queued)->has_flag(script_entry_flags::CREATED));
        }
        SUBCASE("an entry whose class went missing keeps CREATED and returns with OnReload") {
            log_capture logs = {};
            REQUIRE(fixture.null_host().remove_fake_class(hash_of(PLAYER)));
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK_FALSE(fixture.runtime.entry(created)->is_live());
            CHECK(fixture.runtime.entry(created)->has_flag(script_entry_flags::CREATED));
            CHECK(logs.contains(core::log_level::WARN, "script class 'Game.Player' is not in the loaded assembly"));

            fixture.null_host().add_fake_class(player_class());
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(fixture.runtime.entry(created)->is_live());
            CHECK(tally.created_count(entity) == 1);
            CHECK(tally.reloaded_count(entity) == 1);
        }
        SUBCASE("an OnCreate that threw did not complete: the reload runs OnCreate once more, then OnStart") {
            // Owner ruling 2026-11-24 (code sweep OWN-RELOAD): only an OnCreate that returned counts as run.
            log_capture logs = {};
            const ecs::entity faulting = fixture.create_entity();
            const script_entry_id faulted = fixture.runtime.add_script(faulting, hash_of(PLAYER), {});
            conjure_native_api &api = fixture.runtime.native_api();
            fixture.null_host().set_create_hook([&tally, &api](const conjure_create_request &request, i32 slot) {
                tally.created.push_back(ecs::entity::from_u64(request.entity));
                // What the managed guard does when OnCreate throws; the slot is not mapped yet.
                api.script_mark_faulted(slot, static_cast<uint8_t>(script_callback::CREATE));
            });
            fixture.runtime.flush_pending();
            REQUIRE(fixture.runtime.entry(faulted) != nullptr);
            CHECK(fixture.runtime.entry(faulted)->has_flag(script_entry_flags::FAULTED));
            CHECK_FALSE(fixture.runtime.entry(faulted)->has_flag(script_entry_flags::CREATED));
            CHECK(logs.contains(core::log_level::WARN, "OnCreate of"));
            // The guard disabled OnStart with every other callback: it is never attempted, so not marked.
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK_FALSE(fixture.runtime.entry(faulted)->has_flag(script_entry_flags::STARTED));
            CHECK(fixture.runtime.entry(created)->has_flag(script_entry_flags::STARTED));
            tally.install(fixture.null_host());
            fixture.null_host().reset_recorder();

            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            const null_host_recorder::create_record *again = create_of(fixture.null_host(), faulting);
            REQUIRE(again != nullptr);
            CHECK(again->flags == 0);                      // neither ALREADY_CREATED nor ALREADY_STARTED
            CHECK(tally.created_count(faulting) == 2);
            CHECK(tally.reloaded_count(faulting) == 0);
            CHECK(tally.reloaded_count(entity) == 1);
            CHECK(fixture.runtime.entry(faulted)->is_live());
            CHECK_FALSE(fixture.runtime.entry(faulted)->has_flag(script_entry_flags::FAULTED));
            CHECK(fixture.runtime.entry(faulted)->has_flag(script_entry_flags::CREATED));

            // That OnCreate returned: the next reload runs OnReload.
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(tally.created_count(faulting) == 2);
            CHECK(tally.reloaded_count(faulting) == 1);
        }
        SUBCASE("an OnReload that threw keeps CREATED: the next reload runs OnReload again") {
            log_capture logs = {};
            conjure_native_api &api = fixture.runtime.native_api();
            fixture.null_host().set_reload_hook([&tally, &api](const conjure_create_request &request, i32 slot) {
                tally.reloaded.push_back(ecs::entity::from_u64(request.entity));
                api.script_mark_faulted(slot, static_cast<uint8_t>(script_callback::RELOAD));
            });
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(fixture.runtime.entry(created)->has_flag(script_entry_flags::FAULTED));
            CHECK(fixture.runtime.entry(created)->has_flag(script_entry_flags::CREATED));
            CHECK(logs.contains(core::log_level::WARN, "OnReload of"));
            tally.install(fixture.null_host());
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(tally.created_count(entity) == 1);
            CHECK(tally.reloaded_count(entity) == 2);
        }
        SUBCASE("leaving play ends the lifetime: the next PLAY runs OnCreate") {
            fixture.runtime.set_mode(script_mode::EDIT);
            CHECK_FALSE(fixture.runtime.entry(created)->has_flag(script_entry_flags::CREATED));
            fixture.null_host().reset_recorder();
            fixture.runtime.set_mode(script_mode::PLAY);
            REQUIRE(create_of(fixture.null_host(), entity) != nullptr);
            CHECK((create_of(fixture.null_host(), entity)->flags & CREATE_FLAG_ALREADY_CREATED) == 0);
            CHECK(tally.created_count(entity) == 2);
            CHECK(tally.reloaded_count(entity) == 0);
            CHECK(fixture.runtime.entry(created)->has_flag(script_entry_flags::CREATED));
        }
        SUBCASE("a copy of the entity is a new entity and runs OnCreate") {
            const std::array<ecs::entity, 1> captured = {entity};
            core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(fixture.world, captured);
            CONJURE_REQUIRE_OK(archive);
            const std::shared_ptr<const ecs::entity_archive> shared =
              std::make_shared<const ecs::entity_archive>(std::move(archive).value());
            const core::result<ecs::entity> copy = fixture.world.instantiate(shared);
            CONJURE_REQUIRE_OK(copy);
            fixture.null_host().reset_recorder();
            fixture.runtime.flush_pending();
            REQUIRE(create_of(fixture.null_host(), copy.value()) != nullptr);
            CHECK((create_of(fixture.null_host(), copy.value())->flags & CREATE_FLAG_ALREADY_CREATED) == 0);
            CHECK(tally.created_count(copy.value()) == 1);

            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(tally.created_count(entity) == 1);
            CHECK(tally.created_count(copy.value()) == 1);
            CHECK(tally.reloaded_count(entity) == 1);
            CHECK(tally.reloaded_count(copy.value()) == 1);
        }
    }

    TEST_CASE("script_runtime - reload runs OnReload once per instance") {
        lifecycle_tally tally = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const core::json::document fields = json(R"({"speed": 4.0})");
        std::vector<ecs::entity> entities = {};
        std::vector<script_entry_id> ids = {};
        for (int index = 0; index < 3; ++index) {
            entities.push_back(fixture.create_entity());
            ids.push_back(fixture.runtime.add_script(entities.back(), hash_of(PLAYER), fields.root()));
        }
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        tally.install(fixture.null_host());

        SUBCASE("every instance runs it once per reload, after its fields and before any phase") {
            std::vector<f64> speedAtReload = {};
            std::vector<uint8_t> flagsAtReload = {};
            null_script_host &host = fixture.null_host();
            host.set_reload_hook([&](const conjure_create_request &request, i32 slot) {
                tally.reloaded.push_back(ecs::entity::from_u64(request.entity));
                const core::result<core::json::document> decoded = blob_to_json(player_class(), host.slot_fields(slot));
                speedAtReload.push_back(decoded.has_value() ? decoded.value().root()["speed"].as_f64() : -1.0);
                flagsAtReload.push_back(request.flags);
            });
            // No phase runs inside reload_game_assembly: every OnReload has run once it returns.
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            REQUIRE(tally.reloaded.size() == entities.size());
            REQUIRE(speedAtReload.size() == entities.size());
            for (usize index = 0; index < entities.size(); ++index) {
                CAPTURE(index);
                CHECK(tally.reloaded_count(entities[index]) == 1);
                CHECK(speedAtReload[index] == doctest::Approx(4.0));
                CHECK((flagsAtReload[index] & CREATE_FLAG_ALREADY_STARTED) != 0);
            }

            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            for (usize index = 0; index < entities.size(); ++index) {
                CAPTURE(index);
                CHECK(tally.reloaded_count(entities[index]) == 2);
                CHECK(fixture.runtime.entry(ids[index])->is_live());
            }
            CHECK(tally.created.empty());
            CHECK(fixture.runtime.stats().reloadCount == 2);
        }
        SUBCASE("a failed reload runs no OnReload") {
            fixture.null_host().set_load_result(status_of(scripting_error::ASSEMBLY_LOAD_FAILED));
            CONJURE_CHECK_ERROR(fixture.runtime.reload_game_assembly({}), scripting_error::ASSEMBLY_LOAD_FAILED);
            CHECK(tally.reloaded.empty());
            CHECK(tally.created.empty());
        }
        SUBCASE("an edit-mode reload creates no instance, so none reloads") {
            fixture.runtime.set_mode(script_mode::EDIT);
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(tally.reloaded.empty());
            CHECK(tally.created.empty());
        }
    }

    TEST_CASE("script_runtime - an OnReload fault is flagged and logged with its own message") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        conjure_native_api &api = fixture.runtime.native_api();
        fixture.null_host().set_reload_hook([&api](const conjure_create_request &, i32 slot) {
            // What the managed guard does when OnReload throws; the slot is not mapped yet.
            api.script_mark_faulted(slot, static_cast<uint8_t>(script_callback::RELOAD));
        });
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        fixture.null_host().set_reload_hook({});

        REQUIRE(fixture.runtime.entry(id) != nullptr);
        CHECK(fixture.runtime.entry(id)->is_live());
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::CREATED));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "OnReload of"));
        CHECK(logs.contains(core::log_level::WARN, PLAYER));
        CHECK(logs.contains(core::log_level::WARN, "every callback of the instance is disabled"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "OnCreate"));

        // The next reload recreates the instance clean; its OnReload succeeds this time.
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        CHECK(fixture.runtime.entry(id)->is_live());
        CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - code sweep OWN-RELOAD a component OnCreate added and the script removed stays removed") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity coin = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(coin, hash_of(PLAYER), {}));
        // The blue coin: OnCreate adds a one-shot sound (test_velocity here) without a guard, as a script would.
        fixture.null_host().set_create_hook([&fixture](const conjure_create_request &request, i32) {
            CONJURE_CHECK_OK(fixture.world.add<test_velocity>(ecs::entity::from_u64(request.entity)));
        });
        fixture.runtime.flush_pending();
        REQUIRE(fixture.world.has<test_velocity>(coin));

        // The sound played and removed itself; then the game assembly is rebuilt and reloaded.
        CONJURE_REQUIRE_OK(fixture.world.remove<test_velocity>(coin));
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        fixture.null_host().set_create_hook({});
        CHECK_FALSE(fixture.world.has<test_velocity>(coin));
        CHECK(fixture.runtime.stats().liveInstances == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("script_runtime - a failed reload keeps the old assembly running") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        const i32 slot = fixture.slot_of(id);
        fixture.null_host().set_load_result(status_of(scripting_error::ASSEMBLY_LOAD_FAILED));
        fixture.null_host().reset_recorder();
        CONJURE_CHECK_ERROR(fixture.runtime.reload_game_assembly({}), scripting_error::ASSEMBLY_LOAD_FAILED);
        CHECK(fixture.null_host().recorder().calls() == std::vector<std::string>{"load_game_assembly"});
        CHECK(fixture.slot_of(id) == slot);
        CHECK(fixture.null_host().is_slot_live(slot));
        CHECK(fixture.runtime.classes().find(PLAYER) != nullptr);
        CHECK_FALSE(fixture.runtime.classes().is_staging_open());
        CHECK(fixture.runtime.stats().reloadCount == 0);
    }

    TEST_CASE("script_runtime - a load check refuses an assembly before anything changes") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        const i32 slot = fixture.slot_of(id);
        fixture.null_host().reset_recorder();
        std::vector<std::filesystem::path> asked = {};
        fixture.runtime.set_load_check([&asked](const std::filesystem::path &assembly) -> core::result<void> {
            asked.push_back(assembly);
            return core::make_error(core::error_code::INVALID_STATE, "not this one");
        });
        CONJURE_CHECK_ERROR(fixture.runtime.reload_game_assembly({}), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(fixture.runtime.load_game_assembly("Other.dll"), core::error_code::INVALID_STATE);
        REQUIRE(asked.size() == 2);
        CHECK(asked[0].empty());
        CHECK(asked[1] == std::filesystem::path("Other.dll"));
        CHECK(fixture.null_host().recorder().calls().empty());
        CHECK(fixture.slot_of(id) == slot);
        CHECK(fixture.runtime.stats().reloadCount == 0);
        fixture.runtime.set_load_check({});
        CONJURE_CHECK_OK(fixture.runtime.reload_game_assembly({}));
    }

    TEST_CASE("script_runtime - without its assembly a script keeps its fields and comes back with the next one") {
        loaded_fixture fixture = {};
        const script_entry_id id = fixture.runtime.add_script(
          fixture.create_entity(),
          hash_of(PLAYER),
          json(R"({"speed": 7.5})").root()
        );
        int reloads = 0;
        fixture.runtime.on_reloaded = core::delegate<void()>::bind([&reloads]() { ++reloads; });
        fixture.runtime.unload_game_assembly();
        CHECK(reloads == 1);
        CHECK_FALSE(fixture.runtime.is_assembly_loaded());
        CHECK(fixture.runtime.assembly_path().empty());
        CHECK(fixture.runtime.classes().size() == 0);
        // Nothing left to take away.
        fixture.runtime.unload_game_assembly();
        CHECK(reloads == 1);

        // The next Play runs nothing of it.
        fixture.runtime.set_mode(script_mode::PLAY);
        fixture.runtime.flush_pending();
        CHECK(fixture.null_host().recorder().creates().empty());
        const script_entry &kept = CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(id));
        CHECK(kept.has_flag(script_entry_flags::CLASS_MISSING));
        CHECK(kept.fields.root()["speed"].as_f64() == doctest::Approx(7.5));

        CONJURE_REQUIRE_OK(fixture.runtime.load_game_assembly({}));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(id)).is_live());
    }

    TEST_CASE("regression - #222 a gated run reloads no managed code once its startup has ended") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        const i32 slot = fixture.slot_of(id);
        fixture.null_host().reset_recorder();
        {
            const closed_loading_gate gate = {};
            CONJURE_CHECK_ERROR(fixture.runtime.reload_game_assembly({}), scripting_error::NOT_SUPPORTED);
            CONJURE_CHECK_ERROR(fixture.runtime.load_game_assembly({}), scripting_error::NOT_SUPPORTED);
            // The managed side was never asked, and the running game is untouched.
            CHECK(fixture.null_host().recorder().calls().empty());
            CHECK(fixture.slot_of(id) == slot);
            CHECK(fixture.null_host().is_slot_live(slot));
            CHECK(fixture.runtime.stats().reloadCount == 0);

            // During startup the same gate admits the load.
            core::runtime_loading::open_startup_window();
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(fixture.runtime.stats().reloadCount == 1);
        }
        // With the process defaults back (the build's enforcement, the window open as the tests keep it), it reloads
        // as before.
        CHECK(core::runtime_loading::is_startup_window_open());
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        CHECK(fixture.runtime.stats().reloadCount == 2);
    }

    TEST_CASE("script_runtime - a class missing after reload keeps its JSON and returns later") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(
          fixture.create_entity(),
          hash_of(ENEMY),
          json(R"({"hp": 3})").root()
        );
        fixture.runtime.flush_pending();

        REQUIRE(fixture.null_host().remove_fake_class(hash_of(ENEMY)));
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        const script_entry *entryValue = fixture.runtime.entry(id);
        REQUIRE(entryValue != nullptr);
        CHECK_FALSE(entryValue->is_live());
        CHECK(entryValue->has_flag(script_entry_flags::CLASS_MISSING));
        CHECK(entryValue->fields.root()["hp"].as_i64() == 3);
        CHECK(logs.count(core::log_level::WARN) == 1);
        // A second flush does not warn again for the same class.
        static_cast<void>(fixture.runtime.add_script(fixture.create_entity(), hash_of(ENEMY), {}));
        fixture.runtime.flush_pending();
        CHECK(logs.count(core::log_level::WARN) == 1);

        fixture.null_host().add_fake_class(enemy_class());
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        CHECK(fixture.runtime.entry(id)->is_live());
        CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::CLASS_MISSING));
        CHECK(fixture.runtime.entry(id)->fields.root()["hp"].as_i64() == 3);
    }

    TEST_CASE("script_runtime - a disabled runtime keeps entries with an invalid slot") {
        log_capture logs = {};
        ecs::component_registry registry = {};
        register_test_components(registry);
        ecs::world world(registry);
        {
            script_runtime runtime(create_script_host(script_backend::DOTNET));
            runtime.attach_world(&world);
            script_runtime_config config = {};
            config.host.backend = script_backend::DOTNET;
            config.host.managedDirectory = "definitely/not/a/managed/directory";
            config.initialMode = script_mode::PLAY;
            CONJURE_CHECK_ERROR(runtime.initialise(config), scripting_error::MANAGED_SDK_MISSING);
            CHECK(runtime.status() == script_host_status::DISABLED);
            CHECK(logs.count(core::log_level::WARN) == 1);

            const core::result<ecs::entity> entity = world.create_entity();
            CONJURE_REQUIRE_OK(entity);
            const script_entry_id id = runtime.add_script(entity.value(), 123, json(R"({"x": 1})").root());
            REQUIRE(id.is_valid());
            runtime.flush_pending();
            runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK(runtime.entry(id)->managedSlot == INVALID_SLOT);
            CHECK(runtime.entry(id)->fields.root()["x"].as_i64() == 1);
            CHECK(runtime.stats().liveInstances == 0);
            CONJURE_CHECK_ERROR(runtime.load_game_assembly("Game.dll"), scripting_error::NOT_INITIALISED);
            conjure_query_scope scope = {};
            const std::array<u32, 1> ids = {1};
            CONJURE_CHECK_ERROR(runtime.begin_query_scope(ids, scope), scripting_error::NOT_INITIALISED);
            runtime.shutdown();
            runtime.attach_world(nullptr);
        }
        CHECK(script_runtime::active() == nullptr);
    }

    TEST_CASE("script_runtime - serialize and deserialize an entity's scripts round trip") {
        loaded_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        const ecs::entity other = fixture.create_entity();
        core::json::document fields = core::json::document::object();
        fields.set("speed", 3.5f);
        fields.set("target", other.to_u64());
        fields.set("custom", "kept");
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), fields.root()));
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(ENEMY), json(R"({"hp": 2})").root()));

        core::result<core::json::document> serialized = fixture.runtime.serialize_entity_scripts(entity);
        CONJURE_REQUIRE_OK(serialized);
        const core::json::value scripts = serialized.value().root()["scripts"];
        REQUIRE(scripts.size() == 2);
        CHECK(scripts[0]["class"].as_string() == PLAYER);
        CHECK(scripts[0]["hash"].as_u64() == hash_of(PLAYER));
        CHECK(scripts[0]["fields"]["speed"].as_f64() == doctest::Approx(3.5));
        CHECK(scripts[0]["fields"]["custom"].as_string() == "kept");
        CHECK_FALSE(scripts[0].contains("started"));
        CHECK(scripts[1]["fields"]["hp"].as_i64() == 2);

        const ecs::entity restored = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(restored, serialized.value().root()));
        const std::vector<script_entry_id> ids = fixture.runtime.scripts_of(restored);
        REQUIRE(ids.size() == 2);
        CHECK(fixture.runtime.entry(ids[0])->classHash == hash_of(PLAYER));
        CHECK(fixture.runtime.entry(ids[0])->fields.root()["custom"].as_string() == "kept");
        CHECK(fixture.runtime.entry(ids[1])->fields.root()["hp"].as_i64() == 2);
        core::result<core::json::document> again = fixture.runtime.serialize_entity_scripts(restored);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == serialized.value());

        // Deserialising replaces, and an entity without scripts serialises to an empty list.
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(restored, json(R"({"scripts":[]})").root()));
        CHECK(fixture.runtime.scripts_of(restored).empty());
        const ecs::entity plain = fixture.create_entity();
        core::result<core::json::document> none = fixture.runtime.serialize_entity_scripts(plain);
        CONJURE_REQUIRE_OK(none);
        CHECK(none.value().root()["scripts"].size() == 0);
        CONJURE_CHECK_ERROR(
          fixture.runtime.deserialize_entity_scripts(plain, json(R"({"scripts": 5})").root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          fixture.runtime.deserialize_entity_scripts(plain, json(R"([1])").root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(plain));
        CONJURE_CHECK_ERROR(fixture.runtime.serialize_entity_scripts(plain), ecs::ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(
          fixture.runtime.deserialize_entity_scripts(plain, serialized.value().root()),
          ecs::ecs_error::ENTITY_NOT_ALIVE
        );
    }

    TEST_CASE("script_runtime - deserialising in play mode destroys the old instances and creates the new ones") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        fixture.null_host().reset_recorder();
        const core::json::document replacement = json(
          R"({"scripts":[{"class":"Game.Enemy","fields":{"hp":1},"started":true}]})"
        );
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(entity, replacement.root()));
        CHECK(fixture.null_host().recorder().destroys().size() == 1);
        fixture.runtime.flush_pending();
        REQUIRE(fixture.null_host().recorder().creates().size() == 1);
        CHECK(fixture.null_host().recorder().creates()[0].classHash == hash_of(ENEMY));
        CHECK((fixture.null_host().recorder().creates()[0].flags & CREATE_FLAG_ALREADY_STARTED) != 0);
        CHECK(fixture.runtime.stats().liveInstances == 1);
    }

    TEST_CASE("regression - code sweep OWN-RELOAD a snapshot restore or replace of a created set skips OnCreate") {
        // The set JSON records "created" next to "started": OnCreate ran once already. A replace from the same JSON
        // keeps the running instance (#473); a set made anew from it gets an instance with OnReload.
        lifecycle_tally tally = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        tally.install(fixture.null_host());
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        REQUIRE(tally.created_count(entity) == 1);
        core::result<core::json::document> snapshot = fixture.runtime.serialize_entity_scripts(entity);
        CONJURE_REQUIRE_OK(snapshot);
        REQUIRE(snapshot.value().root()["scripts"].size() == 1);
        CHECK(snapshot.value().root()["scripts"][0]["created"].as_bool(false));
        CHECK(snapshot.value().root()["scripts"][0]["started"].as_bool(false));
        fixture.null_host().reset_recorder();

        SUBCASE("replace") {
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(entity, snapshot.value().root()));
        }
        SUBCASE("snapshot restore through the serializer hook") {
            const script_component *component = std::as_const(fixture.world).get<script_component>(entity);
            REQUIRE(component != nullptr);
            const core::result<u32> restored =
              fixture.runtime.read_set_json(component->setHandle, snapshot.value().root());
            CONJURE_REQUIRE_OK(restored);
            CHECK(restored.value() == component->setHandle);
        }
        fixture.runtime.flush_pending();
        CHECK(fixture.null_host().recorder().destroys().empty());
        CHECK(fixture.null_host().recorder().creates().empty());
        CHECK(tally.created_count(entity) == 1);
        CHECK(tally.reloaded_count(entity) == 0);

        const ecs::entity restoredEntity = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(restoredEntity, snapshot.value().root()));
        fixture.runtime.flush_pending();
        const null_host_recorder::create_record *recreated = create_of(fixture.null_host(), restoredEntity);
        REQUIRE(recreated != nullptr);
        CHECK((recreated->flags & CREATE_FLAG_ALREADY_CREATED) != 0);
        CHECK((recreated->flags & CREATE_FLAG_ALREADY_STARTED) != 0);
        CHECK(tally.created_count(restoredEntity) == 0);
        CHECK(tally.reloaded_count(restoredEntity) == 1);
        const std::vector<script_entry_id> ids = fixture.runtime.scripts_of(entity);
        REQUIRE(ids.size() == 1);
        CHECK(fixture.runtime.entry(ids[0])->has_flag(script_entry_flags::CREATED));
    }

    TEST_CASE("regression - #473 a changed value reaches the running script and starts nothing again") {
        lifecycle_tally tally = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        tally.install(fixture.null_host());
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id player = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        const script_entry_id enemy = fixture.runtime.add_script(entity, hash_of(ENEMY), {});
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        const i32 playerSlot = fixture.slot_of(player);
        const i32 enemySlot = fixture.slot_of(enemy);
        const script_entry_flags flags = fixture.runtime.entry(player)->flags;
        core::result<core::json::document> saved = fixture.runtime.serialize_entity_scripts(entity);
        CONJURE_REQUIRE_OK(saved);
        fixture.null_host().reset_recorder();

        // Every step of a drag in the Inspector writes the whole component with one changed value.
        const std::string text = saved.value().to_string();
        const auto with_player_fields = [&](std::string_view fields) {
            core::json::document edited = core::json::document::object();
            core::json::document first = core::json::document::from_value(saved.value().root()["scripts"][0]);
            first.set("fields", json(fields));
            edited.set("scripts", core::json::array({first, saved.value().root()["scripts"][1]}));
            return edited;
        };
        const auto applied = [&](usize index) {
            const auto &record = fixture.null_host().recorder().applies()[index];
            CHECK(record.slot == playerSlot);
            const core::result<core::json::document> fields = blob_to_json(player_class(), record.blob);
            CONJURE_REQUIRE_OK(fields);
            return core::json::document(fields.value());
        };

        SUBCASE("one value: only that field is written") {
            for (const f32 speed : {3.0f, 4.0f, 5.0f}) {
                const core::json::document edited = with_player_fields(
                  std::format(R"({{"speed": {}, "name": "p", "target": 0}})", speed)
                );
                CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(entity, edited.root()));
                fixture.runtime.flush_pending();
            }
            REQUIRE(fixture.null_host().recorder().applies().size() == 3);
            CHECK(applied(2).root().size() == 1);
            CHECK(applied(2).root()["speed"].as_f64() == doctest::Approx(5.0));
            CHECK(fixture.runtime.entry(player)->fields.root()["speed"].as_f64() == doctest::Approx(5.0));
            CHECK(fixture.runtime.entry(player)->fields.root()["name"].as_string() == "p");
        }
        SUBCASE("the same values: nothing is written") {
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(entity, json(text).root()));
            CHECK(fixture.null_host().recorder().applies().empty());
        }
        SUBCASE("a value the JSON leaves out becomes the class default") {
            CONJURE_REQUIRE_OK(fixture.runtime.set_field(player, hash_of("name"), json("\"mine\"").root()));
            fixture.null_host().reset_recorder();
            CONJURE_REQUIRE_OK(
              fixture.runtime.deserialize_entity_scripts(entity, with_player_fields(R"({"speed": 2.5})").root())
            );
            REQUIRE(fixture.null_host().recorder().applies().size() == 1);
            CHECK(applied(0).root().size() == 1);
            CHECK(applied(0).root()["name"].as_string() == "p");
        }
        SUBCASE("the value the script changed itself is what the edit is compared with") {
            const core::json::document liveFields = json(R"({"speed": 11.0, "name": "live"})");
            std::vector<u8> live(256);
            const core::result<usize> written = json_to_blob(player_class(), liveFields.root(), live);
            CONJURE_REQUIRE_OK(written);
            live.resize(written.value());
            fixture.null_host().set_collect_override(playerSlot, live);
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(
              entity,
              with_player_fields(R"({"speed": 2.5, "name": "live", "target": 0})").root()
            ));
            REQUIRE(fixture.null_host().recorder().applies().size() == 1);
            CHECK(applied(0).root().size() == 1);
            CHECK(applied(0).root()["speed"].as_f64() == doctest::Approx(2.5));
        }
        SUBCASE("a value of a wrong type: the class default, with a warning") {
            log_capture logs = {};
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(
              entity,
              with_player_fields(R"({"speed": "fast", "name": "p", "target": 0})").root()
            ));
            REQUIRE(fixture.null_host().recorder().applies().size() == 1);
            CHECK(applied(0).root().size() == 1);
            CHECK(applied(0).root()["speed"].as_f64() == doctest::Approx(2.5));
            CHECK(logs.contains(core::log_level::WARN, "field 'speed' of 'Game.Player' holds a"));
        }
        fixture.runtime.flush_pending();
        CHECK(fixture.null_host().recorder().destroys().empty());
        CHECK(fixture.null_host().recorder().creates().empty());
        CHECK(tally.created_count(entity) == 2);
        CHECK(tally.reloaded_count(entity) == 0);
        CHECK(fixture.slot_of(player) == playerSlot);
        CHECK(fixture.slot_of(enemy) == enemySlot);
        CHECK(fixture.runtime.entry(player)->flags == flags);
        CHECK(fixture.runtime.stats().liveInstances == 2);
    }

    TEST_CASE("regression - #473 adding, removing or moving a script leaves the others running") {
        lifecycle_tally tally = {};
        loaded_fixture fixture({"Game.Guard", "Game.Archer"});
        fixture.runtime.set_mode(script_mode::PLAY);
        tally.install(fixture.null_host());
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(ENEMY), json(R"({"hp": 1})").root()));
        static_cast<void>(fixture.runtime.add_script(entity, hash_of("Game.Guard"), json(R"({"hp": 2})").root()));
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        const std::vector<script_entry_id> before = fixture.runtime.scripts_of(entity);
        REQUIRE(before.size() == 3);
        const std::array<i32, 3> slots = {
          fixture.slot_of(before[0]), fixture.slot_of(before[1]), fixture.slot_of(before[2])
        };
        core::result<core::json::document> saved = fixture.runtime.serialize_entity_scripts(entity);
        CONJURE_REQUIRE_OK(saved);
        const core::json::value scripts = saved.value().root()["scripts"];
        const auto replace_with = [&](const core::json::document &list) {
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(
              entity,
              core::json::object({{"scripts", list}}).root()
            ));
            fixture.runtime.flush_pending();
        };
        fixture.null_host().reset_recorder();
        const auto &recorder = fixture.null_host().recorder();

        SUBCASE("removing the first script keeps the second") {
            replace_with(core::json::array({scripts[1], scripts[2]}));
            REQUIRE(recorder.destroys().size() == 1);
            CHECK(recorder.destroys()[0].slot == slots[0]);
            CHECK(recorder.destroys()[0].callOnDestroy);
            CHECK(recorder.creates().empty());
            CHECK(recorder.applies().empty());
            const std::vector<script_entry_id> after = fixture.runtime.scripts_of(entity);
            REQUIRE(after.size() == 2);
            CHECK(fixture.slot_of(after[0]) == slots[1]);
            CHECK(fixture.slot_of(after[1]) == slots[2]);
            CHECK(fixture.runtime.store().resolve_slot(slots[1]) == after[0]);
            CHECK(fixture.runtime.store().resolve_slot(slots[2]) == after[1]);
            CHECK_FALSE(fixture.runtime.store().resolve_slot(slots[0]).has_value());
            CHECK(fixture.runtime.stats().liveInstances == 2);
        }
        SUBCASE("moving scripts moves their instances with them") {
            replace_with(core::json::array({scripts[2], scripts[1], scripts[0]}));
            CHECK(recorder.destroys().empty());
            CHECK(recorder.creates().empty());
            CHECK(recorder.applies().empty());
            const std::vector<script_entry_id> after = fixture.runtime.scripts_of(entity);
            REQUIRE(after.size() == 3);
            for (usize index = 0; index < after.size(); ++index) {
                CAPTURE(index);
                CHECK(fixture.slot_of(after[index]) == slots[slots.size() - 1 - index]);
                CHECK(fixture.runtime.store().resolve_slot(slots[slots.size() - 1 - index]) == after[index]);
            }
        }
        SUBCASE("an added script is created and the others stay") {
            const core::json::document added = json(R"({"class":"Game.Archer","fields":{"hp":9}})");
            replace_with(core::json::array({added, scripts[0], scripts[1], scripts[2]}));
            CHECK(recorder.destroys().empty());
            REQUIRE(recorder.creates().size() == 1);
            CHECK((recorder.creates()[0].flags & CREATE_FLAG_ALREADY_CREATED) == 0);
            const std::vector<script_entry_id> after = fixture.runtime.scripts_of(entity);
            REQUIRE(after.size() == 4);
            CHECK(fixture.runtime.entry(after[0])->fields.root()["hp"].as_i64() == 9);
            CHECK(fixture.slot_of(after[1]) == slots[0]);
            CHECK(fixture.slot_of(after[2]) == slots[1]);
            CHECK(fixture.slot_of(after[3]) == slots[2]);
            CHECK(tally.reloaded_count(entity) == 0);
        }
        SUBCASE("OnDestroy of the removed script takes another one along: the JSON brings it back as a new one") {
            bool removed = false;
            fixture.null_host().set_destroy_hook([&](i32 slot) {
                if (slot != slots[0] || removed) {
                    return;
                }
                removed = true;
                const std::vector<script_entry_id> now = fixture.runtime.scripts_of(entity);
                fixture.runtime.remove_script(entity, now[2]);
            });
            replace_with(core::json::array({scripts[1], scripts[2]}));
            fixture.null_host().set_destroy_hook({});
            CHECK(removed);
            const std::vector<script_entry_id> after = fixture.runtime.scripts_of(entity);
            REQUIRE(after.size() == 2);
            CHECK(fixture.slot_of(after[0]) == slots[1]);
            CHECK(fixture.runtime.entry(after[1])->is_live());
            REQUIRE(recorder.creates().size() == 1);
            CHECK(recorder.creates()[0].classHash == hash_of(PLAYER));
            CHECK(fixture.runtime.stats().liveInstances == 2);
        }
    }

    TEST_CASE("regression - #473 OnDestroy that moves its entity's components leaves the neighbour its scripts") {
        // The serializer writes into the component's row. OnDestroy adds a component to its own entity, which moves it
        // to another archetype, and the last entity of the old one takes its row.
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const ecs::entity neighbour = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(ENEMY), {}));
        static_cast<void>(fixture.runtime.add_script(neighbour, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        core::result<core::json::document> saved = fixture.runtime.serialize_entity_scripts(entity);
        CONJURE_REQUIRE_OK(saved);
        const auto handle_of = [&fixture](ecs::entity owner) {
            const script_component *component = std::as_const(fixture.world).get<script_component>(owner);
            REQUIRE(component != nullptr);
            return component->setHandle;
        };
        const u32 entitySet = handle_of(entity);
        const u32 neighbourSet = handle_of(neighbour);

        core::status moved = {};
        fixture.null_host().set_destroy_hook([&](i32) {
            const auto added = fixture.world.add_raw(entity, fixture.registry.id_of<test_position>());
            if (!added.has_value()) {
                moved = added.get_error();
            }
        });
        const core::json::document kept = core::json::object({
          {"scripts", core::json::array({saved.value().root()["scripts"][1]})},
        });
        const ecs::component_id id = fixture.registry.id_of<script_component>();
        void *component = fixture.world.get_raw(entity, id, true);
        REQUIRE(component != nullptr);
        const core::result<void> read = script_component_serializer().readJson(component, kept.root());
        fixture.null_host().set_destroy_hook({});
        CONJURE_REQUIRE_OK(read);
        CONJURE_REQUIRE_OK(moved);
        CHECK(handle_of(entity) == entitySet);
        CHECK(handle_of(neighbour) == neighbourSet);
        CHECK(fixture.runtime.scripts_of(entity).size() == 1);
        CHECK(fixture.runtime.scripts_of(neighbour).size() == 1);
        CHECK(fixture.runtime.stats().liveInstances == 2);
    }

    TEST_CASE("script_runtime - set JSON without \"created\" runs OnCreate, and an edit-mode set writes none") {
        lifecycle_tally tally = {};
        loaded_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        core::result<core::json::document> edited = fixture.runtime.serialize_entity_scripts(entity);
        CONJURE_REQUIRE_OK(edited);
        CHECK_FALSE(edited.value().root()["scripts"][0].contains("created"));

        tally.install(fixture.null_host());
        fixture.runtime.set_mode(script_mode::PLAY);
        REQUIRE(tally.created_count(entity) == 1);
        fixture.null_host().reset_recorder();
        const core::json::document older = json(R"({"scripts":[{"class":"Game.Player","fields":{},"started":true}]})");
        CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(entity, older.root()));
        fixture.runtime.flush_pending();
        const null_host_recorder::create_record *recreated = create_of(fixture.null_host(), entity);
        REQUIRE(recreated != nullptr);
        CHECK((recreated->flags & CREATE_FLAG_ALREADY_CREATED) == 0);
        CHECK(tally.created_count(entity) == 2);
        CHECK(tally.reloaded_count(entity) == 0);
    }

    TEST_CASE("script_runtime - the frame block is 64-byte aligned and reachable through the table") {
        loaded_fixture fixture = {};
        const conjure_frame_block &block = fixture.runtime.frame_block();
        CHECK(reinterpret_cast<std::uintptr_t>(&block) % 64 == 0);
        CHECK(fixture.runtime.native_api().frame == &block);
        CHECK(block.time_scale == 1.0f);
        CHECK(fixture.runtime.native_api().size == sizeof(conjure_native_api));
        CHECK(fixture.runtime.native_api().layout_hash == CONJURE_NATIVE_API_HASH);
        CHECK(fixture.runtime.native_api().log_write != nullptr);
        CHECK(fixture.runtime.native_api().transform_get_local == nullptr);
    }

    TEST_CASE("script_runtime - dispatch_ui_events makes one managed call in UPDATE and reports the statuses back") {
        // Stands in for the UI runtime's queue: two deliveries of one occurrence sharing its payload, and a release.
        struct recording_source final : ui_event_source {
            std::array<conjure_ui_event_record, 3> records = {};
            std::array<u8, 4> payload = {1, 2, 3, 4};
            usize count = 3;
            u32 takes = 0;
            std::vector<std::vector<u8>> reportedStatuses = {};
            std::vector<i32> results = {};

            [[nodiscard]] ui_event_batch take_ui_events() override {
                ++takes;
                records = {};
                records[0].subscription = 1;
                records[0].payload_offset = 1;
                records[0].payload_size = 2;
                records[1] = records[0];
                records[1].subscription = 2;
                records[2].subscription = 3;
                records[2].status = static_cast<u8>(conjure_ui_event_status::RELEASED);
                return ui_event_batch{std::span<conjure_ui_event_record>(records.data(), count), payload};
            }

            void ui_events_dispatched(std::span<const conjure_ui_event_record> dispatched, i32 result) override {
                std::vector<u8> statuses = {};
                for (const conjure_ui_event_record &record : dispatched) {
                    statuses.push_back(record.status);
                }
                reportedStatuses.push_back(std::move(statuses));
                results.push_back(result);
            }
        };

        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        recording_source source = {};
        fixture.runtime.set_ui_event_source(&source);
        std::vector<u8> phaseInHandler = {};
        std::vector<std::vector<u8>> payloads = {};
        fixture.null_host().set_ui_event_hook(
          [&fixture, &phaseInHandler, &payloads](const conjure_ui_event_record &record, std::span<const u8> bytes) {
              phaseInHandler.push_back(fixture.runtime.frame_block().current_phase);
              payloads.emplace_back(bytes.begin(), bytes.end());
              return record.subscription == 2 ? conjure_ui_event_status::FAULTED : conjure_ui_event_status::DELIVERED;
          }
        );
        fixture.null_host().reset_recorder();

        fixture.runtime.dispatch_ui_events();
        CHECK(source.takes == 1);
        CHECK(fixture.null_host().recorder().count("dispatch_ui_events") == 1);
        REQUIRE(source.results.size() == 1);
        CHECK(source.results[0] == 1);                     // one handler returned
        REQUIRE(source.reportedStatuses.size() == 1);
        CHECK(
          source.reportedStatuses[0]
          == std::vector<u8>{
            static_cast<u8>(conjure_ui_event_status::DELIVERED),
            static_cast<u8>(conjure_ui_event_status::FAULTED),
            static_cast<u8>(conjure_ui_event_status::RELEASED),
          }
        );
        CHECK(phaseInHandler == std::vector<u8>(2, static_cast<u8>(script_phase::UPDATE)));
        CHECK(payloads == std::vector<std::vector<u8>>(2, std::vector<u8>{2, 3}));
        CHECK(fixture.runtime.frame_block().current_phase == static_cast<u8>(script_phase::COUNT));

        SUBCASE("an empty batch makes no managed call and no report") {
            source.count = 0;
            fixture.runtime.dispatch_ui_events();
            CHECK(source.takes == 2);
            CHECK(fixture.null_host().recorder().count("dispatch_ui_events") == 1);
            CHECK(source.results.size() == 1);
        }
        SUBCASE("a runtime that is not ready reports NOT_INITIALISED and leaves the statuses as given") {
            fixture.runtime.shutdown();
            fixture.runtime.dispatch_ui_events();
            REQUIRE(source.results.size() == 2);
            CHECK(source.results[1] == status_of(scripting_error::NOT_INITIALISED));
            CHECK(source.reportedStatuses[1][0] == static_cast<u8>(conjure_ui_event_status::PENDING));
            CHECK(source.reportedStatuses[1][2] == static_cast<u8>(conjure_ui_event_status::RELEASED));
        }
        SUBCASE("an entity disabled since the last phase runs OnDisable before any handler") {
            const ecs::entity scripted = fixture.create_entity();
            const script_entry_id entry = fixture.runtime.add_script(scripted, hash_of(PLAYER), {});
            fixture.runtime.flush_pending();
            const i32 slot = fixture.slot_of(entry);
            REQUIRE(slot != INVALID_SLOT);
            const std::array<ecs::component_id, 1> tags = {fixture.registry.id_of<test_velocity>()};
            fixture.runtime.set_activity_tags(tags);
            fixture.runtime.flush_pending();
            CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(scripted, test_velocity{}));
            REQUIRE(fixture.runtime.stats().pendingActivityChanges == 1);
            fixture.null_host().reset_recorder();
            fixture.runtime.dispatch_ui_events();
            const std::vector<std::string> expected = {"set_active", "dispatch_ui_events"};
            CHECK(fixture.null_host().recorder().calls() == expected);
            CHECK_FALSE(fixture.null_host().is_slot_active(slot));
            CHECK(fixture.runtime.stats().pendingActivityChanges == 0);
            fixture.runtime.set_activity_tags({});
        }
        SUBCASE("a query scope a handler leaves open is force-closed with one WARN") {
            log_capture logs = {};
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
            const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
            u32 opened = 0;
            fixture.null_host().set_ui_event_hook(
              [&fixture, &opened, &position](const conjure_ui_event_record &record, std::span<const u8>) {
                  conjure_query_scope scope = {};
                  if (record.subscription == 1 && fixture.runtime.begin_query_scope(position, scope).has_value()) {
                      ++opened;     // deliberately left open: the dispatch force-closes it like a phase end would
                  }
                  return conjure_ui_event_status::DELIVERED;
              }
            );
            fixture.runtime.dispatch_ui_events();
            CHECK(opened == 1);
            CHECK(fixture.runtime.open_query_scope_count() == 0);
            CHECK_FALSE(fixture.world.is_locked());
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        SUBCASE("without a source nothing is taken or called") {
            fixture.runtime.set_ui_event_source(nullptr);
            fixture.runtime.dispatch_ui_events();
            CHECK(source.takes == 1);
            CHECK(fixture.null_host().recorder().count("dispatch_ui_events") == 1);
        }
    }

    TEST_CASE("script_runtime - the time scale source refreshes the frame block's pending scale before scripts run") {
        loaded_fixture fixture = {};
        CHECK(fixture.runtime.frame_block().pending_time_scale == 1.0f);
        f32 pending = 0.5f;
        fixture.runtime.set_time_scale_source([&pending]() {
            return pending;
        });
        CHECK(fixture.runtime.frame_block().pending_time_scale == 0.5f);     // read at once

        // A Play that follows a request in the same frame: the scripts it creates read the new pending scale.
        std::vector<f32> seenOnCreate = {};
        fixture.null_host().set_create_hook([&fixture, &seenOnCreate](const conjure_create_request &, i32) {
            seenOnCreate.push_back(fixture.runtime.frame_block().pending_time_scale);
        });
        static_cast<void>(fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {}));
        pending = 2.0f;
        fixture.runtime.set_mode(script_mode::PLAY);
        CHECK(seenOnCreate == std::vector<f32>{2.0f});

        std::vector<f32> seenInPhase = {};
        fixture.null_host().set_phase_hook([&fixture, &seenInPhase](script_phase, f32) {
            seenInPhase.push_back(fixture.runtime.frame_block().pending_time_scale);
        });
        pending = 0.25f;
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(seenInPhase == std::vector<f32>{0.25f});

        // Without a source the field keeps what was written last.
        fixture.runtime.set_time_scale_source({});
        pending = 3.0f;
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(seenInPhase == std::vector<f32>{0.25f, 0.25f});
    }

    TEST_CASE("script_runtime - flush handles creates requested during a flush and bounds the loop") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));

        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().liveInstances == 1);

        // Creates queued while a flush runs (as OnCreate would queue them) are picked up by the same loop.
        for (u32 index = 0; index < 20; ++index) {
            static_cast<void>(fixture.runtime.add_script(fixture.create_entity(), hash_of(ENEMY), {}));
        }
        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().liveInstances == 21);
        CHECK(fixture.runtime.stats().pendingCreates == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("script_runtime - remove_script destroys one entry and keeps the others") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id player = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        const script_entry_id enemy = fixture.runtime.add_script(entity, hash_of(ENEMY), {});
        fixture.runtime.flush_pending();
        const i32 playerSlot = fixture.slot_of(player);
        const i32 enemySlot = fixture.slot_of(enemy);
        fixture.null_host().reset_recorder();

        fixture.runtime.remove_script(entity, player);
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK(fixture.null_host().recorder().destroys()[0].slot == playerSlot);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        const std::vector<script_entry_id> remaining = fixture.runtime.scripts_of(entity);
        REQUIRE(remaining.size() == 1);
        CHECK(fixture.runtime.entry(remaining[0])->classHash == hash_of(ENEMY));
        CHECK(fixture.runtime.entry(remaining[0])->managedSlot == enemySlot);
        CHECK(fixture.runtime.entry_of_slot(enemySlot) == remaining[0]);
        fixture.runtime.remove_script(entity, script_entry_id{});       // unknown ids are ignored
        CHECK(fixture.runtime.scripts_of(entity).size() == 1);

        // Removing a queued-but-not-created entry drops its pending create.
        const script_entry_id queued = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        CHECK(fixture.runtime.stats().pendingCreates == 1);
        fixture.runtime.remove_script(entity, queued);
        CHECK(fixture.runtime.stats().pendingCreates == 0);
        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().liveInstances == 1);
    }

    TEST_CASE("script_runtime - set_field validates and applies a single-field blob when live") {
        loaded_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        CONJURE_CHECK_OK(fixture.runtime.set_field(id, hash_of("speed"), json("4.0").root()));
        CHECK(fixture.runtime.entry(id)->fields.root()["speed"].as_f64() == doctest::Approx(4.0));
        CONJURE_CHECK_ERROR(
          fixture.runtime.set_field(id, hash_of("nope"), json("1").root()),
          scripting_error::FIELD_NOT_FOUND
        );
        CONJURE_CHECK_ERROR(
          fixture.runtime.set_field(id, hash_of("speed"), json("\"text\"").root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          fixture.runtime.set_field(script_entry_id{}, hash_of("speed"), json("1").root()),
          scripting_error::INSTANCE_NOT_FOUND
        );
        const script_entry_id unknownClass = fixture.runtime.add_script(entity, 555, {});
        CONJURE_CHECK_ERROR(
          fixture.runtime.set_field(unknownClass, hash_of("speed"), json("1").root()),
          scripting_error::CLASS_NOT_FOUND
        );

        fixture.runtime.set_mode(script_mode::PLAY);
        fixture.null_host().reset_recorder();
        CONJURE_CHECK_OK(fixture.runtime.set_field(id, hash_of("name"), json("\"live\"").root()));
        REQUIRE(fixture.null_host().recorder().applies().size() == 1);
        CHECK(fixture.null_host().recorder().applies()[0].slot == fixture.slot_of(id));
        script_class_info single = player_class();
        const core::result<core::json::document> applied = blob_to_json(
          single,
          fixture.null_host().recorder().applies()[0].blob
        );
        CONJURE_REQUIRE_OK(applied);
        CHECK(applied.value().root().size() == 1);
        CHECK(applied.value().root()["name"].as_string() == "live");
    }

    TEST_CASE("script_runtime - collect_entry_fields refreshes live JSON and preserves unknown keys") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(
          fixture.create_entity(),
          hash_of(PLAYER),
          json(R"({"speed": 1.0, "custom": true})").root()
        );
        fixture.runtime.flush_pending();
        std::vector<u8> live(64);
        const core::result<usize> written = json_to_blob(player_class(), json(R"({"speed": 6.0})").root(), live);
        CONJURE_REQUIRE_OK(written);
        live.resize(written.value());
        fixture.null_host().set_collect_override(fixture.slot_of(id), live);

        const core::result<core::json::document> collected = fixture.runtime.collect_entry_fields(id);
        CONJURE_REQUIRE_OK(collected);
        CHECK(collected.value().root()["speed"].as_f64() == doctest::Approx(6.0));
        CHECK(collected.value().root()["custom"].as_bool() == true);
        CONJURE_CHECK_ERROR(
          fixture.runtime.collect_entry_fields(script_entry_id{}),
          scripting_error::INSTANCE_NOT_FOUND
        );
    }

    TEST_CASE("script_runtime - remap_entity_fields rewrites entity references through the class schema") {
        loaded_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        const ecs::entity before = {40, 1};
        const ecs::entity after = {50, 1};
        core::json::document fields = core::json::document::object();
        fields.set("target", before.to_u64());
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), fields.root());
        fixture.runtime.remap_entity_fields(entity, [before, after](ecs::entity value) {
            return value == before ? after : value;
        });
        CHECK(entity_from_json(fixture.runtime.entry(id)->fields.root()["target"]) == after);
        fixture.runtime.remap_entity_fields(fixture.create_entity(), [](ecs::entity value) {
            return value;
        });
    }

    TEST_CASE("script_runtime - add_script keeps the marked entity fields sorted, once and without an empty name") {
        loaded_fixture fixture = {};
        const std::array<std::string, 4> marked = {"links", "", "link", "links"};
        const std::vector<std::string> expected = {"link", "links"};
        SUBCASE("on a live entity") {
            const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {}, marked);
            REQUIRE(fixture.runtime.entry(id) != nullptr);
            CHECK(fixture.runtime.entry(id)->entityFields == expected);
        }
        SUBCASE("on a reserved id, staged until the flush") {
            ecs::iteration_scope lock = fixture.world.lock_iteration();
            const ecs::entity reserved = fixture.runtime.deferred_commands().create_entity();
            fixture.runtime.note_deferred_reserved(reserved);
            const script_entry_id id = fixture.runtime.add_script(reserved, hash_of(PLAYER), {}, marked);
            REQUIRE(fixture.runtime.entry(id) != nullptr);
            CHECK(fixture.runtime.entry(id)->entityFields == expected);
            lock.release();
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(reserved);
            REQUIRE(scripts.size() == 1);
            CHECK(fixture.runtime.entry(scripts[0])->entityFields == expected);
        }
        SUBCASE("none marked") {
            const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
            REQUIRE(fixture.runtime.entry(id) != nullptr);
            CHECK(fixture.runtime.entry(id)->entityFields.empty());
        }
    }

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-I remap_entity_fields rewrites marked fields without class") {
        // The null host knows no class: only the marks name the entity references.
        scripting_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        const ecs::entity before = {40, 1};
        const ecs::entity after = {50, 1};
        core::json::document fields = core::json::document::object();
        fields.set("link", before.to_u64());
        fields.set("count", before.to_u64());
        const std::array<std::string, 1> marked = {"link"};
        const auto swap = [before, after](ecs::entity value) {
            return value == before ? after : value;
        };
        SUBCASE("a class the runtime does not know") {
            const script_entry_id id =
              fixture.runtime.add_script(entity, hash_of("Game.Unloaded"), fields.root(), marked);
            fixture.runtime.remap_entity_fields(entity, swap);
            CHECK(entity_from_json(fixture.runtime.entry(id)->fields.root()["link"]) == after);
            CHECK(fixture.runtime.entry(id)->fields.root()["count"].as_u64() == before.to_u64());
        }
        SUBCASE("a loaded class whose schema describes the marked field as a number keeps it") {
            fixture.load_fake_classes({make_class("Game.Counted", {}, {
              make_field("link", script_field_kind::INT64, "0"),
            })});
            const script_entry_id id =
              fixture.runtime.add_script(entity, hash_of("Game.Counted"), fields.root(), marked);
            fixture.runtime.remap_entity_fields(entity, swap);
            CHECK(fixture.runtime.entry(id)->fields.root()["link"].as_u64() == before.to_u64());
        }
        SUBCASE("an unmarked entry of an unknown class is left alone") {
            const script_entry_id id = fixture.runtime.add_script(entity, hash_of("Game.Unloaded"), fields.root());
            fixture.runtime.remap_entity_fields(entity, swap);
            CHECK(fixture.runtime.entry(id)->fields.root()["link"].as_u64() == before.to_u64());
        }
    }

    TEST_CASE("script_runtime - add_script by name keeps the name, and the missing-class warning says it") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        fixture.load_fake_classes({});
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id named = fixture.runtime.add_script(entity, "Game.Gone", {});
        REQUIRE(fixture.runtime.entry(named) != nullptr);
        CHECK(fixture.runtime.entry(named)->classHash == hash_of("Game.Gone"));
        CHECK(fixture.runtime.entry(named)->className == "Game.Gone");
        static_cast<void>(fixture.runtime.add_script(entity, hash_of("Game.Nameless"), {}));
        fixture.runtime.flush_pending();
        CHECK(logs.contains(core::log_level::WARN, "script class 'Game.Gone' is not in the loaded assembly"));
        CHECK(logs.contains(
          core::log_level::WARN,
          std::format("script class {:#018x} is not in the loaded assembly", hash_of("Game.Nameless"))
        ));
    }

    TEST_CASE("script_runtime - a missing class names the first affected object once during Play") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        fixture.load_fake_classes({});
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity first = fixture.create_entity();
        fixture.runtime.set_entity_name(first, "Pendulum");
        static_cast<void>(fixture.runtime.add_script(first, "Game.Swing", {}));
        fixture.runtime.flush_pending();
        const ecs::entity second = fixture.create_entity();
        fixture.runtime.set_entity_name(second, "Door");
        static_cast<void>(fixture.runtime.add_script(second, "Game.Swing", {}));
        fixture.runtime.flush_pending();
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "On 'Pendulum', script class 'Game.Swing'"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Locate"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Remove"));
    }

    TEST_CASE("regression - #424 a null host without an assembly marks a missing class and does not warn about it") {
        // An editor without .NET plays on a null host that never loads an assembly. Its start-up said that scripts
        // can't run, and compiling them, which is what the warning asks for, would not help.
        log_capture logs = {};
        scripting_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), "Game.Gone", {});
        fixture.runtime.flush_pending();
        REQUIRE(fixture.runtime.entry(id) != nullptr);
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::CLASS_MISSING));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "is not in the loaded assembly"));
    }

    TEST_CASE("regression - #424 a reload that drops a class or a field keeps the name and the references") {
        const auto linked = [](std::vector<script_field_info> fields) {
            return make_class("Game.Linked", {}, std::move(fields));
        };
        scripting_fixture fixture = {};
        fixture.load_fake_classes({linked({
          make_field("target", script_field_kind::ENTITY, "0"),
          make_field("links", script_field_kind::LIST, "[]", script_field_kind::ENTITY),
          make_field("empty", script_field_kind::ENTITY, "0"),
          make_field("count", script_field_kind::INT64, "0"),
        })});
        const ecs::entity entity = fixture.create_entity();
        const ecs::entity buddy = fixture.create_entity();
        core::json::document fields = core::json::document::object();
        fields.set("target", buddy.to_u64());
        fields.set("links", core::json::array({0, buddy.to_u64()}));
        fields.set("empty", 0);
        fields.set("count", buddy.to_u64());
        // As the managed side adds it: by hash alone.
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of("Game.Linked"), fields.root());
        REQUIRE(id.is_valid());
        const auto saved = [&fixture, entity]() {
            core::result<core::json::document> scripts = fixture.runtime.serialize_entity_scripts(entity);
            CONJURE_REQUIRE_OK(scripts);
            return core::json::document::from_value(scripts->root()["scripts"][0]);
        };
        const auto names = [](const core::json::document &script) {
            std::vector<std::string> result = {};
            for (const core::json::value name : script.root()["entityFields"]) {
                result.emplace_back(name.as_string());
            }
            return result;
        };
        // Live ids look like any other number, so the live form names its references even while the class says which
        // they are: undo may bring this text back after the class is gone. A null reference needs no name.
        const std::vector<std::string> both = {"links", "target"};
        CHECK(names(saved()) == both);
        CHECK(fixture.runtime.entry(id)->entityFields.empty());

        SUBCASE("the class is gone") {
            REQUIRE(fixture.null_host().remove_fake_class(hash_of("Game.Linked")));
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            const core::json::document script = saved();
            CHECK(script.root()["class"].as_string() == "Game.Linked");
            CHECK(names(script) == both);
        }
        SUBCASE("the class stays and one of its fields is gone") {
            REQUIRE(fixture.null_host().remove_fake_class(hash_of("Game.Linked")));
            fixture.load_fake_classes({linked({make_field("target", script_field_kind::ENTITY, "0")})});
            CHECK(fixture.runtime.entry(id)->entityFields == std::vector<std::string>{"links"});
            CHECK(names(saved()) == both);
        }
        SUBCASE("a reference that was set to null since is forgotten") {
            core::json::document cleared = core::json::document::object();
            cleared.set("hash", hash_of("Game.Linked"));
            cleared.set("entityFields", core::json::array({"links", "target"}));
            cleared.set("fields", core::json::object({
              {"target", 0},
              {"links", core::json::array({buddy.to_u64()})},
            }));
            const core::json::document scripts = core::json::object({{"scripts", core::json::array({cleared})}});
            CONJURE_REQUIRE_OK(fixture.runtime.deserialize_entity_scripts(entity, scripts.root()));
            REQUIRE(fixture.null_host().remove_fake_class(hash_of("Game.Linked")));
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(names(saved()) == std::vector<std::string>{"links"});
        }
    }

    TEST_CASE("script_runtime - add_script fails for dead entities, detached worlds and full sets") {
        loaded_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(entity));
        CHECK_FALSE(fixture.runtime.add_script(entity, hash_of(PLAYER), {}).is_valid());

        const ecs::entity full = fixture.create_entity();
        for (u32 index = 0; index < MAX_SCRIPTS_PER_ENTITY; ++index) {
            CAPTURE(index);
            CHECK(fixture.runtime.add_script(full, std::format("Game.Type{}", index), {}).is_valid());
        }
        {
            log_capture logs = {};
            CHECK_FALSE(fixture.runtime.add_script(full, hash_of(PLAYER), {}).is_valid());
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        CHECK(fixture.runtime.scripts_of(full).size() == MAX_SCRIPTS_PER_ENTITY);

        fixture.runtime.attach_world(nullptr);
        CHECK_FALSE(fixture.runtime.add_script(full, hash_of(PLAYER), {}).is_valid());
        CHECK(fixture.runtime.scripts_of(full).empty());
        fixture.runtime.attach_world(&fixture.world);
    }

    TEST_CASE("script_runtime - mark_faulted flags the entry of a slot") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        fixture.runtime.mark_faulted(fixture.slot_of(id), script_callback::UPDATE);
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));
        CHECK(logs.contains(core::log_level::WARN, "UPDATE"));
        CHECK(logs.contains(core::log_level::WARN, "Game.Player"));
        fixture.runtime.mark_faulted(99, script_callback::UPDATE);     // unknown slots are ignored
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("script_runtime - initialise twice is refused and shutdown allows a restart") {
        loaded_fixture fixture = {};
        script_runtime_config config = {};
        config.host.backend = script_backend::NULL_HOST;
        CONJURE_CHECK_ERROR(fixture.runtime.initialise(config), core::error_code::INVALID_STATE);
        fixture.runtime.set_mode(script_mode::PLAY);
        static_cast<void>(fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        fixture.runtime.shutdown();
        CHECK(fixture.runtime.status() == script_host_status::UNINITIALISED);
        CHECK(fixture.runtime.stats().liveInstances == 0);
        CHECK(fixture.runtime.classes().size() == 0);
        CHECK_FALSE(fixture.runtime.is_assembly_loaded());
        CHECK(fixture.null_host().recorder().shutdown_count() == 1);
        CONJURE_REQUIRE_OK(fixture.runtime.initialise(config));
        CHECK(fixture.runtime.status() == script_host_status::READY);
        CHECK(fixture.runtime.mode() == script_mode::EDIT);
    }

    TEST_CASE("script_runtime - entity names are remembered for live entities only") {
        loaded_fixture fixture = {};
        const ecs::entity entity = fixture.create_entity();
        CHECK(fixture.runtime.entity_name(entity).empty());
        fixture.runtime.set_entity_name(entity, "hero");
        CHECK(fixture.runtime.entity_name(entity) == "hero");
        CHECK(fixture.runtime.find_entity_by_name("hero") == entity);
        CHECK(fixture.runtime.find_entity_by_name("villain") == ecs::NULL_ENTITY);
        fixture.runtime.set_entity_name(entity, "");
        CHECK(fixture.runtime.entity_name(entity).empty());
        fixture.runtime.set_entity_name(entity, "hero");
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(entity));
        CHECK(fixture.runtime.entity_name(entity).empty());
        CHECK(fixture.runtime.find_entity_by_name("hero") == ecs::NULL_ENTITY);
        CHECK(fixture.runtime.note_mirror_mismatch(5));
        CHECK_FALSE(fixture.runtime.note_mirror_mismatch(5));
    }

    TEST_CASE("script_runtime - an installed name source keeps the names while it keeps the attached world's") {
        fake_name_source source = {};
        loaded_fixture fixture = {};
        CHECK(fixture.runtime.name_source() == nullptr);
        source.keptWorld = &fixture.world;
        fixture.runtime.set_entity_name_source(&source);
        CHECK(fixture.runtime.name_source() == &source);
        const ecs::entity entity = fixture.create_entity();

        SUBCASE("set, read and find go to the source and the runtime's table stays empty") {
            fixture.runtime.set_entity_name(entity, "hero");
            CHECK(source.assigns == 1);
            CHECK(fixture.runtime.entity_name_count() == 0);
            CHECK(fixture.runtime.entity_name(entity) == "hero");
            CHECK(fixture.runtime.find_entity_by_name("hero") == entity);
            CHECK(fixture.runtime.find_entity_by_name("villain") == ecs::NULL_ENTITY);
            CHECK(source.finds == 2);
            fixture.runtime.set_entity_name(entity, "");
            CHECK(source.assigns == 2);
            CHECK(fixture.runtime.entity_name(entity).empty());
        }
        SUBCASE("a name the source holds before any set_entity_name call is answered") {
            // What a scene file authored: the runtime never saw the name.
            source.names.emplace_back(entity, "authored");
            CHECK(fixture.runtime.entity_name(entity) == "authored");
            CHECK(fixture.runtime.find_entity_by_name("authored") == entity);
        }
        SUBCASE("the core entity_create entry names the entity through the source") {
            const conjure_native_api &api = fixture.runtime.native_api();
            const std::string_view name = "spawned";
            const ecs::entity created =
              ecs::entity::from_u64(api.entity_create(name.data(), static_cast<int32_t>(name.size())));
            REQUIRE(fixture.world.is_alive(created));
            CHECK(source.assigns == 1);
            CHECK(fixture.runtime.entity_name_count() == 0);
            CHECK(api.entity_find_by_name(name.data(), static_cast<int32_t>(name.size())) == created.to_u64());
            std::array<char, 16> buffer = {};
            CHECK(api.entity_get_name(created.to_u64(), buffer.data(), 16) == 7);
            CHECK(std::string_view(buffer.data(), 7) == name);
        }
        SUBCASE("an empty query and a dead entity are answered without asking the source") {
            source.names.emplace_back(entity, "hero");
            CHECK(fixture.runtime.find_entity_by_name("").is_null());
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(entity));
            CHECK(fixture.runtime.entity_name(entity).empty());
            CHECK(source.finds == 0);
            CHECK(source.reads == 0);
        }
        SUBCASE("a source that stops keeping the world's names hands them back to the runtime's table") {
            source.keeping = false;
            fixture.runtime.set_entity_name(entity, "hero");
            CHECK(source.assigns == 0);
            CHECK(fixture.runtime.entity_name_count() == 1);
            CHECK(fixture.runtime.entity_name(entity) == "hero");
            CHECK(fixture.runtime.find_entity_by_name("hero") == entity);
        }
        SUBCASE("a source keeping another world's names is not asked") {
            const ecs::world other(fixture.registry);
            source.keptWorld = &other;
            fixture.runtime.set_entity_name(entity, "hero");
            CHECK(source.assigns == 0);
            CHECK(fixture.runtime.entity_name(entity) == "hero");
        }
        SUBCASE("uninstalling the source restores the runtime's table") {
            fixture.runtime.set_entity_name_source(nullptr);
            CHECK(fixture.runtime.name_source() == nullptr);
            fixture.runtime.set_entity_name(entity, "hero");
            CHECK(source.assigns == 0);
            CHECK(fixture.runtime.find_entity_by_name("hero") == entity);
        }
        fixture.runtime.set_entity_name_source(nullptr);
    }

    TEST_CASE("script_runtime - destroy_entities destroys the listed entities' instances and leaves the others") {
        loaded_fixture fixture({"Game.Guard"});
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity doomed = fixture.create_entity();
        const ecs::entity survivor = fixture.create_entity();
        const script_entry_id doomedPlayer = fixture.runtime.add_script(doomed, hash_of(PLAYER), {});
        const script_entry_id doomedEnemy = fixture.runtime.add_script(doomed, hash_of(ENEMY), {});
        const script_entry_id kept = fixture.runtime.add_script(survivor, hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.016f);
        REQUIRE(fixture.slot_of(doomedPlayer) != INVALID_SLOT);
        REQUIRE(fixture.slot_of(kept) != INVALID_SLOT);
        const i32 keptSlot = fixture.slot_of(kept);
        REQUIRE(fixture.runtime.entry(doomedPlayer)->has_flag(script_entry_flags::STARTED));
        fixture.null_host().reset_recorder();

        SUBCASE("OnDestroy runs once per instance with the entity alive, and the other entity keeps ticking") {
            std::vector<bool> aliveInOnDestroy = {};
            fixture.null_host().set_destroy_hook([&](i32 slot) {
                const ecs::entity owner = ecs::entity::from_u64(fixture.null_host().slot_entity(slot));
                aliveInOnDestroy.push_back(fixture.world.is_alive(owner));
            });
            const std::array<ecs::entity, 1> listed = {doomed};
            fixture.runtime.destroy_entities(listed, true);
            fixture.null_host().set_destroy_hook({});
            CHECK(fixture.null_host().recorder().count("destroy_instances") == 1);
            REQUIRE(fixture.null_host().recorder().destroys().size() == 2);
            CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
            CHECK(aliveInOnDestroy == std::vector<bool>{true, true});
            CHECK(fixture.slot_of(doomedPlayer) == INVALID_SLOT);
            CHECK(fixture.slot_of(doomedEnemy) == INVALID_SLOT);
            CHECK_FALSE(fixture.runtime.entry(doomedPlayer)->has_flag(script_entry_flags::STARTED));
            CHECK_FALSE(fixture.runtime.entry(doomedPlayer)->has_flag(script_entry_flags::CREATED));
            CHECK(fixture.world.is_alive(doomed));
            CHECK(fixture.runtime.scripts_of(doomed).size() == 2);
            CHECK(fixture.slot_of(kept) == keptSlot);
            CHECK(fixture.null_host().is_slot_live(keptSlot));
            fixture.runtime.run_phase(script_phase::UPDATE, 0.016f);
            CHECK(fixture.null_host().slot_phase_count(keptSlot, script_phase::UPDATE) == 2);

            // The entity dies afterwards: nothing is left for the REMOVED observer to defer.
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(doomed));
            fixture.runtime.flush_pending();
            CHECK(fixture.null_host().recorder().destroys().size() == 2);
        }
        SUBCASE("without OnDestroy the instances go silently") {
            const std::array<ecs::entity, 1> listed = {doomed};
            fixture.runtime.destroy_entities(listed, false);
            REQUIRE(fixture.null_host().recorder().destroys().size() == 2);
            CHECK_FALSE(fixture.null_host().recorder().destroys()[0].callOnDestroy);
            CHECK(fixture.slot_of(doomedPlayer) == INVALID_SLOT);
            CHECK(fixture.null_host().is_slot_live(keptSlot));
        }
        SUBCASE("a pending create of a listed entity is dropped, another entity's is kept") {
            const script_entry_id queuedDoomed = fixture.runtime.add_script(doomed, hash_of("Game.Guard"), {});
            const script_entry_id queuedKept = fixture.runtime.add_script(survivor, hash_of(ENEMY), {});
            REQUIRE(fixture.runtime.stats().pendingCreates == 2);
            const std::array<ecs::entity, 1> listed = {doomed};
            fixture.runtime.destroy_entities(listed, true);
            CHECK(fixture.runtime.stats().pendingCreates == 1);
            fixture.runtime.flush_pending();
            CHECK(fixture.slot_of(queuedDoomed) == INVALID_SLOT);
            CHECK(fixture.slot_of(queuedKept) != INVALID_SLOT);
        }
        SUBCASE("a recorded activity change of a listed entity is dropped, another entity's is kept") {
            const std::array<ecs::component_id, 1> tags = {fixture.registry.id_of<test_velocity>()};
            fixture.runtime.set_activity_tags(tags);
            // New tags in PLAY re-check every scripted entity once; that check finds nothing to change.
            fixture.runtime.flush_pending();
            REQUIRE(fixture.runtime.stats().pendingActivityChanges == 0);
            CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(doomed, test_velocity{}));
            CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(survivor, test_velocity{}));
            REQUIRE(fixture.runtime.stats().pendingActivityChanges == 2);
            const std::array<ecs::entity, 1> listed = {doomed};
            fixture.runtime.destroy_entities(listed, true);
            CHECK(fixture.runtime.stats().pendingActivityChanges == 1);
            fixture.runtime.flush_pending();
            CHECK_FALSE(fixture.null_host().is_slot_active(keptSlot));
            fixture.runtime.set_activity_tags({});
        }
        SUBCASE("a repeated entity is destroyed once") {
            const std::array<ecs::entity, 3> listed = {doomed, doomed, doomed};
            fixture.runtime.destroy_entities(listed, true);
            CHECK(fixture.null_host().recorder().count("destroy_instances") == 1);
            CHECK(fixture.null_host().recorder().destroys().size() == 2);
        }
        SUBCASE("an empty span, a dead entity and an entity without scripts change nothing") {
            const ecs::entity bare = fixture.create_entity();
            const ecs::entity dead = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(dead));
            fixture.runtime.destroy_entities({}, true);
            const std::array<ecs::entity, 3> listed = {bare, dead, ecs::NULL_ENTITY};
            fixture.runtime.destroy_entities(listed, true);
            CHECK(fixture.null_host().recorder().count("destroy_instances") == 0);
            CHECK(fixture.slot_of(doomedPlayer) != INVALID_SLOT);
            CHECK(fixture.slot_of(kept) == keptSlot);
        }
    }

    TEST_CASE("script_runtime - a world created without the component registration warns on attach") {
        log_capture logs = {};
        ecs::component_registry bare = {};
        ecs::world world(bare);
        script_runtime runtime(create_script_host(script_backend::NULL_HOST));
        runtime.attach_world(&world);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK_FALSE(runtime.script_component_id().is_valid());
        runtime.attach_world(nullptr);
    }

    TEST_CASE("script_runtime - a game assembly in a non-ASCII directory reaches the host as UTF-8") {
        scripting_fixture fixture = {};
        temp_directory directory = {};
        // "Jörg" spelt as UTF-8 bytes: the classes fixture beside the assembly is found only through them.
        const std::string_view folderUtf8 = "J\xC3\xB6rg";
        core::vfs::native_file_system files(directory.path());
        CONJURE_REQUIRE_OK(files.create_directories(folderUtf8));
        CONJURE_REQUIRE_OK(files.write_text_file(
          std::string(folderUtf8) + "/Game.classes.json",
          R"({"classes":[{"name":"Game.Umlaut"}]})"
        ));
        const std::u8string folder(folderUtf8.begin(), folderUtf8.end());
        const std::filesystem::path assembly = directory.path() / std::filesystem::path(folder) / "Game.dll";

        CONJURE_REQUIRE_OK(fixture.runtime.load_game_assembly(assembly));
        const std::u8string assemblyUtf8 = assembly.u8string();
        const std::string expected(assemblyUtf8.begin(), assemblyUtf8.end());
        REQUIRE_FALSE(fixture.null_host().recorder().loaded_assemblies().empty());
        CHECK(fixture.null_host().recorder().loaded_assemblies().back() == expected);
        CHECK(fixture.null_host().loaded_assembly() == expected);
        CHECK(fixture.runtime.classes().find("Game.Umlaut") != nullptr);
        CHECK(fixture.runtime.assembly_path() == assembly);
    }

    TEST_CASE("script_runtime - initialise with a missing game assembly fails but stays READY") {
        temp_directory directory = {};
        ecs::component_registry registry = {};
        register_test_components(registry);
        ecs::world world(registry);
        {
            script_runtime runtime(create_script_host(script_backend::NULL_HOST));
            runtime.attach_world(&world);
            script_runtime_config config = {};
            config.host.backend = script_backend::NULL_HOST;
            config.gameAssemblyPath = directory.file("Missing.dll");
            CONJURE_CHECK_ERROR(runtime.initialise(config), scripting_error::ASSEMBLY_LOAD_FAILED);
            CHECK(runtime.status() == script_host_status::READY);
            CHECK_FALSE(runtime.is_assembly_loaded());
            CHECK_FALSE(runtime.classes().is_staging_open());

            // Scripting keeps working without an assembly: the next build loads normally.
            CONJURE_REQUIRE_OK(directory.write_text("Game.classes.json", R"({"classes":[{"name":"Game.Late"}]})"));
            CONJURE_REQUIRE_OK(runtime.load_game_assembly(directory.file("Game.dll")));
            CHECK(runtime.is_assembly_loaded());
            CHECK(runtime.classes().find("Game.Late") != nullptr);
            runtime.shutdown();
            runtime.attach_world(nullptr);
        }
        CHECK(script_runtime::active() == nullptr);
    }

    TEST_CASE(
      "regression - code sweep W5-FEATURE-TEST-H on_core_entries_filled runs before the handshake and the assembly load"
    ) {
        // The bindings' counting wrap goes in through this hook: run after the load, it missed every registration
        // the game assembly made while it loaded.
        temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(
          "Game.classes.json",
          R"({"classes":[{"name":"Game.Hooked"},{"name":"Game.Other"}]})"
        ));
        ecs::component_registry registry = {};
        register_test_components(registry);
        ecs::world world(registry);
        {
            script_runtime runtime(create_script_host(script_backend::NULL_HOST));
            runtime.attach_world(&world);
            core_entries_probe probe = {};
            probe.runtime = &runtime;
            sCountedRegisterClassCalls = 0;
            runtime.on_core_entries_filled = probing_hook(probe);
            script_runtime_config config = {};
            config.host.backend = script_backend::NULL_HOST;
            config.gameAssemblyPath = directory.file("Game.dll");
            CONJURE_REQUIRE_OK(runtime.initialise(config));

            CHECK(probe.hookCalls == 1);
            CHECK(probe.coreFilled);
            CHECK_FALSE(probe.hostReady);
            CHECK(probe.loadsBefore == 0);
            CHECK(runtime.native_api().script_register_class == &counted_register_class);
            // The load called through the wrap, which forwarded to the real entry.
            CHECK(sCountedRegisterClassCalls == 2);
            CHECK(runtime.classes().find("Game.Hooked") != nullptr);
            CHECK(runtime.classes().find("Game.Other") != nullptr);
            runtime.shutdown();
            runtime.attach_world(nullptr);
        }
        CHECK(script_runtime::active() == nullptr);
    }

    TEST_CASE("script_runtime - on_core_entries_filled runs once per initialise, never on a load or a reload") {
        temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("Game.classes.json", R"({"classes":[{"name":"Game.Hooked"}]})"));
        ecs::component_registry registry = {};
        register_test_components(registry);
        ecs::world world(registry);
        {
            script_runtime runtime(create_script_host(script_backend::NULL_HOST));
            runtime.attach_world(&world);
            core_entries_probe probe = {};
            probe.runtime = &runtime;
            sCountedRegisterClassCalls = 0;
            runtime.on_core_entries_filled = probing_hook(probe);
            script_runtime_config config = {};
            config.host.backend = script_backend::NULL_HOST;
            CONJURE_REQUIRE_OK(runtime.initialise(config));
            REQUIRE(probe.hookCalls == 1);
            CHECK(sCountedRegisterClassCalls == 0);         // no assembly yet: nothing registered

            SUBCASE("a load and a hot reload keep the wrap and do not run the hook again") {
                CONJURE_REQUIRE_OK(runtime.load_game_assembly(directory.file("Game.dll")));
                CONJURE_REQUIRE_OK(runtime.reload_game_assembly(directory.file("Game.dll")));
                CHECK(probe.hookCalls == 1);
                CHECK(sCountedRegisterClassCalls == 2);
                CHECK(runtime.native_api().script_register_class == &counted_register_class);
            }

            SUBCASE("an initialise after shutdown refills the core slots and runs the hook over them again") {
                runtime.shutdown();
                config.gameAssemblyPath = directory.file("Game.dll");
                CONJURE_REQUIRE_OK(runtime.initialise(config));
                CHECK(probe.hookCalls == 2);
                CHECK_FALSE(probe.replacedOwnWrap);         // the refill put the raw entry back first
                CHECK(sCountedRegisterClassCalls == 1);
                CHECK(runtime.native_api().script_register_class == &counted_register_class);
            }

            SUBCASE("an unbound hook leaves the core entries raw on the next initialise") {
                runtime.shutdown();
                runtime.on_core_entries_filled = {};
                config.gameAssemblyPath = directory.file("Game.dll");
                CONJURE_REQUIRE_OK(runtime.initialise(config));
                CHECK(probe.hookCalls == 1);
                CHECK(runtime.native_api().script_register_class != &counted_register_class);
                CHECK(sCountedRegisterClassCalls == 0);
                CHECK(runtime.classes().find("Game.Hooked") != nullptr);
            }

            runtime.shutdown();
            runtime.attach_world(nullptr);
        }
        CHECK(script_runtime::active() == nullptr);
    }

    TEST_CASE("script_runtime - a core slot the core entries hook leaves null fails initialise, the runtime DISABLED") {
        log_capture logs = {};
        ecs::component_registry registry = {};
        register_test_components(registry);
        ecs::world world(registry);
        {
            script_runtime runtime(create_script_host(script_backend::NULL_HOST));
            runtime.attach_world(&world);
            runtime.on_core_entries_filled = core::delegate<void(conjure_native_api &)>::bind(
              [](conjure_native_api &table) {
                  table.script_register_class = nullptr;
              }
            );
            script_runtime_config config = {};
            config.host.backend = script_backend::NULL_HOST;
            CONJURE_CHECK_ERROR(runtime.initialise(config), scripting_error::NOT_INITIALISED);
            CHECK(runtime.status() == script_host_status::DISABLED);
            CHECK(runtime.host().status() != script_host_status::READY);
            runtime.attach_world(nullptr);
        }
        CHECK(script_runtime::active() == nullptr);
    }

    TEST_CASE("script_runtime - an entity name survives script removal and is forgotten on every destroy path") {
        loaded_fixture fixture = {};
        const ecs::entity scripted = fixture.create_entity();
        REQUIRE(fixture.runtime.add_script(scripted, hash_of(PLAYER), {}).is_valid());
        fixture.runtime.set_entity_name(scripted, "scripted");
        CONJURE_REQUIRE_OK(fixture.world.remove<script_component>(scripted));
        CHECK(fixture.runtime.entity_name(scripted) == "scripted");
        CHECK(fixture.runtime.find_entity_by_name("scripted") == scripted);

        const ecs::entity native = fixture.create_entity();
        const ecs::entity requested = fixture.create_entity();
        const ecs::entity buffered = fixture.create_entity();
        fixture.runtime.set_entity_name(native, "native");
        fixture.runtime.set_entity_name(requested, "requested");
        fixture.runtime.set_entity_name(buffered, "buffered");
        REQUIRE(fixture.runtime.entity_name_count() == 4);

        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(scripted));
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(native));
        CHECK(fixture.runtime.entity_name_count() == 2);

        // Entity.Destroy inside a query scope goes through the runtime's deferred command buffer.
        {
            const ecs::iteration_scope lock = fixture.world.lock_iteration();
            fixture.runtime.request_entity_destroy(requested);
        }
        CHECK(fixture.runtime.entity_name(requested) == "requested");
        static_cast<void>(fixture.world.flush(fixture.runtime.deferred_commands()));
        CHECK_FALSE(fixture.world.is_alive(requested));
        CHECK(fixture.runtime.entity_name_count() == 1);

        ecs::command_buffer commands(fixture.world);
        commands.destroy_entity(buffered);
        static_cast<void>(fixture.world.flush(commands));
        CHECK_FALSE(fixture.world.is_alive(buffered));
        CHECK(fixture.runtime.entity_name_count() == 0);
        CHECK(fixture.runtime.find_entity_by_name("buffered") == ecs::NULL_ENTITY);
    }

    TEST_CASE("script_runtime - remove_script ignores an id that belongs to another entity") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity first = fixture.create_entity();
        const ecs::entity second = fixture.create_entity();
        const script_entry_id firstId = fixture.runtime.add_script(first, hash_of(PLAYER), {});
        const script_entry_id secondId = fixture.runtime.add_script(second, hash_of(ENEMY), {});
        fixture.runtime.flush_pending();
        const i32 firstSlot = fixture.slot_of(firstId);
        REQUIRE(firstSlot != INVALID_SLOT);
        fixture.null_host().reset_recorder();

        fixture.runtime.remove_script(second, firstId);
        CHECK(fixture.null_host().recorder().destroys().empty());
        CHECK(fixture.slot_of(firstId) == firstSlot);
        CHECK(fixture.null_host().is_slot_live(firstSlot));
        CHECK(fixture.runtime.scripts_of(first).size() == 1);
        REQUIRE(fixture.runtime.scripts_of(second).size() == 1);
        CHECK(fixture.runtime.entry(secondId)->classHash == hash_of(ENEMY));
        fixture.runtime.remove_script(fixture.create_entity(), firstId);      // an entity without scripts
        CHECK(fixture.runtime.scripts_of(first).size() == 1);

        fixture.runtime.remove_script(first, firstId);
        CHECK(fixture.runtime.scripts_of(first).empty());
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK(fixture.null_host().recorder().destroys()[0].slot == firstSlot);
    }

    TEST_CASE("script_runtime - an OnCreate fault is flagged and logged with its own message") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        conjure_native_api &api = fixture.runtime.native_api();
        fixture.null_host().set_create_hook([&api](const conjure_create_request &, i32 slot) {
            // What the managed guard does when OnCreate throws; the slot is not mapped yet.
            api.script_mark_faulted(slot, static_cast<uint8_t>(script_callback::CREATE));
        });
        fixture.runtime.flush_pending();
        fixture.null_host().set_create_hook({});

        REQUIRE(fixture.runtime.entry(id) != nullptr);
        CHECK(fixture.runtime.entry(id)->is_live());
        CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "OnCreate"));
        CHECK(logs.contains(core::log_level::WARN, PLAYER));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "three consecutive"));
    }

    TEST_CASE("script_runtime - a reload, a shutdown and a world attach re-arm the mirror mismatch warnings") {
        loaded_fixture fixture = {};
        CHECK(fixture.runtime.note_mirror_mismatch(5));
        CHECK_FALSE(fixture.runtime.note_mirror_mismatch(5));

        // A failed load changes nothing, a successful one re-arms.
        fixture.null_host().set_load_result(status_of(scripting_error::ASSEMBLY_LOAD_FAILED));
        CONJURE_CHECK_ERROR(fixture.runtime.load_game_assembly({}), scripting_error::ASSEMBLY_LOAD_FAILED);
        CHECK_FALSE(fixture.runtime.note_mirror_mismatch(5));
        fixture.null_host().set_load_result(0);
        CONJURE_REQUIRE_OK(fixture.runtime.load_game_assembly({}));
        CHECK(fixture.runtime.note_mirror_mismatch(5));
        CHECK_FALSE(fixture.runtime.note_mirror_mismatch(5));

        fixture.runtime.shutdown();
        script_runtime_config config = {};
        config.host.backend = script_backend::NULL_HOST;
        CONJURE_REQUIRE_OK(fixture.runtime.initialise(config));
        CHECK(fixture.runtime.note_mirror_mismatch(5));
        CHECK_FALSE(fixture.runtime.note_mirror_mismatch(5));

        fixture.runtime.attach_world(&fixture.world);
        CHECK(fixture.runtime.note_mirror_mismatch(5));
        CHECK_FALSE(fixture.runtime.note_mirror_mismatch(5));
    }

    TEST_CASE("regression - review 1 OnDestroy may add scripts while the set being replaced is destroyed") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();

        // "Spawn loot on death": every OnDestroy creates scripted entities, growing the store under the
        // deserialisation that triggered it.
        constexpr u32 LOOT = 64;
        core::status lootCreation = {};
        bool invalidScript = false;
        fixture.null_host().set_destroy_hook([&](i32) {
            for (u32 index = 0; index < LOOT; ++index) {
                const auto created = fixture.world.create_entity();
                if (!created.has_value()) {
                    lootCreation = created.get_error();
                    return;
                }
                if (!fixture.runtime.add_script(created.value(), hash_of(ENEMY), {}).is_valid()) {
                    invalidScript = true;
                    return;
                }
            }
        });
        const core::json::document replacement = json(R"({"scripts":[{"class":"Game.Enemy","fields":{"hp":5}}]})");
        const auto replaced = fixture.runtime.deserialize_entity_scripts(entity, replacement.root());
        fixture.null_host().set_destroy_hook({});
        CONJURE_REQUIRE_OK(replaced);
        CONJURE_REQUIRE_OK(lootCreation);
        REQUIRE_FALSE(invalidScript);

        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 1);
        CHECK(fixture.runtime.entry(scripts[0])->classHash == hash_of(ENEMY));
        CHECK(fixture.runtime.entry(scripts[0])->fields.root()["hp"].as_i64() == 5);
        CHECK(fixture.runtime.store().size() == LOOT + 1);
        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().liveInstances == LOOT + 1);
        CHECK(fixture.runtime.entry(scripts[0])->is_live());
        CHECK(logs.count(core::log_level::WARN) == 0);

        // The same OnDestroy freeing the set itself (the entity went natively) is reported, not written to.
        core::status destruction = {};
        fixture.null_host().set_destroy_hook([&fixture, entity, &destruction](i32) {
            const auto destroyed = fixture.world.destroy_entity(entity);
            if (!destroyed.has_value()) {
                destruction = destroyed.get_error();
            }
        });
        CONJURE_CHECK_ERROR(
          fixture.runtime.deserialize_entity_scripts(entity, replacement.root()),
          scripting_error::INSTANCE_NOT_FOUND
        );
        fixture.null_host().set_destroy_hook({});
        CONJURE_REQUIRE_OK(destruction);
        CHECK_FALSE(fixture.world.is_alive(entity));
        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().liveInstances == LOOT);
    }

    TEST_CASE("regression - review 2 an OnCreate that destroys its entity leaves no orphan instance") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const ecs::entity other = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        static_cast<void>(fixture.runtime.add_script(other, hash_of(ENEMY), {}));
        fixture.runtime.flush_pending();
        REQUIRE(fixture.runtime.stats().liveInstances == 2);

        // A third entity's only script destroys its own entity from OnCreate: the entity goes at once (no
        // live slot yet), so the instance the batch just created must not outlive it.
        fixture.null_host().reset_recorder();
        const ecs::entity self = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(self, hash_of(ENEMY), {}));
        fixture.null_host().set_create_hook([&fixture, self](const conjure_create_request &request, i32) {
            if (ecs::entity::from_u64(request.entity) == self) {
                fixture.runtime.request_entity_destroy(self);
            }
        });
        fixture.runtime.flush_pending();
        fixture.null_host().set_create_hook({});

        CHECK_FALSE(fixture.world.is_alive(self));
        CHECK(fixture.world.is_alive(entity));
        CHECK(fixture.world.is_alive(other));
        CHECK(fixture.null_host().live_slot_count() == 2);
        CHECK(fixture.runtime.stats().liveInstances == 2);
        CHECK(fixture.runtime.stats().pendingDestroys == 0);
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        CHECK(fixture.null_host().recorder().destroys()[0].slot == fixture.null_host().recorder().creates()[0].slot);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - review 4 a reload drains the pending destroys before unloading") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id id = fixture.runtime.add_script(entity, hash_of(PLAYER), {});
        const ecs::entity requested = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(requested, hash_of(ENEMY), {}));
        fixture.runtime.flush_pending();
        const i32 slot = fixture.slot_of(id);

        // A native destroy and an Entity.Destroy earlier in the frame, then the build completes.
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(entity));
        fixture.runtime.request_entity_destroy(requested);
        REQUIRE(fixture.runtime.stats().pendingDestroys == 1);
        REQUIRE(fixture.runtime.stats().pendingEntityDestroys == 1);
        fixture.null_host().reset_recorder();
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));

        const std::vector<std::string> expected = {
          "destroy_instances", "destroy_instances", "load_game_assembly", "unload_game_assembly"
        };
        CHECK(fixture.null_host().recorder().calls() == expected);
        REQUIRE(fixture.null_host().recorder().destroys().size() == 2);
        CHECK(fixture.null_host().recorder().destroys()[0].slot == slot);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        CHECK(fixture.null_host().recorder().destroys()[1].callOnDestroy);
        CHECK_FALSE(fixture.world.is_alive(requested));
        CHECK(fixture.null_host().live_slot_count() == 0);
        CHECK(fixture.runtime.stats().liveInstances == 0);
        CHECK(fixture.runtime.stats().pendingDestroys == 0);
        CHECK(fixture.runtime.stats().pendingEntityDestroys == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - review 5 leaving play clears the started and faulted flags, reload the faulted one") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id id = fixture.runtime.add_script(fixture.create_entity(), hash_of(PLAYER), {});
        fixture.runtime.flush_pending();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.runtime.mark_faulted(fixture.slot_of(id), script_callback::UPDATE);
        REQUIRE(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));
        REQUIRE(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));

        SUBCASE("PLAY -> EDIT -> PLAY starts again") {
            fixture.runtime.set_mode(script_mode::EDIT);
            CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));
            CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));
            fixture.null_host().reset_recorder();
            fixture.runtime.set_mode(script_mode::PLAY);
            REQUIRE(fixture.null_host().recorder().creates().size() == 1);
            CHECK((fixture.null_host().recorder().creates()[0].flags & CREATE_FLAG_ALREADY_STARTED) == 0);
            CHECK_FALSE(fixture.null_host().is_slot_started(fixture.slot_of(id)));
        }
        SUBCASE("a reload keeps started and clears faulted") {
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(fixture.runtime.entry(id)->is_live());
            CHECK(fixture.runtime.entry(id)->has_flag(script_entry_flags::STARTED));
            CHECK_FALSE(fixture.runtime.entry(id)->has_flag(script_entry_flags::FAULTED));
        }
    }

    TEST_CASE("regression - review 8 Entity.Destroy inside a query scope still runs OnDestroy with the entity alive") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity scripted = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(scripted, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        const ecs::entity plain = fixture.create_entity();
        fixture.null_host().reset_recorder();
        {
            const ecs::iteration_scope lock = fixture.world.lock_iteration();
            REQUIRE(fixture.world.is_locked());
            fixture.runtime.request_entity_destroy(scripted);
            fixture.runtime.request_entity_destroy(plain);
            CHECK(fixture.runtime.stats().pendingEntityDestroys == 1);
            CHECK_FALSE(fixture.runtime.deferred_commands().empty());
            CHECK(fixture.world.is_alive(scripted));
            CHECK(fixture.world.is_alive(plain));
        }
        bool aliveInDestroy = false;
        fixture.null_host().set_destroy_hook([&fixture, scripted, &aliveInDestroy](i32) {
            aliveInDestroy = fixture.world.is_alive(scripted);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);     // flushes the deferred commands and the pending
        fixture.null_host().set_destroy_hook({});
        CHECK(aliveInDestroy);
        CHECK_FALSE(fixture.world.is_alive(scripted));
        CHECK_FALSE(fixture.world.is_alive(plain));
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK(fixture.null_host().recorder().destroys()[0].callOnDestroy);
    }

    TEST_CASE("regression - review 10 collision callbacks run inside FIXED_UPDATE and flushes inside their phase") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity a = fixture.create_entity();
        const ecs::entity b = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(a, hash_of(PLAYER), {}));
        static_cast<void>(fixture.runtime.add_script(b, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(a));
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};

        script_phase phaseInCollision = script_phase::COUNT;
        bool openedInCollision = false;
        fixture.null_host().set_collision_hook([&](const conjure_collision_record &) {
            phaseInCollision = fixture.runtime.current_phase();
            conjure_query_scope scope = {};
            openedInCollision = fixture.runtime.begin_query_scope(position, scope).has_value();
            // Deliberately left open: the dispatch force-closes it like a phase end would.
        });
        collision_event event = {};
        event.a = a;
        event.b = b;
        event.kind = collision_kind::COLLISION_ENTER;
        const std::array<collision_event, 1> events = {event};
        fixture.runtime.dispatch_collision_events(events);
        fixture.null_host().set_collision_hook({});
        CHECK(phaseInCollision == script_phase::FIXED_UPDATE);
        CHECK(openedInCollision);
        CHECK(fixture.runtime.current_phase() == script_phase::COUNT);
        CHECK(fixture.runtime.frame_block().current_phase == static_cast<uint8_t>(script_phase::COUNT));
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 2);                // one per record, both force-closed

        // OnCreate of a script created by the flush at the end of a phase runs inside that phase.
        script_phase phaseInCreate = script_phase::COUNT;
        core::result<u32> openedInCreate = core::make_error(scripting_error::NOT_IN_PHASE, "unset");
        fixture.null_host().set_create_hook([&](const conjure_create_request &, i32) {
            phaseInCreate = fixture.runtime.current_phase();
            conjure_query_scope scope = {};
            openedInCreate = fixture.runtime.begin_query_scope(position, scope);
            if (openedInCreate.has_value()) {
                fixture.runtime.end_query_scope(openedInCreate.value());
            }
        });
        static_cast<void>(fixture.runtime.add_script(fixture.create_entity(), hash_of(ENEMY), {}));
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(phaseInCreate == script_phase::UPDATE);
        CHECK(openedInCreate.has_value());
        CHECK(fixture.runtime.current_phase() == script_phase::COUNT);

        // Outside a phase (frame_begin's flush) a query scope is refused.
        static_cast<void>(fixture.runtime.add_script(fixture.create_entity(), hash_of(ENEMY), {}));
        fixture.runtime.flush_pending();
        fixture.null_host().set_create_hook({});
        CHECK(phaseInCreate == script_phase::COUNT);
        CONJURE_CHECK_ERROR(openedInCreate, scripting_error::NOT_IN_PHASE);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("regression - review 20 the serializer refuses an object without a scripts array") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(entity, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        const script_component *component = std::as_const(fixture.world).get<script_component>(entity);
        REQUIRE(component != nullptr);
        fixture.null_host().reset_recorder();
        CONJURE_CHECK_ERROR(
          fixture.runtime.read_set_json(component->setHandle, json(R"({})").root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          fixture.runtime.read_set_json(component->setHandle, json(R"({"foo":1})").root()),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(fixture.runtime.scripts_of(entity).size() == 1);
        CHECK(fixture.runtime.stats().liveInstances == 1);
        CHECK(fixture.null_host().recorder().destroys().empty());
        // A stale handle gets a fresh set (the ADDED observer adopts it later); a malformed document does not.
        const usize setsBefore = fixture.runtime.store().size();
        CONJURE_CHECK_ERROR(
          fixture.runtime.read_set_json(script_store::make_handle(4000, 7), json(R"({"other":[]})").root()),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(fixture.runtime.store().size() == setsBefore);
        const core::result<u32> fresh = fixture.runtime.read_set_json(
          script_store::make_handle(4000, 7),
          json(R"({"scripts":[]})").root()
        );
        CONJURE_REQUIRE_OK(fresh);
        CHECK(fresh.value() != script_store::make_handle(4000, 7));
        CHECK(fixture.runtime.store().size() == setsBefore + 1);
    }

    TEST_CASE("regression - review 21 swapping the attached world binds instances to that world only") {
        log_capture logs = {};
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity original = fixture.create_entity();
        static_cast<void>(fixture.runtime.add_script(original, hash_of(PLAYER), {}));
        fixture.runtime.flush_pending();
        REQUIRE(fixture.runtime.stats().liveInstances == 1);

        ecs::world other(fixture.registry);
        fixture.null_host().reset_recorder();
        fixture.runtime.attach_world(&other);
        CHECK(fixture.runtime.world() == &other);
        CHECK(logs.count(core::log_level::WARN) == 1);               // live instances dropped without OnDestroy
        REQUIRE(fixture.null_host().recorder().destroys().size() == 1);
        CHECK_FALSE(fixture.null_host().recorder().destroys()[0].callOnDestroy);
        CHECK(fixture.runtime.stats().liveInstances == 0);
        CHECK(fixture.runtime.store().size() == 1);                   // the original's set keeps its JSON

        // Only the attached world's entities get instances, in set_mode and in reload.
        const core::result<ecs::entity> created = other.create_entity();
        CONJURE_REQUIRE_OK(created);
        const ecs::entity swapped = created.value();
        static_cast<void>(fixture.runtime.add_script(swapped, hash_of(ENEMY), {}));
        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().liveInstances == 1);
        fixture.runtime.set_mode(script_mode::EDIT);
        fixture.null_host().reset_recorder();
        fixture.runtime.set_mode(script_mode::PLAY);
        REQUIRE(fixture.null_host().recorder().creates().size() == 1);
        CHECK(fixture.null_host().recorder().creates()[0].entity == swapped.to_u64());
        fixture.null_host().reset_recorder();
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
        REQUIRE(fixture.null_host().recorder().creates().size() == 1);
        CHECK(fixture.null_host().recorder().creates()[0].entity == swapped.to_u64());

        // Swapping back adopts the original world's sets again (its component arrived while unobserved).
        fixture.runtime.set_mode(script_mode::EDIT);
        fixture.runtime.attach_world(&fixture.world);
        fixture.runtime.set_mode(script_mode::PLAY);
        REQUIRE(fixture.runtime.stats().liveInstances == 1);
        const i32 lastSlot = fixture.null_host().recorder().creates().back().slot;
        CHECK(fixture.null_host().slot_entity(lastSlot) == original.to_u64());
        CHECK(logs.count(core::log_level::WARN) == 1);
        fixture.runtime.set_mode(script_mode::EDIT);
    }

    TEST_CASE("script_runtime - a reserved id takes component requests in order until the flush") {
        loaded_fixture fixture = {};
        const ecs::component_id positionId = fixture.registry.id_of<test_position>();
        const ecs::component_id velocityId = fixture.registry.id_of<test_velocity>();
        const test_position first = {1.0f, 2.0f, 3.0f};
        const test_position second = {4.0f, 5.0f, 6.0f};
        const std::span<const std::byte> firstBytes = std::as_bytes(std::span(&first, 1));
        const std::span<const std::byte> secondBytes = std::as_bytes(std::span(&second, 1));
        const ecs::entity live = fixture.create_entity();
        const u32 before = fixture.world.entity_count();

        // The lock a query scope holds: create_entity only reserves the id.
        ecs::iteration_scope lock = fixture.world.lock_iteration();
        const ecs::entity reserved = fixture.runtime.deferred_commands().create_entity();
        REQUIRE_FALSE(reserved.is_null());
        CHECK_FALSE(fixture.runtime.is_deferred_reserved(reserved));            // not noted yet
        fixture.runtime.note_deferred_reserved(reserved);
        CHECK(fixture.runtime.is_deferred_reserved(reserved));
        CHECK_FALSE(fixture.world.is_alive(reserved));
        const auto flush = [&fixture, &lock, reserved]() {
            CHECK_FALSE(fixture.world.is_alive(reserved));                     // nothing applies before the flush
            lock.release();
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);              // the phase end flushes the buffer
            CHECK_FALSE(fixture.runtime.is_deferred_reserved(reserved));
        };

        SUBCASE("two components with their values") {
            CHECK(fixture.runtime.record_reserved_add(reserved, positionId, firstBytes));
            CHECK(fixture.runtime.record_reserved_add(reserved, velocityId, {}));
            flush();
            REQUIRE(fixture.world.is_alive(reserved));
            REQUIRE(fixture.world.has<test_position>(reserved));
            CHECK(*std::as_const(fixture.world).get<test_position>(reserved) == first);
            CHECK(fixture.world.has<test_velocity>(reserved));
            CHECK(fixture.world.entity_count() == before + 1);
        }
        SUBCASE("a second add overwrites the first") {
            CHECK(fixture.runtime.record_reserved_add(reserved, positionId, firstBytes));
            CHECK(fixture.runtime.record_reserved_add(reserved, positionId, secondBytes));
            flush();
            REQUIRE(fixture.world.has<test_position>(reserved));
            CHECK(*std::as_const(fixture.world).get<test_position>(reserved) == second);
        }
        SUBCASE("a set after the add writes its value") {
            CHECK(fixture.runtime.record_reserved_add(reserved, positionId, firstBytes));
            CHECK(fixture.runtime.record_reserved_set(reserved, positionId, secondBytes));
            flush();
            REQUIRE(fixture.world.has<test_position>(reserved));
            CHECK(*std::as_const(fixture.world).get<test_position>(reserved) == second);
        }
        SUBCASE("add then remove") {
            CHECK(fixture.runtime.record_reserved_add(reserved, positionId, firstBytes));
            CHECK(fixture.runtime.record_reserved_add(reserved, velocityId, {}));
            CHECK(fixture.runtime.record_reserved_remove(reserved, velocityId));
            CHECK_FALSE(fixture.runtime.record_reserved_remove(reserved, velocityId));      // nothing left to remove
            flush();
            REQUIRE(fixture.world.is_alive(reserved));
            CHECK(fixture.world.has<test_position>(reserved));
            CHECK_FALSE(fixture.world.has<test_velocity>(reserved));
        }
        SUBCASE("a remove with nothing recorded and a set without an add change nothing") {
            CHECK_FALSE(fixture.runtime.record_reserved_remove(reserved, velocityId));
            CHECK(fixture.runtime.record_reserved_set(reserved, positionId, firstBytes));   // skipped at the flush
            flush();
            REQUIRE(fixture.world.is_alive(reserved));
            CHECK_FALSE(fixture.world.has<test_position>(reserved));
            CHECK_FALSE(fixture.world.has<test_velocity>(reserved));
        }
        SUBCASE("components the caller recorded with the note can be removed") {
            fixture.runtime.deferred_commands().add_raw(reserved, velocityId);
            const std::array<ecs::component_id, 1> recorded = {velocityId};
            fixture.runtime.note_deferred_reserved(reserved, recorded);
            CHECK(fixture.runtime.record_reserved_remove(reserved, velocityId));
            flush();
            REQUIRE(fixture.world.is_alive(reserved));
            CHECK_FALSE(fixture.world.has<test_velocity>(reserved));
        }
        SUBCASE("a destroy wins over what was recorded before and after it") {
            CHECK(fixture.runtime.record_reserved_add(reserved, positionId, firstBytes));
            fixture.runtime.request_entity_destroy(reserved);
            CHECK(fixture.runtime.record_reserved_add(reserved, velocityId, {}));
            flush();
            CHECK_FALSE(fixture.world.is_alive(reserved));
            CHECK(fixture.world.entity_count() == before);
        }
        SUBCASE("other ids and unregistered components are not recorded") {
            const u32 commands = fixture.runtime.deferred_commands().command_count();
            CHECK_FALSE(fixture.runtime.record_reserved_add(live, positionId, firstBytes));
            CHECK_FALSE(fixture.runtime.record_reserved_set(live, positionId, firstBytes));
            CHECK_FALSE(fixture.runtime.record_reserved_remove(live, positionId));
            CHECK_FALSE(fixture.runtime.record_reserved_add(ecs::NULL_ENTITY, positionId, {}));
            CHECK_FALSE(fixture.runtime.record_reserved_add(reserved, ecs::component_id{}, {}));
            CHECK_FALSE(fixture.runtime.record_reserved_set(reserved, ecs::component_id{}, {}));
            CHECK_FALSE(fixture.runtime.record_reserved_remove(reserved, ecs::component_id{}));
            CHECK(fixture.runtime.deferred_commands().command_count() == commands);
            fixture.runtime.note_deferred_reserved(ecs::NULL_ENTITY);
            fixture.runtime.note_deferred_instance(ecs::NULL_ENTITY);
            CHECK_FALSE(fixture.runtime.is_deferred_reserved(ecs::NULL_ENTITY));
            flush();
            CHECK(fixture.world.is_alive(reserved));                           // the bare create still applies
            CHECK_FALSE(fixture.world.has<test_position>(live));
        }
    }

    TEST_CASE("script_runtime - add_script on a reserved id stages the scripts the flush creates") {
        loaded_fixture fixture({"A", "B", "C", "D", "E", "F"});
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::component_id scriptId = fixture.runtime.script_component_id();
        const usize setsBefore = fixture.runtime.store().size();
        ecs::iteration_scope lock = fixture.world.lock_iteration();
        const ecs::entity reserved = fixture.runtime.deferred_commands().create_entity();
        fixture.runtime.note_deferred_reserved(reserved);
        const core::json::document speed = json(R"({"speed": 7})");
        const script_entry_id first = fixture.runtime.add_script(reserved, hash_of(PLAYER), speed.root());
        const script_entry_id second = fixture.runtime.add_script(reserved, hash_of(ENEMY), {});
        REQUIRE(first.is_valid());
        REQUIRE(second.is_valid());
        CHECK(first.setHandle == second.setHandle);
        CHECK(second.entryIndex == 1);
        CHECK(fixture.runtime.stats().pendingCreates == 0);                    // nothing exists to create yet
        fixture.null_host().reset_recorder();

        SUBCASE("the flush places the entity with the staged set and creates both instances") {
            lock.release();
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            REQUIRE(fixture.world.is_alive(reserved));
            const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(reserved);
            REQUIRE(scripts.size() == 2);
            CHECK(scripts[0] == first);                                         // the staged set was adopted
            CHECK(scripts[1] == second);
            CHECK(fixture.null_host().recorder().creates().size() == 2);
            CHECK(fixture.runtime.stats().liveInstances == 2);
            CHECK(fixture.slot_of(first) != INVALID_SLOT);
            const script_set *adopted = fixture.runtime.store().find(first.setHandle);
            REQUIRE(adopted != nullptr);
            CHECK(adopted->owner == reserved);
            CHECK(fixture.runtime.store().size() == setsBefore + 1);
        }
        SUBCASE("a destroy recorded after the scripts drops them and frees the staged set") {
            fixture.runtime.request_entity_destroy(reserved);
            lock.release();
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK_FALSE(fixture.world.is_alive(reserved));
            CHECK(fixture.null_host().recorder().creates().empty());
            CHECK(fixture.runtime.store().size() == setsBefore);
        }
        SUBCASE("removing script_component drops the scripts staged before it, not those after") {
            CHECK(fixture.runtime.record_reserved_remove(reserved, scriptId));
            CHECK_FALSE(fixture.runtime.store().contains(first.setHandle));
            CHECK_FALSE(fixture.runtime.record_reserved_remove(reserved, scriptId));
            const script_entry_id later = fixture.runtime.add_script(reserved, hash_of(ENEMY), {});
            REQUIRE(later.is_valid());
            CHECK(later.entryIndex == 0);
            lock.release();
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            REQUIRE(fixture.world.is_alive(reserved));
            const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(reserved);
            REQUIRE(scripts.size() == 1);
            CHECK(scripts[0] == later);
            REQUIRE(fixture.null_host().recorder().creates().size() == 1);
            CHECK(fixture.null_host().recorder().creates()[0].classHash == hash_of(ENEMY));
            CHECK(fixture.runtime.store().size() == setsBefore + 1);
        }
        SUBCASE("the script limit holds for a reserved id") {
            for (u32 index = 2; index < MAX_SCRIPTS_PER_ENTITY; ++index) {
                CAPTURE(index);
                const std::string_view names[] = {"A", "B", "C", "D", "E", "F"};
                CHECK(fixture.runtime.add_script(reserved, names[index - 2], {}).is_valid());
            }
            CHECK_FALSE(fixture.runtime.add_script(reserved, "Game.Ninth", {}).is_valid());
            lock.release();
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK(fixture.runtime.scripts_of(reserved).size() == MAX_SCRIPTS_PER_ENTITY);
        }
        SUBCASE("attaching another world frees the staged set with the buffer") {
            lock.release();
            ecs::world other(fixture.registry);
            fixture.runtime.attach_world(&other);
            CHECK_FALSE(fixture.runtime.is_deferred_reserved(reserved));
            CHECK(fixture.runtime.store().size() == setsBefore);
            fixture.runtime.attach_world(&fixture.world);
            CHECK_FALSE(fixture.world.is_alive(reserved));
        }
    }

    TEST_CASE("regression - code sweep OWN-P2 a destroy of a deferred instantiation root cancels the copy") {
        // Owner ruling 2026-11-24: an entity accepts work as soon as it has an id, the destroy of a root
        // Prefab.Instantiate reserved in the scope included. It is recorded in call order and the flush cancels the
        // copy, so neither the root nor the archive's entities become alive and no script of either is created.
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity source = fixture.create_entity();
        const ecs::entity inner = fixture.create_entity();
        REQUIRE(fixture.runtime.add_script(source, hash_of(PLAYER), {}).is_valid());
        const std::array<ecs::entity, 2> sources = {source, inner};
        core::result<ecs::entity_archive> captured = ecs::entity_archive::capture(fixture.world, sources);
        CONJURE_REQUIRE_OK(captured);
        const std::shared_ptr<const ecs::entity_archive> archive =
          std::make_shared<const ecs::entity_archive>(std::move(captured).value());
        fixture.runtime.flush_pending();
        fixture.null_host().reset_recorder();
        const u32 entitiesBefore = fixture.world.entity_count();
        const usize setsBefore = fixture.runtime.store().size();

        ecs::iteration_scope lock = fixture.world.lock_iteration();
        const core::result<ecs::entity> instantiated = fixture.runtime.deferred_commands().instantiate(archive);
        CONJURE_REQUIRE_OK(instantiated);
        const ecs::entity root = instantiated.value();
        fixture.runtime.note_deferred_instance(root);
        const test_velocity moving{1.0f, 2.0f};
        CHECK(fixture.runtime.record_reserved_add(
          root,
          fixture.registry.id_of<test_velocity>(),
          std::as_bytes(std::span<const test_velocity, 1>(&moving, 1))
        ));
        REQUIRE(fixture.runtime.add_script(root, hash_of(ENEMY), {}).is_valid());
        fixture.runtime.request_entity_destroy(root);
        CHECK(fixture.runtime.deferred_commands().command_count() == 4);    // instantiate, add, add, destroy
        lock.release();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);

        CHECK_FALSE(fixture.world.is_alive(root));
        CHECK_FALSE(fixture.runtime.is_deferred_reserved(root));
        CHECK(fixture.world.entity_count() == entitiesBefore);
        CHECK(fixture.runtime.store().size() == setsBefore);             // the staged set went with the root
        CHECK(fixture.null_host().recorder().creates().empty());
        CONJURE_CHECK_OK(fixture.world.validate());
    }

    TEST_CASE("script_runtime - a staged duplicate yields to the prefab root and logs one error") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const auto source = fixture.create_entity();
        const auto fields = json(R"({"speed":7})");
        REQUIRE(fixture.runtime.add_script(source, hash_of(PLAYER), fields.root()).is_valid());
        const std::array sources = {source};
        auto copy = ecs::entity_archive::capture(fixture.world, sources);
        CONJURE_REQUIRE_OK(copy);
        const auto archive = std::make_shared<const ecs::entity_archive>(std::move(copy).value());
        fixture.runtime.flush_pending();
        auto lock = fixture.world.lock_iteration();
        const auto instance = fixture.runtime.deferred_commands().instantiate(archive);
        CONJURE_REQUIRE_OK(instance);
        const auto root = instance.value();
        fixture.runtime.note_deferred_instance(root);
        REQUIRE(fixture.runtime.add_script(root, hash_of(PLAYER), {}).is_valid());
        REQUIRE(fixture.runtime.add_script(root, hash_of(ENEMY), {}).is_valid());
        log_capture logs = {};
        logs.allow_errors();
        lock.release();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, "already has the script 'Game.Player'"));
        const auto ids = fixture.runtime.scripts_of(root);
        REQUIRE(ids.size() == 2);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(ids[0])).fields.root()["speed"].as_i64() == 7);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(ids[1])).classHash == hash_of(ENEMY));
    }

    TEST_CASE("script_runtime - an instantiation root appends staged scripts to the set its archive brings") {
        loaded_fixture fixture = {};
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity source = fixture.create_entity();
        REQUIRE(fixture.runtime.add_script(source, hash_of(PLAYER), {}).is_valid());
        const std::array<ecs::entity, 1> sources = {source};
        core::result<ecs::entity_archive> captured = ecs::entity_archive::capture(fixture.world, sources);
        CONJURE_REQUIRE_OK(captured);
        const std::shared_ptr<const ecs::entity_archive> archive =
          std::make_shared<const ecs::entity_archive>(std::move(captured).value());
        fixture.runtime.flush_pending();
        fixture.null_host().reset_recorder();

        ecs::iteration_scope lock = fixture.world.lock_iteration();
        const core::result<ecs::entity> instantiated = fixture.runtime.deferred_commands().instantiate(archive);
        CONJURE_REQUIRE_OK(instantiated);
        const ecs::entity root = instantiated.value();
        fixture.runtime.note_deferred_instance(root);
        CHECK(fixture.runtime.is_deferred_reserved(root));
        CHECK(fixture.runtime.is_deferred_instance(root));
        // The archive's components are unknown before the flush: a remove is always recorded.
        CHECK(fixture.runtime.record_reserved_remove(root, fixture.registry.id_of<test_velocity>()));
        REQUIRE(fixture.runtime.add_script(root, hash_of(ENEMY), {}).is_valid());
        lock.release();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);

        REQUIRE(fixture.world.is_alive(root));
        CHECK_FALSE(fixture.runtime.is_deferred_instance(root));
        const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(root);
        REQUIRE(scripts.size() == 2);
        REQUIRE(fixture.runtime.entry(scripts[0]) != nullptr);
        REQUIRE(fixture.runtime.entry(scripts[1]) != nullptr);
        CHECK(fixture.runtime.entry(scripts[0])->classHash == hash_of(PLAYER));      // the archive's script first
        CHECK(fixture.runtime.entry(scripts[1])->classHash == hash_of(ENEMY));
        CHECK(fixture.null_host().recorder().creates().size() == 2);
        CHECK(fixture.runtime.stats().liveInstances == 3);
    }
}
