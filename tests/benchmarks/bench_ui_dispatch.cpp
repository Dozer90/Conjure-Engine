// The game UI's event delivery to C# (docs/design/19_ui_system.md 8.5, 22.1) on the real CLR: one frame's 1,000
// deliveries handed to managed in the one batched dispatch_ui_events call scripting.ui_dispatch makes. The source
// refills one preallocated batch each iteration, so the measured loop allocates nothing on the native side. Skips
// (exit 77 under CTest) when the managed SDK was not built or no .NET runtime is installed.

#include "bench_support.h"

#include "conjure/bench/benchmark.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"

#include <algorithm>
#include <cstring>
#include <span>
#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::bench;
using namespace conjure::bench::support;

namespace {

    constexpr u32 UI_DISPATCH_EVENTS = 1000;
    constexpr u32 UI_DISPATCH_PAYLOAD_BYTES = 4;        // one f32 value per delivery

    /// <summary>
    /// One frame's deliveries, rewritten to PENDING before every take: managed writes each record's status.
    /// </summary>
    class ui_dispatch_source final : public scripting::ui_event_source {
        public:
            std::vector<conjure_ui_event_record> records = {};
            std::vector<u8> payload = {};
            i32 lastResult = 0;
            u32 lastAnswered = 0;

        public:
            explicit ui_dispatch_source(u32 count) :
                records(count),
                payload(static_cast<usize>(count) * UI_DISPATCH_PAYLOAD_BYTES) {
                for (u32 index = 0; index < count; ++index) {
                    conjure_ui_event_record &record = records[index];
                    record = {};
                    record.instance = 1;
                    record.context = 1;
                    record.member = index % 16;
                    record.subscription = index;
                    record.subscription_generation = 1;
                    record.payload_offset = index * UI_DISPATCH_PAYLOAD_BYTES;
                    record.payload_size = UI_DISPATCH_PAYLOAD_BYTES;
                    record.method = static_cast<u8>(conjure_ui_change_method::DIRECT);
                    const f32 value = static_cast<f32>(index);
                    std::memcpy(payload.data() + record.payload_offset, &value, sizeof(value));
                }
            }

        public:
            /// <summary>
            /// True when the last dispatch handed back the whole batch with no record still PENDING.
            /// </summary>
            [[nodiscard]] bool answered_all() const {
                return lastResult >= 0 && lastAnswered == records.size() &&
                       std::ranges::none_of(records, [](const conjure_ui_event_record &record) {
                           return record.status == static_cast<u8>(conjure_ui_event_status::PENDING);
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
    /// Registry, world and a script_runtime over the real CLR with Conjure.TestScripts v1 loaded in PLAY mode. The
    /// runtime is declared after the world so it detaches first.
    /// </summary>
    class ui_dispatch_fixture {
        public:
            ecs::component_registry registry = {};
            ecs::world world;                       // no default: built on the registry
            scripting::script_runtime runtime;      // no default: built on the host
            std::string failure = {};

        public:
            ui_dispatch_fixture() :
                world((register_all(registry), registry)),
                runtime(scripting::create_script_host(scripting::script_backend::DOTNET)) {}

            ~ui_dispatch_fixture() {
                runtime.set_ui_event_source(nullptr);
                runtime.shutdown();
            }

            ui_dispatch_fixture(const ui_dispatch_fixture &) = delete;
            ui_dispatch_fixture &operator=(const ui_dispatch_fixture &) = delete;

        public:
            static void register_all(ecs::component_registry &target) {
                CONJURE_UNUSED(scripting::register_script_component(target));
            }

            /// <summary>
            /// Starts the CLR and loads the test scripts; 'failure' names the problem when false.
            /// </summary>
            [[nodiscard]] bool initialise() {
                runtime.attach_registry(&registry);
                runtime.attach_world(&world);
                scripting::script_runtime_config config = {};
                config.host.backend = scripting::script_backend::DOTNET;
                config.host.managedDirectory = managed_directory();
                config.gameAssemblyPath = test_scripts_assembly();
                config.initialMode = scripting::script_mode::PLAY;
                const core::result<void> initialised = runtime.initialise(config);
                if (!initialised.has_value()) {
                    failure = "script runtime: " + initialised.get_error().to_string();
                    return false;
                }
                if (runtime.status() != scripting::script_host_status::READY) {
                    failure = "script runtime is not READY after initialisation";
                    return false;
                }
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
    ui_dispatch_source source(UI_DISPATCH_EVENTS);
    ui_dispatch_fixture fixture = {};
    if (!fixture.initialise()) {
        context.skip(fixture.failure);
        return;
    }
    fixture.runtime.set_ui_event_source(&source);

    // One untimed dispatch proves the batch reaches managed and every record comes back with a status.
    fixture.runtime.dispatch_ui_events();
    if (!source.answered_all()) {
        context.fail("the managed dispatch did not answer every record of the batch");
        return;
    }

    context.set_items(UI_DISPATCH_EVENTS);
    context.measure([&]() {
        fixture.runtime.dispatch_ui_events();
    });
    if (!source.answered_all()) {
        context.fail("a measured dispatch did not answer every record of the batch");
    }
}
