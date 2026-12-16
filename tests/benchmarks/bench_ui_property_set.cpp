// Game C#'s writes to a UI instance (docs/design/19_ui_system.md 8.2, 22.1) on the real CLR: one UPDATE is
// UiPropertySetProbe's 100,000 UiInstance.SetInt32 calls, each through ui_set_i32, the contract hash check and the
// staging of an INT value, on the HUD fixture of tests/ui/data registered as "Hud" in the GAME context. Nothing is
// published between iterations: every write replaces the staged value, as a script writing a property every frame
// does. Skips (exit 77 under CTest) when the managed SDK was not built or no .NET runtime is installed; a UI fixture
// or a bindings fill that fails is a failure.

#include "bench_support.h"
#include "bench_ui_support.h"

#include "conjure/bench/benchmark.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#include <optional>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::bench;
using namespace conjure::bench::support;

namespace {

    constexpr std::string_view UI_PROPERTY_SET_PROBE_CLASS = "Conjure.TestScripts.UiPropertySetProbe";
    constexpr u32 UI_PROPERTY_SETS_PER_UPDATE = 100000;     // UiPropertySetProbe.CallsPerUpdate
    constexpr ui::member_index UI_PROPERTY_SET_HEALTH = 0;
    constexpr f32 UI_PROPERTY_SET_STEP_SECONDS = 1.0f / 60.0f;

    /// <summary>
    /// The HUD registered as "Hud" in a UI runtime's GAME context, the bindings' table filled with that runtime and a
    /// script_runtime over the real CLR with Conjure.TestScripts v1 loaded in PLAY mode. The script runtime is
    /// declared after the world and the UI runtime so it shuts down first.
    /// </summary>
    class ui_property_set_fixture {
        public:
            ecs::component_registry registry = {};
            ecs::world world;                       // no default: built on the registry
            ui::ui_runtime uiRuntime;               // no default: built from a desc
            scripting::script_runtime runtime;      // no default: built on the host
            ui::instance_handle hud = {};
            u64 contractHash = 0;
            std::string failure = {};
            bool machinePrecondition = false;       // the failure is the CLR's, not the UI's or the bindings'

        private:
            std::optional<ui::ui_document> mDocument = std::nullopt;

        public:
            ui_property_set_fixture() :
                world((CONJURE_UNUSED(scripting::register_script_component(registry)), registry)),
                uiRuntime(ui::runtime_desc{}),
                runtime(scripting::create_script_host(scripting::script_backend::DOTNET)) {}

            ~ui_property_set_fixture() {
                runtime.shutdown();
                bindings::clear_active_context();
            }

            ui_property_set_fixture(const ui_property_set_fixture &) = delete;
            ui_property_set_fixture &operator=(const ui_property_set_fixture &) = delete;

        public:
            /// <summary>
            /// Imports and registers the HUD, fills the table and starts the CLR; 'failure' names the problem when
            /// false, and 'machinePrecondition' says whether it was the CLR's start.
            /// </summary>
            [[nodiscard]] bool initialise() {
                mDocument = load_ui_hud_fixture(failure);
                if (!mDocument.has_value()) {
                    return false;
                }
                const core::result<ui::instance_handle> created =
                  uiRuntime.create_instance(ui::GAME_CONTEXT, *mDocument);
                if (!created.has_value()) {
                    failure = "the HUD instance could not be created";
                    return false;
                }
                hud = created.value();
                if (!uiRuntime.register_instance(ui::GAME_CONTEXT, "Hud", hud).has_value()) {
                    failure = "the HUD instance could not be registered as Hud";
                    return false;
                }
                contractHash = mDocument->contract_hash();

                runtime.attach_registry(&registry);
                runtime.attach_world(&world);
                bindings::binding_context context = {};
                context.world = &world;
                context.components = &registry;
                context.scripting = &runtime;
                context.ui = &uiRuntime;
                if (!bindings::fill_native_table(runtime.native_api(), context).has_value()) {
                    failure = "the bindings could not fill the native table";
                    return false;
                }
                scripting::script_runtime_config config = {};
                config.host.backend = scripting::script_backend::DOTNET;
                config.host.managedDirectory = managed_directory();
                config.gameAssemblyPath = test_scripts_assembly();
                config.initialMode = scripting::script_mode::PLAY;
                const core::result<void> initialised = runtime.initialise(config);
                if (!initialised.has_value()) {
                    failure = "script runtime: " + initialised.get_error().to_string();
                    machinePrecondition = true;
                    return false;
                }
                if (runtime.status() != scripting::script_host_status::READY) {
                    failure = "script runtime is not READY after initialisation";
                    machinePrecondition = true;
                    return false;
                }
                return true;
            }

            /// <summary>
            /// Adds the probe with the HUD's contract hash in its ContractHash field; false when the runtime refused.
            /// </summary>
            [[nodiscard]] bool add_probe() {
                const core::result<ecs::entity> created = world.create_entity();
                if (!created.has_value()) {
                    return false;
                }
                core::json::document fields = core::json::document::object();
                fields.set("ContractHash", static_cast<i64>(contractHash));
                const u64 classHash = scripting::script_name_hash(UI_PROPERTY_SET_PROBE_CLASS);
                return runtime.add_script(created.value(), classHash, fields.root()).is_valid();
            }

            /// <summary>
            /// The Health value Game code reads now.
            /// </summary>
            [[nodiscard]] std::optional<i32> health() const {
                const core::result<ui::value_view> read =
                  uiRuntime.get_value(hud, contractHash, UI_PROPERTY_SET_HEALTH);
                if (!read.has_value() || read.value().kind() != ui::value_kind::INT) {
                    return std::nullopt;
                }
                return read.value().as_int();
            }
    };
}

CONJURE_BENCHMARK(scripting.ui_property_set_100k) {
    std::string reason = {};
    if (!dotnet_available(reason)) {
        context.skip(reason);
        return;
    }
    ui_property_set_fixture fixture = {};
    if (!fixture.initialise()) {
        if (fixture.machinePrecondition) {
            context.skip(fixture.failure);
        } else {
            context.fail(fixture.failure);
        }
        return;
    }
    if (!fixture.add_probe()) {
        context.skip("the runtime refused the UiPropertySetProbe script");
        return;
    }
    fixture.runtime.flush_pending();
    if (fixture.runtime.stats().liveInstances != 1) {
        context.skip("the UiPropertySetProbe instance was not created");
        return;
    }

    // One UPDATE is the probe's 100,000 writes: the bridge call, the contract hash check and the staging.
    context.set_items(UI_PROPERTY_SETS_PER_UPDATE);
    context.measure([&]() {
        fixture.runtime.run_phase(scripting::script_phase::UPDATE, UI_PROPERTY_SET_STEP_SECONDS);
    });

    // Every write landed: the last one is the newest staged value, which a refused write (a stale hash, a dead
    // instance, the probe not finding "Hud") would have left at the document's default of 100.
    const std::optional<i32> health = fixture.health();
    if (!health.has_value() || *health < static_cast<i32>(UI_PROPERTY_SETS_PER_UPDATE) - 1) {
        context.fail("UiPropertySetProbe's writes did not reach the HUD's Health member");
    }
}
