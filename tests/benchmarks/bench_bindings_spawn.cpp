// Batch spawn scenarios (wave 3 GAP-CSHARP 2.3 and 6): entity_spawn of 1,000 bare entities with three components,
// LocalTransform among them, through the filled native table over a null-host script runtime, a scene manager and
// an asset manager over a memory source. One iteration is the spawn and the destruction of its entities, so every
// iteration starts from the same world; the "spawn" phase reports the entity_spawn call alone (the design budget
// is 150 us outside a scope and 300 us with the scope's flush). The harness has no untimed step, so
// thresholds.json gates each iteration outside a scope at the spawn budget plus the measured destruction: a
// regression of the spawn itself trips it. The scenario in a scope allocates nothing; its time budget is the one
// the owner accepted on 2026-11-30, about 550 us for the spawn and its flush instead of the design's 300 us,
// because the deferred flush moves every spawned entity twice: its placement, then the move when the scene's
// observer adds the transform companions. thresholds.json gates it at that budget plus the measured destruction.
// The null host records nothing (set_recording), so its call recorder adds no allocation the engine does not make.
// The four scenarios:
// - bindings.entity_spawn_1k: outside a query scope (one ecs placement with the values);
// - bindings.entity_spawn_1k_in_scope: inside a query scope, through the deferred buffer and the flush at
//   query_end (the phase covers query_begin, the spawn and query_end);
// - bindings.entity_spawn_1k_plain_fourth: the first with a fourth, broadcast component of the size and
//   alignment of the asset one but without an asset reference, the baseline of the next one;
// - bindings.entity_spawn_1k_asset_ref: the first with a fourth, broadcast component holding an asset reference,
//   staged and bound before the create. Its "spawn" phase minus the baseline's is the staging and bind cost the
//   design budgets at 5 us.

#include "conjure/bench/benchmark.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/clock.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::bench;

namespace bench_spawn {

    struct velocity {
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 z = 0.0f;
    };

    struct health {
        i32 value = 100;
        i32 maximum = 100;
    };

    /// <summary>
    /// A sprite-like component: an asset reference the spawn binds, and a tint.
    /// </summary>
    struct textured {
        assets::asset_ref<assets::binary_asset> texture = {};
        f32 tint = 1.0f;
        u32 frame = 0;
    };

    /// <summary>
    /// textured without the asset reference: the same size and alignment, so the spawn copies as many bytes
    /// but stages and binds nothing.
    /// </summary>
    struct untextured {
        core::uuid texture = {};
        u64 slot = 0;
        f32 tint = 1.0f;
        u32 frame = 0;
    };

    static_assert(sizeof(untextured) == sizeof(textured));
    static_assert(alignof(untextured) == alignof(textured));
}

CONJURE_REFLECT_STRUCT(bench_spawn::velocity, "bench.spawn.velocity",
    CONJURE_FIELD(x),
    CONJURE_FIELD(y),
    CONJURE_FIELD(z));
CONJURE_REFLECT_STRUCT(bench_spawn::health, "bench.spawn.health", CONJURE_FIELD(value), CONJURE_FIELD(maximum));
CONJURE_REFLECT_STRUCT(bench_spawn::textured, "bench.spawn.textured",
    CONJURE_FIELD(texture),
    CONJURE_FIELD(tint),
    CONJURE_FIELD(frame));
CONJURE_REFLECT_STRUCT(bench_spawn::untextured, "bench.spawn.untextured",
    CONJURE_FIELD(texture),
    CONJURE_FIELD(slot),
    CONJURE_FIELD(tint),
    CONJURE_FIELD(frame));

CONJURE_COMPONENT(bench_spawn::velocity, "bench.spawn.velocity");
CONJURE_COMPONENT(bench_spawn::health, "bench.spawn.health");
CONJURE_COMPONENT(bench_spawn::textured, "bench.spawn.textured");
CONJURE_COMPONENT(bench_spawn::untextured, "bench.spawn.untextured");

namespace {

    constexpr u32 SPAWN_COUNT = 1000;
    constexpr f32 STEP_SECONDS = 1.0f / 60.0f;

    /// <summary>
    /// Registry, world, an asset manager over a memory source, the scene manager and a null-host script runtime in
    /// PLAY mode whose native table the bindings filled: what entity_spawn needs. The runtime is declared after
    /// the world so it detaches first.
    /// </summary>
    class spawn_fixture {
        public:
            ecs::component_registry registry = {};
            ecs::world world;                                   // no default: built on the registry
            core::jobs::job_system assetJobs = {};              // never started: nothing loads asynchronously here
            assets::asset_manager assets;                       // no default: built from a desc
            scene::scene_manager manager;                       // no default: bound to world and assets
            scripting::script_runtime runtime;                  // no default: built on the host
            std::string failure = {};

