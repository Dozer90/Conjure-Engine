// The game UI's event delivery to C# (docs/design/19_ui_system.md 8.5, 22.1) on the real CLR: one frame's 1,000
// deliveries handed to managed in the one batched dispatch_ui_events call scripting.ui_dispatch makes, each running its
// C# handler. UiDispatchBenchProbe subscribes 1,000 handlers to the Health Changed occurrences of the HUD fixture
// registered as "Hud"; one published change is taken from the UI runtime once, and the source hands those records back
// as PENDING every iteration, so the measured loop allocates nothing on the native side; the managed side is sampled
// around it (GC.GetAllocatedBytesForCurrentThread through sample_memory), and a byte it allocates fails the scenario.
// Skips (exit 77 under CTest) when the managed SDK was not built or no .NET runtime is installed; a UI fixture or a
// bindings fill that fails is a failure.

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
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::bench;
using namespace conjure::bench::support;

namespace {

    constexpr std::string_view UI_DISPATCH_PROBE_CLASS = "UiProbeScripts.UiDispatchBenchProbe";
    constexpr u32 UI_DISPATCH_EVENTS = 1000;
    constexpr ui::member_index UI_DISPATCH_HEALTH = 0;

    /// <summary>
    /// One frame's deliveries, taken from the UI runtime once and rewritten to PENDING before every take: managed
    /// writes each record's status.
    /// </summary>
    class ui_dispatch_source final : public scripting::ui_event_source {
        public:
            std::vector<conjure_ui_event_record> records = {};
            std::vector<u8> payload = {};
            i32 lastResult = 0;
            u32 lastAnswered = 0;

        public:
            /// <summary>
            /// Takes the runtime's deliveries and maps each to a record, as the UI subsystem's event queue does.
            /// </summary>
            void fill(ui::ui_runtime &runtime) {
                std::vector<ui::event_delivery> deliveries = {};
                std::vector<std::byte> blob = {};
                const u32 count = runtime.take_events(deliveries, blob);
                records.resize(count);
                for (u32 index = 0; index < count; ++index) {
                    const ui::event_delivery &delivery = deliveries[index];
                    conjure_ui_event_record &record = records[index];
                    record = {};
                    record.instance = delivery.instance.to_u64();
                    record.context = static_cast<u32>(delivery.context);
                    record.member = delivery.event;
                    record.subscription = delivery.managedSlot;
                    record.subscription_generation = delivery.managedGeneration;
                    record.payload_offset = delivery.payloadOffset;
                    record.payload_size = delivery.payloadSize;
                    record.player = delivery.player;
                    record.method = static_cast<u8>(delivery.method);
                }
                payload.resize(blob.size());
                std::ranges::transform(blob, payload.begin(), [](std::byte value) {
                    return static_cast<u8>(value);
                });
            }

            /// <summary>
            /// True when the last dispatch handed back the whole batch with every handler run.
            /// </summary>
            [[nodiscard]] bool delivered_all() const {
                return lastResult == static_cast<i32>(records.size()) && lastAnswered == records.size() &&
                       std::ranges::all_of(records, [](const conjure_ui_event_record &record) {
                           return record.status == static_cast<u8>(conjure_ui_event_status::DELIVERED);
                       });
            }

            [[nodiscard]] scripting::ui_event_batch take_ui_events() override {
                for (conjure_ui_event_record &record : records) {
                    record.status = static_cast<u8>(conjure_ui_event_status::PENDING);
                }
                return scripting::ui_event_batch{records, payload};
            }

            void ui_events_dispatched(std::span<const conjure_ui_event_record> answered, i32 result) override {
                lastResult = result;
                lastAnswered = static_cast<u32>(answered.size());
            }
    };

    /// <summary>
    /// The HUD registered as "Hud" in a UI runtime's GAME context, the bindings' table filled with that runtime and a
    /// script_runtime over the real CLR with Conjure.TestScripts v1 loaded in PLAY mode. The script runtime is
    /// declared after the world and the UI runtime so it shuts down first.
    /// </summary>
    class ui_dispatch_fixture {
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
            ui_dispatch_fixture() :
                world((CONJURE_UNUSED(scripting::register_script_component(registry)), registry)),
                uiRuntime(ui::runtime_desc{}),
                runtime(scripting::create_script_host(scripting::script_backend::DOTNET)) {}

            ~ui_dispatch_fixture() {
                runtime.set_ui_event_source(nullptr);
                runtime.shutdown();
                bindings::clear_active_context();
            }

            ui_dispatch_fixture(const ui_dispatch_fixture &) = delete;
            ui_dispatch_fixture &operator=(const ui_dispatch_fixture &) = delete;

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
            /// Adds the probe, which subscribes its handlers in OnCreate; false when the runtime refused it.
            /// </summary>
            [[nodiscard]] bool add_probe() {
                const core::result<ecs::entity> created = world.create_entity();
                if (!created.has_value()) {
                    return false;
                }
                core::json::document fields = core::json::document::object();
                fields.set("Subscriptions", static_cast<i64>(UI_DISPATCH_EVENTS));
                const u64 classHash = scripting::script_name_hash(UI_DISPATCH_PROBE_CLASS);
                return runtime.add_script(created.value(), classHash, fields.root()).is_valid();
            }

            /// <summary>
            /// Stages a Health change and publishes it: one occurrence, a delivery per subscription.
            /// </summary>
            [[nodiscard]] bool publish_change() {
                const core::result<void> staged =
                  uiRuntime.set_value(hud, contractHash, UI_DISPATCH_HEALTH, ui::value_view::of_int(1));
                if (!staged.has_value()) {
                    return false;
                }
                uiRuntime.publish(1);
                return true;
            }
    };
}

CONJURE_BENCHMARK(scripting.ui_dispatch_1k_events) {
    std::string reason = {};
    if (!dotnet_available(reason)) {
        context.skip(reason);
        return;
    }
    // Declared before the fixture, so it outlives the runtime it is installed in.
    ui_dispatch_source source = {};
    ui_dispatch_fixture fixture = {};
    if (!fixture.initialise()) {
        if (fixture.machinePrecondition) {
            context.skip(fixture.failure);
        } else {
            context.fail(fixture.failure);
        }
        return;
    }
    if (!fixture.add_probe()) {
        context.skip("the runtime refused the UiDispatchBenchProbe script");
        return;
    }
    fixture.runtime.flush_pending();
    if (!fixture.publish_change()) {
        context.fail("the Health change could not be staged");
        return;
    }
    source.fill(fixture.uiRuntime);
    if (source.records.size() != UI_DISPATCH_EVENTS) {
        context.fail("the published change did not reach every subscription of UiDispatchBenchProbe");
        return;
    }
    fixture.runtime.set_ui_event_source(&source);

    // One untimed dispatch proves every record reaches its C# handler.
    fixture.runtime.dispatch_ui_events();
    if (!source.delivered_all()) {
        context.fail("the managed dispatch did not run the handler of every record of the batch");
        return;
    }

    context.set_items(UI_DISPATCH_EVENTS);
    static_cast<void>(fixture.runtime.sample_managed_memory());     // the baseline of the delta below
    context.measure([&]() {
        fixture.runtime.dispatch_ui_events();
    });
    const scripting::managed_memory_delta managed = fixture.runtime.sample_managed_memory();
    if (!source.delivered_all()) {
        context.fail("a measured dispatch did not run the handler of every record of the batch");
    } else if (managed.allocatedBytes != 0) {
        context.fail("the measured dispatches allocated on the managed heap");
    }
}
