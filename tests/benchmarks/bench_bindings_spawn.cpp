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
// Three more scenarios time what a bullet-style game does each frame through the bindings (code sweep F042,
// F349): 10,000 entity_create calls with a name, the scene's apply_hierarchy_changes, entity_destroy of every one
// of them and apply_hierarchy_changes again. A named script entity is a scene root (F042), so the root list grows
// and shrinks by 10,000 per iteration; the phases "create" and "destroy" report the two halves:
// - bindings.entity_create_named_10k: outside a query scope (scene::set_name names each entity at once),
//   destroyed oldest first;
// - bindings.entity_create_named_10k_in_scope: inside a query scope, so each name reaches the entity at the
//   scope's flush, through the deferred buffer, and the scene's observers list it; destroyed oldest first;
// - bindings.entity_create_named_10k_shuffled: the first, destroyed in one shuffled order (the run's seed), as
//   bullets die when they hit something rather than in spawn order: removals from the middle of the root list.

#include "conjure/bench/benchmark.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/clock.h"
#include "conjure/core/random.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/assets/asset_importer.h"
    #include "conjure/assets/cooked_blob.h"
    #include "conjure/audio/clip_asset.h"
    #include "conjure/core/json/document.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "engine/subsystems/audio_components.h"
    #include "engine/subsystems/script_asset_holds.h"