        public:
            spawn_fixture() :
                world((register_all(registry), registry)),
                assets(make_asset_desc()),
                manager(world, assets),
                runtime(scripting::create_script_host(scripting::script_backend::NULL_HOST)) {}

            ~spawn_fixture() {
                bindings::clear_active_context();
                runtime.shutdown();
                runtime.attach_world(nullptr);
            }

            spawn_fixture(const spawn_fixture &) = delete;
            spawn_fixture &operator=(const spawn_fixture &) = delete;

        public:
            /// <summary>
            /// Fills the native table and starts the runtime; false with 'failure' set otherwise.
            /// </summary>
            [[nodiscard]] bool initialise() {
                runtime.attach_registry(&registry);
                runtime.attach_world(&world);
                bindings::binding_context context = {};
                context.world = &world;
                context.components = &registry;
                context.scenes = &manager;
                context.assets = &assets;
                context.scripting = &runtime;
                const core::result<void> filled = bindings::fill_native_table(runtime.native_api(), context);
                if (!filled.has_value()) {
                    failure = "the bindings could not fill the native table";
                    return false;
                }
                scripting::script_runtime_config config = {};
                config.host.backend = scripting::script_backend::NULL_HOST;
                const core::result<void> started = runtime.initialise(config);
                if (!started.has_value()) {
                    failure = "the null-host script runtime did not start";
                    return false;
                }
                runtime.set_mode(scripting::script_mode::PLAY);
                // The null host's call recorder grows with every run_phase: an allocation the engine does not make.
                host().set_recording(false);
                return true;
            }

            /// <summary>
            /// entity_spawn of 'out.size()' bare entities with 'components'.
            /// </summary>
            [[nodiscard]] int32_t spawn(std::span<const conjure_spawn_component> components, std::span<uint64_t> out) {
                conjure_spawn_desc desc = {};
                desc.components = components.data();
                desc.component_count = static_cast<int32_t>(components.size());
                desc.count = static_cast<int32_t>(out.size());
                return runtime.native_api().entity_spawn(&desc, out.data());
            }

            /// <summary>
            /// Destroys every entity a spawn created; false when one was not alive.
            /// </summary>
            [[nodiscard]] bool destroy(std::span<const uint64_t> created) {
                bool destroyed = true;
                for (const uint64_t id : created) {
                    destroyed = world.destroy_entity(ecs::entity::from_u64(id)).has_value() && destroyed;
                }
                return destroyed;
            }

            [[nodiscard]] scripting::null_script_host &host() noexcept {
                return static_cast<scripting::null_script_host &>(runtime.host());
            }

        private:
            static void register_all(ecs::component_registry &target) {
                CONJURE_UNUSED(scene::register_components(target));
                CONJURE_UNUSED(scripting::register_script_component(target));
                CONJURE_UNUSED(target.register_component<bench_spawn::velocity>());
                CONJURE_UNUSED(target.register_component<bench_spawn::health>());
                CONJURE_UNUSED(target.register_component<bench_spawn::textured>());
                CONJURE_UNUSED(target.register_component<bench_spawn::untextured>());
            }

            [[nodiscard]] assets::asset_manager_desc make_asset_desc() {
                assets::asset_manager_desc desc = {};
                desc.jobs = &assetJobs;
                desc.source = std::make_unique<assets::memory_asset_source>();
                return desc;
            }
    };

    /// <summary>
    /// The values of one request: strided transforms and velocities, a broadcast health and a broadcast textured
    /// (or untextured) value whose uuid is fixed.
    /// </summary>
    struct spawn_values {
        std::vector<scene::local_transform> transforms = std::vector<scene::local_transform>(SPAWN_COUNT);
        std::vector<bench_spawn::velocity> velocities = std::vector<bench_spawn::velocity>(SPAWN_COUNT);
        bench_spawn::health health = {7, 100};
        bench_spawn::textured skin = {};
        bench_spawn::untextured plain = {};

        spawn_values() {
            for (u32 index = 0; index < SPAWN_COUNT; ++index) {
                transforms[index].position = math::vec3(static_cast<f32>(index), 1.0f, 0.0f);
                velocities[index] = bench_spawn::velocity{0.0f, 1.0f, static_cast<f32>(index)};
            }
            skin.texture = assets::asset_ref<assets::binary_asset>(core::uuid(0xB0B0000000000001ull, 0x51u));
            plain.texture = core::uuid(0xB0B0000000000001ull, 0x51u);
        }
    };

    /// <summary>
    /// The fourth component of a request, if any.
    /// </summary>
    enum class fourth : u8 {
        NONE,
        PLAIN,          // untextured: copied, nothing staged
        ASSET_REF       // textured: staged and bound
    };

    /// <summary>
    /// The component list of a request: LocalTransform, velocity and health, plus the fourth one.
    /// </summary>
    [[nodiscard]] std::vector<conjure_spawn_component> components_of(
      const spawn_fixture &fixture,
      const spawn_values &values,
      fourth extra
    ) {
        std::vector<conjure_spawn_component> components = {
            conjure_spawn_component{fixture.registry.id_of<scene::local_transform>().value,
              static_cast<uint32_t>(sizeof(scene::local_transform)), values.transforms.data()},
            conjure_spawn_component{fixture.registry.id_of<bench_spawn::velocity>().value,
              static_cast<uint32_t>(sizeof(bench_spawn::velocity)), values.velocities.data()},
            conjure_spawn_component{fixture.registry.id_of<bench_spawn::health>().value, 0, &values.health},
        };
        if (extra == fourth::ASSET_REF) {
            components.push_back(
              conjure_spawn_component{fixture.registry.id_of<bench_spawn::textured>().value, 0, &values.skin}
            );
        } else if (extra == fourth::PLAIN) {
            components.push_back(
              conjure_spawn_component{fixture.registry.id_of<bench_spawn::untextured>().value, 0, &values.plain}
            );
        }
        return components;
    }

    /// <summary>
    /// The scenarios outside a scope: spawn, then destroy, per iteration; the spawn alone is the "spawn" phase.
    /// </summary>
    void run_outside_scope(bench_context &context, fourth extra) {
        spawn_fixture fixture = {};
        if (!fixture.initialise()) {
            context.fail(fixture.failure);
            return;
        }
        const spawn_values values = {};
        const std::vector<conjure_spawn_component> components = components_of(fixture, values, extra);
        std::vector<uint64_t> created(SPAWN_COUNT);
        std::vector<f64> spawnSamples = {};
        spawnSamples.reserve(context.options().warmupIterations + context.options().measuredIterations);
        bool failed = false;
        context.set_items(SPAWN_COUNT);
        context.measure([&]() {
            const u64 start = core::ticks_now();
            const int32_t spawned = fixture.spawn(components, created);
            spawnSamples.push_back(core::ticks_to_seconds(core::ticks_now() - start) * 1000.0);
            const bool destroyed = fixture.destroy(created);
            failed = failed || spawned != static_cast<int32_t>(SPAWN_COUNT) || !destroyed;
        });
        if (failed) {
            context.fail("entity_spawn refused the request or created entities that were not alive");
        }
        context.add_phase("spawn", spawnSamples);
    }
}

CONJURE_BENCHMARK(bindings.entity_spawn_1k) {
    run_outside_scope(context, fourth::NONE);
}

CONJURE_BENCHMARK(bindings.entity_spawn_1k_plain_fourth) {
    run_outside_scope(context, fourth::PLAIN);
}

CONJURE_BENCHMARK(bindings.entity_spawn_1k_asset_ref) {
    run_outside_scope(context, fourth::ASSET_REF);
}

CONJURE_BENCHMARK(bindings.entity_spawn_1k_in_scope) {
    spawn_fixture fixture = {};
    if (!fixture.initialise()) {
        context.fail(fixture.failure);
        return;
    }
    const spawn_values values = {};
    const std::vector<conjure_spawn_component> components = components_of(fixture, values, fourth::NONE);
    const std::array<u32, 1> scoped = {fixture.registry.id_of<scene::local_transform>().value};
    conjure_native_api &api = fixture.runtime.native_api();
    std::vector<uint64_t> created(SPAWN_COUNT);
    std::vector<f64> spawnSamples = {};
    spawnSamples.reserve(context.options().warmupIterations + context.options().measuredIterations);
    bool failed = false;
    // One UPDATE of the null host opens the scope, spawns and closes it: the flush at query_end places the
    // entities with their values.
    fixture.host().set_phase_hook([&](scripting::script_phase, f32) {
        const u64 start = core::ticks_now();
        conjure_query_scope scope = {};
        const bool opened = api.query_begin(scoped.data(), 1, nullptr, 0, &scope) == 0;
        const int32_t spawned = fixture.spawn(components, created);
        api.query_end(scope.scope_id);
        spawnSamples.push_back(core::ticks_to_seconds(core::ticks_now() - start) * 1000.0);
        failed = failed || !opened || spawned != static_cast<int32_t>(SPAWN_COUNT);
    });
    context.set_items(SPAWN_COUNT);
    context.measure([&]() {
        fixture.runtime.run_phase(scripting::script_phase::UPDATE, STEP_SECONDS);
        const bool destroyed = fixture.destroy(created);
        failed = failed || !destroyed;
    });
    fixture.host().set_phase_hook({});
    if (failed) {
        context.fail("entity_spawn refused the request in the scope or created entities that were not alive");
    }
    context.add_phase("spawn", spawnSamples);
}