#endif

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
    constexpr u32 NAMED_COUNT = 10000;
    constexpr std::string_view NAMED_ENTITY = "bullet";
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
            core::jobs::job_system assetJobs = {};              // inline jobs for the script asset scenario only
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
            /// entity_create of 'out.size()' entities, each named 'name'; false when one was refused.
            /// </summary>
            [[nodiscard]] bool create_named(std::string_view name, std::span<uint64_t> out) {
                conjure_native_api &api = runtime.native_api();
                bool created = true;
                for (uint64_t &id : out) {
                    id = api.entity_create(name.data(), static_cast<int32_t>(name.size()));
                    created = created && id != 0;
                }
                return created;
            }

            /// <summary>
            /// entity_destroy of every entity in 'created', in order; false when one was refused.
            /// </summary>
            [[nodiscard]] bool destroy_through_bindings(std::span<const uint64_t> created) {
                conjure_native_api &api = runtime.native_api();
                bool destroyed = true;
                for (const uint64_t id : created) {
                    destroyed = api.entity_destroy(id) == 1 && destroyed;
                }
                return destroyed;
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

namespace {

    /// <summary>
    /// The order run_named destroys its entities in.
    /// </summary>
    enum class bench_bindings_spawn_destroy_order : u8 {
        OLDEST_FIRST,
        SHUFFLED,       // one fixed permutation drawn from the run's seed
    };

    /// <summary>
    /// The named create and destroy scenarios: per iteration 10,000 named entity_create calls (when 'inScope', in
    /// one query scope that an UPDATE of the null host opens and closes), apply_hierarchy_changes, entity_destroy
    /// of each in 'order', and apply_hierarchy_changes.
    /// </summary>
    void run_named(bench_context &context, bool inScope, bench_bindings_spawn_destroy_order order) {
        spawn_fixture fixture = {};
        if (!fixture.initialise()) {
            context.fail(fixture.failure);
            return;
        }
        scene::scene &active = fixture.manager.active();
        const std::array<u32, 1> scoped = {fixture.registry.id_of<scene::local_transform>().value};
        conjure_native_api &api = fixture.runtime.native_api();
        std::vector<uint64_t> created(NAMED_COUNT);
        // The destroy order as positions into 'created' (a Fisher-Yates shuffle of the run's seed when SHUFFLED),
        // and the ids in that order, rebuilt before each destroy: both sized here, so the iteration allocates
        // nothing.
        std::vector<u32> destroyOrder(NAMED_COUNT);
        for (u32 index = 0; index < NAMED_COUNT; ++index) {
            destroyOrder[index] = index;
        }
        if (order == bench_bindings_spawn_destroy_order::SHUFFLED) {
            core::random::engine engine(context.seed());
            for (u32 index = NAMED_COUNT - 1; index > 0; --index) {
                std::swap(destroyOrder[index], destroyOrder[core::random::uniform(engine, 0u, index)]);
            }
        }
        std::vector<uint64_t> doomed(NAMED_COUNT);
        std::vector<f64> createSamples = {};
        std::vector<f64> destroySamples = {};
        createSamples.reserve(context.options().warmupIterations + context.options().measuredIterations);
        destroySamples.reserve(context.options().warmupIterations + context.options().measuredIterations);
        bool failed = false;
        if (inScope) {
            // A query scope needs a phase: the UPDATE of the null host opens it, creates and closes it, and the
            // flush at query_end places the entities with their names.
            fixture.host().set_phase_hook([&](scripting::script_phase, f32) {
                conjure_query_scope scope = {};
                const bool opened = api.query_begin(scoped.data(), 1, nullptr, 0, &scope) == 0;
                failed = failed || !opened || !fixture.create_named(NAMED_ENTITY, created);
                api.query_end(scope.scope_id);
            });
        }
        context.set_items(NAMED_COUNT);
        context.measure([&]() {
            const u64 start = core::ticks_now();
            if (inScope) {
                fixture.runtime.run_phase(scripting::script_phase::UPDATE, STEP_SECONDS);
            } else {
                failed = failed || !fixture.create_named(NAMED_ENTITY, created);
            }
            active.apply_hierarchy_changes();
            for (u32 index = 0; index < NAMED_COUNT; ++index) {
                doomed[index] = created[destroyOrder[index]];
            }
            const u64 middle = core::ticks_now();
            failed = failed || !fixture.destroy_through_bindings(doomed);
            active.apply_hierarchy_changes();
            const u64 end = core::ticks_now();
            createSamples.push_back(core::ticks_to_seconds(middle - start) * 1000.0);
            destroySamples.push_back(core::ticks_to_seconds(end - middle) * 1000.0);
        });
        fixture.host().set_phase_hook({});
        if (failed) {
            context.fail("entity_create or entity_destroy refused an entity");
        }
        context.add_phase("create", createSamples);
        context.add_phase("destroy", destroySamples);
    }
}

CONJURE_BENCHMARK(bindings.entity_create_named_10k) {
    run_named(context, false, bench_bindings_spawn_destroy_order::OLDEST_FIRST);
}

CONJURE_BENCHMARK(bindings.entity_create_named_10k_in_scope) {
    run_named(context, true, bench_bindings_spawn_destroy_order::OLDEST_FIRST);
}

CONJURE_BENCHMARK(bindings.entity_create_named_10k_shuffled) {
    run_named(context, false, bench_bindings_spawn_destroy_order::SHUFFLED);
}

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

// One frame of the script asset lifecycle. Keep the population steady by retiring the previous
// frame's bullets. A volume write should not by itself cause a scan of the other 4,999 scripts.
CONJURE_BENCHMARK(bindings.script_assets_5k) {
    constexpr u32 SCRIPTS = 5000;
    constexpr u32 HOLDERS = 50;
    constexpr u32 BULLETS = 20;
    spawn_fixture fixture = {};
    assets::importer_registry importers = {};
    if (!fixture.registry.register_component<audio::audio_source>().has_value() ||
        !fixture.assetJobs.start({}).has_value() ||
        !audio::register_asset_types(fixture.assets.types(), importers).has_value() || !fixture.initialise()) {
        context.fail("the script asset fixture could not start");
        return;
    }
    engine::script_asset_holds holds = {};
    auto &runtime = fixture.runtime;
    holds.attach(fixture.assets, nullptr, runtime);
    const core::uuid clip(8, 1);
    audio::clip_blob_header pcm = {};
    pcm.channels = 1;
    pcm.storage = static_cast<u8>(audio::clip_storage::PCM);
    pcm.encoding = static_cast<u8>(audio::clip_encoding::WAV);
    pcm.sampleRate = 48000;
    pcm.frameCount = 1;
    pcm.dataBytes = sizeof(f32);
    const auto bytes = std::as_bytes(std::span(&pcm, 1));
    std::vector<std::byte> payload(sizeof(pcm) + sizeof(f32));
    std::ranges::copy(bytes, payload.begin());
    const assets::cooked_blob_header header = {
      .type = assets::asset_type_traits<audio::audio_clip>::id(),
      .typeVersion = 1,
      .importerVersion = 1,
      .id = clip,
    };
    auto source = std::make_unique<assets::memory_asset_source>();
    source->add(assets::make_cooked_blob(header, {}, std::move(payload)));
    fixture.assets.add_source(std::move(source));
    scripting::script_class_info bullet = {};
    bullet.fullName = "Bench.Bullet";
    bullet.hash = scripting::script_name_hash(bullet.fullName);
    scripting::script_class_info holder = {};
    holder.fullName = "Bench.Holder";
    holder.hash = scripting::script_name_hash(holder.fullName);
    const auto fields = core::json::object({{"Sound", clip.to_string()}});
    holder.fields.push_back({
      .hash = scripting::script_name_hash("Sound"),
      .name = "Sound",
      .kind = scripting::script_field_kind::ASSET,
      .defaultValue = core::json::document::from_value(fields.root()["Sound"]),
      .meta = core::json::object({{"assetType", "conjure.audio.clip"}}),
    });
    bullet.fields = holder.fields;
    fixture.host().add_fake_class(bullet);
    fixture.host().add_fake_class(holder);
    if (!runtime.load_game_assembly({}).has_value()) {
        context.fail("the script asset classes were refused");
        return;
    }
    constexpr u32 TRACKED = 3000;
    std::array<ecs::entity, TRACKED> emitters = {};
    ecs::entity speaker = {};
    for (u32 index = 0; index < SCRIPTS; ++index) {
        const auto entity = fixture.world.create_entity();
        const u64 type = index < HOLDERS ? holder.hash : bullet.hash;
        if (!entity.has_value() || !runtime.add_script(entity.value(), type, {}).is_valid()) {
            context.fail("could not install the 5000 scripts");
            return;
        }
        if (index < TRACKED) {
            emitters[index] = entity.value();
        }
        speaker = entity.value();
    }
    runtime.flush_pending();
    audio::audio_source volume = {};
    volume.clip = assets::asset_ref<audio::audio_clip>(clip, fixture.assets.find_slot(clip));
    if (fixture.assets.state_of(clip) != assets::asset_state::LOADED ||
        !fixture.world.add<audio::audio_source>(speaker, volume).has_value()) {
        context.fail("the speaker or clip is missing");
        return;
    }
    const auto speakerType = fixture.registry.id_of<audio::audio_source>();
    for (const auto owner : emitters) {
        if (!fixture.world.add<audio::audio_source>(owner, volume).has_value()) {
            context.fail("could not populate the tracked audio rows");
            return;
        }
        runtime.note_component_write(owner, speakerType);
    }
    runtime.note_component_write(speaker, speakerType);
    holds.update();
    const spawn_values values = {};
    const auto components = components_of(fixture, values, fourth::NONE);
    std::array<uint64_t, BULLETS> created = {};
    bool failed = false;
    context.set_items(SCRIPTS);
    context.measure([&]() {
        volume.volume = volume.volume == 1.0f ? 0.5f : 1.0f;
        if (runtime.native_api().component_set(speaker.to_u64(), speakerType.value, &volume) != 1 ||
            fixture.spawn(components, created) != static_cast<i32>(BULLETS)) {
            failed = true;
            return;
        }
        std::array<scripting::script_entry_id, BULLETS> scripts = {};
        for (usize index = 0; index < created.size(); ++index) {
            scripts[index] = runtime.add_script(ecs::entity::from_u64(created[index]), bullet.hash, {});
            if (!scripts[index].is_valid()) {
                failed = true;
            }
        }
        runtime.flush_pending();
        runtime.on_late_writes();
        const std::array<u64, 1> fieldsWritten = {bullet.fields.front().hash};
        const std::array<conjure_uuid, 1> references = {{{8, 1}}};
        for (const auto id : scripts) {
            const auto *entry = runtime.entry(id);
            if (entry == nullptr || !runtime.update_asset_fields(entry->managedSlot, fieldsWritten, references)) {
                failed = true;
            }
        }
        holds.update();
        if (!fixture.destroy(created)) {
            failed = true;
        }
    });
    if (failed) {
        context.fail("a scripted spawn, volume write or retirement failed");
    }
}

#endif
