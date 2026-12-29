// Physics scenarios (docs/design/08_testing.md 7.1, 14_physics.md 10): one fixed step over 10,000
// dynamic boxes resting awake on a plane, the same over 10,000 sleeping boxes after 600 settle steps, the
// same again with 1,000 static triggers over the sleeping boxes (each an active body to Jolt, 14_physics.md
// P21), the Jolt -> transform sync of 10,000 awake bodies as the engine's FIXED_END phase runs it (the PARALLEL
// physics.pull_transforms over chunks, then physics.contact_events) and one fixed step over 2,000
// settling boxes stacked two high. Two more rows cover calm stacks and simultaneous sleep (#361).
// Four 1,000-body rows isolate the cost of world hinges against the same field without joints.
// Two rows of 1,000 loads on 100 moving decks do the same for the Moving Platform component.
// The step scenarios run the pipeline physics.push_transforms /
// physics.step / physics.pull_transforms / physics.contact_events inline: push, step, pull, collect.

#include "conjure/bench/benchmark.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/physics/physics_settings.h"
#include "conjure/physics/physics_world.h"
#include "conjure/physics/register.h"
#include "conjure/scene/components.h"
#include "conjure/scene/register.h"

#include <cmath>
#include <memory>
#include <utility>
#include <span>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::bench;

namespace {

    constexpr f32 STEP_SECONDS = 1.0f / 60.0f;
    constexpr f32 GRID_SPACING = 2.0f;
    constexpr f32 GROUND_HALF_EXTENT = 400.0f;
    constexpr u32 SETTLE_STEPS = 600;
    constexpr u32 SETTLING_BOX_COUNT = 2000;
    constexpr u32 TRIGGER_COLUMNS_X = 5;        // a trigger volume covers 5 x 2 grid columns: ten boxes
    constexpr u32 TRIGGER_COLUMNS_Z = 2;

    /// <summary>
    /// Registry (scene + physics components), world and an attached physics world.
    /// </summary>
    class physics_fixture {
        public:
            ecs::component_registry registry = {};
            ecs::world world;                   // no default: built on the registry
            physics::physics_world physics;     // no default: built from settings and jobs

        public:
            physics_fixture(core::jobs::job_system &jobs, const physics::physics_settings &settings) :
                world((register_all(registry), registry)),
                physics(settings, jobs) {
                CONJURE_UNUSED(physics.attach(world));
            }

            ~physics_fixture() {
                physics.detach();
            }

            physics_fixture(const physics_fixture &) = delete;
            physics_fixture &operator=(const physics_fixture &) = delete;

        public:
            static void register_all(ecs::component_registry &target) {
                CONJURE_UNUSED(scene::register_components(target));
                CONJURE_UNUSED(physics::register_components(target));
            }

            /// <summary>
            /// A box body at a position (pending until the next push). NULL_ENTITY when the world refused it.
            /// </summary>
            [[nodiscard]] ecs::entity spawn_box(
              const math::vec3 &position,
              physics::motion_type motion,
              const math::vec3 &halfExtents,
              physics::rigid_body_flags flags
            ) {
                const core::result<ecs::entity> created = world.create_entity();
                if (!created.has_value()) {
                    return ecs::NULL_ENTITY;
                }
                scene::local_transform where = {};
                where.position = position;
                physics::rigid_body body = {};
                body.motionType = motion;
                body.flags = flags;
                physics::box_collider collider = {};
                collider.halfExtents = halfExtents;
                const bool placed = world.add<scene::local_transform>(created.value(), where).has_value() &&
                  world.add<physics::rigid_body>(created.value(), body).has_value() &&
                  world.add<physics::box_collider>(created.value(), collider).has_value();
                return placed ? created.value() : ecs::NULL_ENTITY;
            }

            /// <summary>
            /// A static slab whose top face is y = 0, wide enough for every grid below.
            /// </summary>
            [[nodiscard]] ecs::entity spawn_ground() {
                return spawn_box(
                  math::vec3(0.0f, -0.5f, 0.0f),
                  physics::motion_type::STATIC,
                  math::vec3(GROUND_HALF_EXTENT, 0.5f, GROUND_HALF_EXTENT),
                  physics::rigid_body_flags::NONE
                );
            }

            /// <summary>
            /// 'count' unit boxes on a square grid, 'layers' high, starting at 'baseHeight'. Returns how
            /// many were created.
            /// </summary>
            [[nodiscard]] u32 spawn_grid(u32 count, u32 layers, f32 baseHeight, physics::rigid_body_flags flags) {
                const u32 columns = count / layers;
                const u32 side = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(columns))));
                const f32 origin = -static_cast<f32>(side - 1) * GRID_SPACING * 0.5f;
                u32 created = 0;
                for (u32 index = 0; index < count; ++index) {
                    const u32 column = index / layers;
                    const u32 layer = index % layers;
                    const f32 x = origin + static_cast<f32>(column % side) * GRID_SPACING;
                    const f32 z = origin + static_cast<f32>(column / side) * GRID_SPACING;
                    const f32 y = baseHeight + static_cast<f32>(layer) * 1.0f;
                    const ecs::entity box = spawn_box(
                      math::vec3(x, y, z),
                      physics::motion_type::DYNAMIC,
                      math::vec3(0.5f),
                      flags
                    );
                    if (box != ecs::NULL_ENTITY) {
                        ++created;
                    }
                }
                return created;
            }

            /// <summary>
            /// Static trigger volumes over the single-layer grid of 'count' boxes that spawn_grid builds, one
            /// per block of TRIGGER_COLUMNS_X x TRIGGER_COLUMNS_Z columns, each holding the boxes of its block
            /// and touching no box of a neighbouring block. Returns how many were created; 'expected' is how
            /// many there should be.
            /// </summary>
            [[nodiscard]] u32 spawn_trigger_volumes(u32 count, u32 &expected) {
                const u32 side = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(count))));
                const u32 blocksX = (side + TRIGGER_COLUMNS_X - 1) / TRIGGER_COLUMNS_X;
                const u32 blocksZ = (side + TRIGGER_COLUMNS_Z - 1) / TRIGGER_COLUMNS_Z;
                const f32 origin = -static_cast<f32>(side - 1) * GRID_SPACING * 0.5f;
                // Box centres of one block span (columns - 1) spacings; a box adds its half extent of 0.5 m
                // and the volume 0.4 m more, which stays 0.6 m short of the next block's boxes.
                const math::vec3 halfExtents = math::vec3(
                  static_cast<f32>(TRIGGER_COLUMNS_X - 1) * GRID_SPACING * 0.5f + 0.9f,
                  1.0f,
                  static_cast<f32>(TRIGGER_COLUMNS_Z - 1) * GRID_SPACING * 0.5f + 0.9f
                );
                expected = blocksX * blocksZ;
                u32 created = 0;
                for (u32 block = 0; block < expected; ++block) {
                    const f32 x = origin + (static_cast<f32>((block % blocksX) * TRIGGER_COLUMNS_X) +
                                            static_cast<f32>(TRIGGER_COLUMNS_X - 1) * 0.5f) * GRID_SPACING;
                    const f32 z = origin + (static_cast<f32>((block / blocksX) * TRIGGER_COLUMNS_Z) +
                                            static_cast<f32>(TRIGGER_COLUMNS_Z - 1) * 0.5f) * GRID_SPACING;
                    const ecs::entity volume = spawn_box(
                      math::vec3(x, 1.0f, z),
                      physics::motion_type::STATIC,
                      halfExtents,
                      physics::rigid_body_flags::NONE
                    );
                    if (volume == ecs::NULL_ENTITY) {
                        continue;
                    }
                    physics::box_collider *collider = world.get<physics::box_collider>(volume);
                    if (collider != nullptr) {
                        collider->isTrigger = true;
                        ++created;
                    }
                }
                return created;
            }

            /// <summary>
            /// One fixed step: push, step, pull, collect.
            /// </summary>
            void run_step() {
                physics.push_transforms(STEP_SECONDS);
                physics.step(STEP_SECONDS);
                physics.pull_transforms();
                physics.collect_contact_events();
            }

            /// <summary>
            /// run_step() with the time of collect_contact_events() appended to 'collectMilliseconds', which
            /// the caller reserved so that a measured step does not grow it.
            /// </summary>
            void run_step_timing_collect(std::vector<f64> &collectMilliseconds) {
                physics.push_transforms(STEP_SECONDS);
                physics.step(STEP_SECONDS);
                physics.pull_transforms();
                const u64 start = core::ticks_now();
                physics.collect_contact_events();
                const u64 end = core::ticks_now();
                collectMilliseconds.push_back(core::ticks_to_seconds(end - start) * 1000.0);
            }

            void run_steps(u32 count) {
                for (u32 index = 0; index < count; ++index) {
                    run_step();
                }
            }
    };

    /// <summary>
    /// The engine's view of the physics systems: a scheduler over the fixture's world with the four systems
    /// of physics::register_systems, stages inline (so job_system::schedule's counter stays out of the
    /// allocation gate) and parallel chunks, which is how physics.pull_transforms fans out over the workers
    /// in engine::application (14_physics.md 3.7 PARALLEL). Every run of FIXED_END also collects the
    /// scheduler's per-system timings so the pull and the contact collection are reported apart.
    /// </summary>
    class physics_schedule {
        public:
            ecs::scheduler scheduler;                   // no default: bound to the world
            ecs::frame_info frame = {};
            std::vector<f64> pullMilliseconds = {};
            std::vector<f64> contactsMilliseconds = {};
            std::string failure = {};

        public:
            physics_schedule(physics_fixture &fixture, core::jobs::job_system &jobs) :
                scheduler(fixture.world, &jobs, make_scheduler_desc()) {
                const core::result<void> registered = physics::register_systems(scheduler, fixture.physics);
                if (!registered.has_value()) {
                    failure = "register_systems: " + registered.get_error().to_string();
                    return;
                }
                const core::result<void> finalised = scheduler.finalise();
                if (!finalised.has_value()) {
                    failure = "scheduler: " + finalised.get_error().to_string();
                    return;
                }
                frame.deltaTime = STEP_SECONDS;
                frame.fixedDeltaTime = STEP_SECONDS;
                frame.inFixedStep = true;
            }

            ~physics_schedule() {}

            physics_schedule(const physics_schedule &) = delete;
            physics_schedule &operator=(const physics_schedule &) = delete;

        public:
            [[nodiscard]] bool ready() const noexcept {
                return failure.empty();
            }

            /// <summary>
            /// Reserves the timing vectors so the measured runs never grow them.
            /// </summary>
            void reserve(u32 runs) {
                pullMilliseconds.reserve(pullMilliseconds.size() + runs);
                contactsMilliseconds.reserve(contactsMilliseconds.size() + runs);
            }

            /// <summary>
            /// One FIXED_END: physics.pull_transforms (PARALLEL) then physics.contact_events (MAIN_THREAD).
            /// </summary>
            void run_fixed_end() {
                ++frame.frameIndex;
                scheduler.run_phase(ecs::system_phase::FIXED_END, frame);
                for (const ecs::system_timing &timing : scheduler.last_timings(ecs::system_phase::FIXED_END)) {
                    const f64 milliseconds = static_cast<f64>(timing.microseconds) / 1000.0;
                    if (timing.name == physics::SYSTEM_PULL_TRANSFORMS) {
                        pullMilliseconds.push_back(milliseconds);
                    } else if (timing.name == physics::SYSTEM_CONTACT_EVENTS) {
                        contactsMilliseconds.push_back(milliseconds);
                    }
                }
            }

            /// <summary>
            /// The last 'count' entries of a timing vector.
            /// </summary>
            [[nodiscard]] static std::span<const f64> tail(const std::vector<f64> &samples, u32 count) noexcept {
                const usize keep = samples.size() < count ? samples.size() : count;
                return std::span<const f64>(samples).subspan(samples.size() - keep, keep);
            }

        private:
            [[nodiscard]] static ecs::scheduler_desc make_scheduler_desc() noexcept {
                ecs::scheduler_desc desc = {};
                desc.parallelSystems = false;
                desc.parallelChunks = true;
                return desc;
            }
    };

    /// <summary>
    /// Times 'count' calls of the serial pull_transforms() (no system_context: the single-threaded
    /// fallback) for the informational phase of physics.sync_10k.
    /// </summary>
    [[nodiscard]] std::vector<f64> time_serial_pull(physics_fixture &fixture, u32 count) {
        std::vector<f64> samples = {};
        samples.reserve(count);
        for (u32 index = 0; index < count; ++index) {
            const u64 start = core::ticks_now();
            fixture.physics.pull_transforms();
            const u64 end = core::ticks_now();
            samples.push_back(core::ticks_to_seconds(end - start) * 1000.0);
        }
        return samples;
    }

    /// <summary>
    /// Measures fixture.run_step() and reports the contact collection of the measured steps as the phase
    /// physics.contact_events: the step makes the contact records, so this is the collection at work, which
    /// physics.sync_10k (no step between its runs) never times.
    /// </summary>
    void measure_step_with_collect_phase(bench_context &context, physics_fixture &fixture) {
        const u32 measured = context.options().measuredIterations;
        std::vector<f64> collectMilliseconds = {};
        collectMilliseconds.reserve(context.options().warmupIterations + measured);
        context.measure([&]() {
            fixture.run_step_timing_collect(collectMilliseconds);
        });
        context.add_phase("physics.contact_events", physics_schedule::tail(collectMilliseconds, measured));
    }

    [[nodiscard]] physics::physics_settings bench_settings(bool allowSleeping) {
        physics::physics_settings settings = {};
        settings.allowSleeping = allowSleeping;
        settings.timeBeforeSleepSeconds = 0.3f;
        return settings;
    }

    /// <summary>
    /// 10,000 awake boxes resting on the plane: the state after they fell onto it, with sleeping off.
    /// </summary>
    [[nodiscard]] bool build_active_field(physics_fixture &fixture, u32 count) {
        if (fixture.spawn_ground() == ecs::NULL_ENTITY) {
            return false;
        }
        const u32 created = fixture.spawn_grid(count, 1, 0.75f, physics::rigid_body_flags::NONE);
        if (created != count) {
            return false;
        }
        // The quarter-metre drop lands within the first few steps; a short settle makes every measured
        // step a resting-contact step.
        fixture.run_steps(30);
        return fixture.physics.body_count() == count + 1;
    }

    // Both fields use zero gravity and separated boxes, so neither gains contacts or speed.
    // Report population and the first push separately from the steady-state pipeline.
    void measure_hinges(bench_context &context, bool asleep, bool connected) {
        constexpr u32 COUNT = 1000;
        auto settings = bench_settings(asleep);
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(context.jobs(), settings);
        const auto flags = asleep ? physics::rigid_body_flags::ALLOW_SLEEPING |
          physics::rigid_body_flags::START_ASLEEP : physics::rigid_body_flags::NONE;
        std::vector<ecs::entity> boxes = {};
        boxes.reserve(COUNT);
        const u64 start = core::ticks_now();
        for (u32 i = 0; i < COUNT; ++i) {
            const auto box = fixture.spawn_box(
              math::vec3(GRID_SPACING * static_cast<f32>(i % 40), 0.0f, GRID_SPACING * static_cast<f32>(i / 40)),
              physics::motion_type::DYNAMIC,
              math::vec3(0.5f),
              flags
            );
            if (box.is_null() || (connected && !fixture.world.add<physics::joint>(box, physics::joint{}).has_value())) {
                context.fail("could not create the hinge field");
                return;
            }
            boxes.push_back(box);
        }
        fixture.physics.push_transforms(STEP_SECONDS);
        const f64 setupMs = core::ticks_to_seconds(core::ticks_now() - start) * 1000.0;
        context.add_phase("physics.setup", std::span(&setupMs, 1));

        const auto valid = [&]() {
            const auto stats = fixture.physics.stats();
            if (stats.bodies != COUNT || stats.activeBodies != (asleep ? 0u : COUNT) || stats.contactEvents != 0 ||
              stats.updateErrors != 0 || stats.jobPoolGrowths != 0 || stats.tempAllocatorOverflows != 0) {
                return false;
            }
            for (const auto box : boxes) {
                if (fixture.physics.joint_pose(box).has_value() != connected) {
                    return false;
                }
            }
            return true;
        };
        fixture.run_steps(10);
        if (!valid()) {
            context.fail("invalid hinge field after warmup");
            return;
        }
        context.set_items(COUNT);
        context.measure([&]() {
            fixture.run_step();
        });
        if (!valid() || context.max_allocations_per_iteration() != 0) {
            context.fail("the hinge field changed or allocated in a measured step");
        }
    }

    // Time just the push. Run the rest of the fixed step between samples so the moving case
    // includes a fresh pull of every owner's transform and velocity before each measured call.
    void measure_child_push(bench_context &context, bool moving) {
        constexpr u32 COUNT = 1000;
        auto settings = bench_settings(true);
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(context.jobs(), settings);
        auto &world = fixture.world;
        const auto motion = moving ? physics::motion_type::DYNAMIC : physics::motion_type::KINEMATIC;
        std::vector<ecs::entity> owners = {};
        owners.reserve(COUNT);
        for (u32 i = 0; i < COUNT; ++i) {
            const math::vec3 position(4.0f * static_cast<f32>(i % 40), 0.0f, 4.0f * static_cast<f32>(i / 40));
            const auto owner = fixture.spawn_box(
              position, motion, math::vec3(0.5f), physics::rigid_body_flags::ALLOW_SLEEPING
            );
            if (owner.is_null()) {
                context.fail("could not create the child collider field");
                return;
            }
            owners.push_back(owner);
            if (moving) {
                auto *body = world.get<physics::rigid_body>(owner);
                body->linearVelocity.y = 1.0f;
                body->linearDamping = 0.0f;
            }
            for (u32 leg = 0; leg < 4; ++leg) {
                scene::local_transform local = {};
                local.position = math::vec3((leg & 1u) != 0 ? 0.8f : -0.8f, -0.7f, (leg & 2u) != 0 ? 0.8f : -0.8f);
                physics::box_collider box = {};
                box.halfExtents = math::vec3(0.2f);
                const auto part = world.create_entity();
                if (!part.has_value() || !world.add<scene::local_transform>(part.value(), local).has_value()
                  || !world.add<scene::parent>(part.value(), scene::parent{owner}).has_value()
                  || !world.add<physics::box_collider>(part.value(), box).has_value()) {
                    context.fail("could not create a child leg");
                    return;
                }
            }
        }
        fixture.run_steps(30);
        const auto valid = [&]() {
            const auto stats = fixture.physics.stats();
            if (stats.bodies != COUNT || stats.contactEvents != 0 || stats.updateErrors != 0
              || stats.bodiesWithoutShape != 0 || (moving && stats.activeBodies != COUNT)) {
                return false;
            }
            for (const auto owner : owners) {
                const auto pose = fixture.physics.body_pose(owner);
                if (!pose || (moving ? pose->position.y <= 0.0f : pose->position.y != 0.0f)) {
                    return false;
                }
                const math::ray ray = {pose->position + math::vec3(0.8f, 1.0f, 0.8f), math::vec3(0.0f, -1.0f, 0.0f)};
                const auto leg = fixture.physics.raycast(ray, 2.0f);
                if (!leg || leg->entity != owner || leg->part == owner) {
                    return false;
                }
            }
            return true;
        };
        if (!valid()) {
            context.fail("invalid child collider field after warmup");
            return;
        }
        context.set_items(COUNT);
        const u32 measured = context.options().measuredIterations;
        context.measure_fastest(
          measured,
          measured,
          [&]() { fixture.physics.push_transforms(STEP_SECONDS); },
          [&]() {
              fixture.physics.step(STEP_SECONDS);
              fixture.physics.pull_transforms();
              fixture.physics.collect_contact_events();
          }
        );
        if (!valid() || context.max_allocations_per_iteration() != 0) {
            context.fail("the child collider field changed or allocated during a measured push");
        }
    }

    // Ten frictionless riders on each deck, with a velocity change in every measured step. 'carried' gives the
    // decks their Moving Platform: the difference of the two rows is what the component costs.
    void measure_platforms(bench_context &context, bool carried) {
        constexpr u32 PLATFORMS = 100;
        constexpr u32 RIDERS = 10;
        // Jolt builds its broad phase tree anew in a step after bodies moved, with two arrays from the heap.
        constexpr u64 TREE_ALLOCATIONS = 2;
        physics_fixture fixture(context.jobs(), bench_settings(false));
        std::vector<ecs::entity> platforms = {};
        std::vector<ecs::entity> riders = {};
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        for (u32 i = 0; i < PLATFORMS; ++i) {
            const f32 x = 16.0f * static_cast<f32>(i % 10);
            const f32 z = 8.0f * static_cast<f32>(i / 10);
            const auto deck = fixture.spawn_box(
              math::vec3(x, -0.5f, z), physics::motion_type::KINEMATIC, math::vec3(6.0f, 0.5f, 3.0f),
              physics::rigid_body_flags::NONE
            );
            if (deck.is_null() || (carried && !fixture.world.add<physics::moving_platform>(deck).has_value())) {
                context.fail("could not create a platform");
                return;
            }
            platforms.push_back(deck);
            for (u32 j = 0; j < RIDERS; ++j) {
                const math::vec3 at(
                  x - 4.0f + 2.0f * static_cast<f32>(j % 5), 0.5f, z - 1.0f + 2.0f * static_cast<f32>(j / 5)
                );
                const auto box = fixture.spawn_box(
                  at, physics::motion_type::DYNAMIC, math::vec3(0.5f), physics::rigid_body_flags::NONE
                );
                if (box.is_null() || !fixture.world.add<physics::physics_material>(box, ice).has_value()) {
                    context.fail("could not create a platform load");
                    return;
                }
                riders.push_back(box);
            }
        }
        f32 speed = -2.0f;
        bool accepted = true;
        auto move = [&]() {
            speed = -speed;
            for (const auto deck : platforms) {
                if (!fixture.physics.set_linear_velocity(deck, math::vec3(speed, 0.0f, 0.0f)).has_value()) {
                    accepted = false;
                }
            }
            fixture.run_step();
        };
        fixture.run_steps(10);
        move();
        move();
        context.set_items(PLATFORMS * RIDERS);
        context.measure(move);
        const auto stats = fixture.physics.stats();
        if (!accepted || stats.bodies != PLATFORMS * (1 + RIDERS) || stats.droppedCommands != 0 ||
          stats.droppedContactEvents != 0 || stats.updateErrors != 0 ||
          context.max_allocations_per_iteration() > TREE_ALLOCATIONS) {
            context.fail("the platform field lost a body, command, or contact, or allocated during a measured step");
            return;
        }
        for (const auto rider : riders) {
            const auto *body = fixture.world.get<const physics::rigid_body>(rider);
            if (body == nullptr || std::abs(body->linearVelocity.x - (carried ? speed : 0.0f)) > 0.01f) {
                context.fail("a rider did not reverse with its platform, or moved on one that carries nothing");
                return;
            }
        }
    }

    // Time the step in the middle of a passage. Reset and approach between samples so a
    // long benchmark cannot quietly turn into a measurement of empty space above the grid.
    void measure_sleeping_shelves(bench_context &context, bool enabled) {
        physics_fixture fixture(context.jobs(), bench_settings(true));
        for (u32 index = 0; index < 500; ++index) {
            const f32 x = static_cast<f32>(index % 25) * 4.0f;
            const f32 z = static_cast<f32>(index / 25) * 4.0f;
            const auto shelf = fixture.spawn_box(
              {x, -0.1f, z}, physics::motion_type::STATIC, {1.0f, 0.1f, 1.0f}, physics::rigid_body_flags::NONE
            );
            const auto load = fixture.spawn_box(
              {x, 0.51f, z}, physics::motion_type::DYNAMIC, math::vec3(0.5f), physics::rigid_body_flags::ALLOW_SLEEPING
            );
            if (load.is_null() || shelf.is_null()) {
                context.fail("could not create the shelf and load");
                return;
            }
            if (enabled) {
                fixture.world.get<physics::box_collider>(shelf)->oneWay = physics::one_way_face::UP;
            }
        }
        fixture.run_steps(120);
        if (fixture.physics.body_count() != 1000 || fixture.physics.active_body_count() != 0) {
            context.fail("the loads did not settle on the shelves");
            return;
        }
        context.set_items(500);
        context.measure([&]() { fixture.run_step(); });
    }

    // Crates kept awake on an ordinary floor, with a single platform outside their reach. What it costs the
    // world to have one platform at all.
    void measure_crates_beside_platform(bench_context &context, bool enabled) {
        constexpr u32 COUNT = 1000;
        physics_fixture fixture(context.jobs(), bench_settings(false));
        const auto floor = fixture.spawn_ground();
        const auto platform = fixture.spawn_box(
          {0.0f, 20.0f, 0.0f}, physics::motion_type::STATIC, {2.0f, 0.1f, 2.0f}, physics::rigid_body_flags::NONE
        );
        if (floor.is_null() || platform.is_null()
          || fixture.spawn_grid(COUNT, 1, 0.5f, physics::rigid_body_flags::NONE) != COUNT) {
            context.fail("could not create the crates and the platform");
            return;
        }
        if (enabled) {
            fixture.world.get<physics::box_collider>(platform)->oneWay = physics::one_way_face::UP;
        }
        fixture.run_steps(60);
        context.set_items(COUNT);
        context.measure([&]() { fixture.run_step(); });
        const auto stats = fixture.physics.stats();
        if (stats.activeBodies != COUNT || stats.updateErrors != 0 || context.max_allocations_per_iteration() != 0) {
            context.fail("a crate fell asleep, or a measured step allocated");
        }
    }

    void measure_one_way_grid(bench_context &context, bool character) {
        std::vector<math::vec3> points = {};
        std::vector<u32> indices = {};
        for (u32 x = 0; x <= 20; ++x) {
            for (u32 z = 0; z <= 20; ++z) {
                points.emplace_back(static_cast<f32>(x) * 0.1f - 1.0f, 0.0f, static_cast<f32>(z) * 0.1f - 1.0f);
                if (x != 0 && z != 0) {
                    const u32 a = x * 21 + z - 22;
                    indices.insert(indices.end(), {a, a + 1, a + 22, a, a + 22, a + 21});
                }
            }
        }
        const auto mesh = physics::collision_mesh_asset::from_geometry(points, indices);
        if (!mesh) {
            context.fail("could not make the grid");
            return;
        }
        assets::asset_manager_desc desc = {};
        desc.jobs = &context.jobs();
        auto source = std::make_unique<assets::memory_asset_source>();
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<physics::collision_mesh_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = core::uuid(0x5EEDu, 0x7u);
        source->add(assets::make_cooked_blob(header, {}, mesh->to_payload()));
        desc.source = std::move(source);
        assets::asset_manager manager(std::move(desc));
        assets::importer_registry importers = {};
        if (!physics::register_asset_types(manager.types(), importers)) {
            context.fail("could not register the collision mesh");
            return;
        }
        const auto handle = manager.load_blocking(header.id);
        if (!handle) {
            context.fail("could not load the collision mesh");
            return;
        }
        physics_fixture fixture(context.jobs(), bench_settings(false));
        const auto floor = fixture.world.create_entity();
        const auto rider = fixture.world.create_entity();
        physics::mesh_collider surface = {};
        surface.mesh = handle->ref<physics::collision_mesh_asset>();
        surface.oneWay = physics::one_way_face::UP;
        physics::character_controller controller = {};
        controller.flags = physics::character_flags::NONE;
        physics::rigid_body crate = {};
        crate.gravityFactor = 0.0f;
        crate.linearDamping = 0.0f;
        if (!floor || !rider || !fixture.world.add<scene::local_transform>(*floor)
          || !fixture.world.add<physics::mesh_collider>(*floor, surface)
          || !fixture.world.add<scene::local_transform>(*rider)
          || (character && !fixture.world.add<physics::character_controller>(*rider, controller))
          || (!character && (!fixture.world.add<physics::rigid_body>(*rider, crate)
            || !fixture.world.add<physics::box_collider>(*rider)))) {
            context.fail("could not make the one-way scene");
            return;
        }
        const auto approach = [&]() {
            auto *pose = fixture.world.get<scene::local_transform>(*rider);
            pose->position.y = character ? -1.9f : -0.6f;
            const math::vec3 velocity(0.0f, 6.0f, 0.0f);
            if (character) {
                fixture.world.get<physics::character_controller>(*rider)->velocity = velocity;
            } else {
                fixture.world.get<physics::rigid_body>(*rider)->linearVelocity = velocity;
            }
            fixture.run_steps(character ? 11 : 7);
        };
        approach();
        if (!fixture.physics.has_body(*floor) || !fixture.physics.has_body(*rider)) {
            context.fail("the grid or rider is absent");
            return;
        }
        context.set_items(1);
        const u32 measured = context.options().measuredIterations;
        context.measure_fastest(measured, measured, [&]() { fixture.run_step(); }, [&]() {
            const auto *pose = fixture.world.get<scene::local_transform>(*rider);
            if (std::abs(pose->position.y - (character ? -0.7f : 0.2f)) > 0.001f) {
                context.fail("the passage was blocked");
            }
            approach();
        });
    }
}

CONJURE_BENCHMARK(physics.step_sleeping_shelves_off) {
    measure_sleeping_shelves(context, false);
}

CONJURE_BENCHMARK(physics.step_sleeping_shelves_on) {
    measure_sleeping_shelves(context, true);
}

CONJURE_BENCHMARK(physics.step_1k_crates_beside_platform_off) {
    measure_crates_beside_platform(context, false);
}

CONJURE_BENCHMARK(physics.step_1k_crates_beside_platform_on) {
    measure_crates_beside_platform(context, true);
}

CONJURE_BENCHMARK(physics.step_one_way_grid_crate) {
    measure_one_way_grid(context, false);
}

CONJURE_BENCHMARK(physics.step_one_way_grid_character) {
    measure_one_way_grid(context, true);
}

CONJURE_BENCHMARK(physics.step_1k_free_awake) {
    measure_hinges(context, false, false);
}

CONJURE_BENCHMARK(physics.step_1k_hinges_awake) {
    measure_hinges(context, false, true);
}

CONJURE_BENCHMARK(physics.step_1k_free_sleeping) {
    measure_hinges(context, true, false);
}

CONJURE_BENCHMARK(physics.step_1k_hinges_sleeping) {
    measure_hinges(context, true, true);
}

CONJURE_BENCHMARK(physics.push_1k_children_resting) {
    measure_child_push(context, false);
}

CONJURE_BENCHMARK(physics.push_1k_children_moving) {
    measure_child_push(context, true);
}

CONJURE_BENCHMARK(physics.step_1k_platform_riders) {
    measure_platforms(context, true);
}

CONJURE_BENCHMARK(physics.step_1k_plain_platform_riders) {
    measure_platforms(context, false);
}

CONJURE_BENCHMARK(physics.step_10k_active) {
    physics_fixture fixture(context.jobs(), bench_settings(false));
    if (!build_active_field(fixture, context.entity_count())) {
        context.skip("the physics world refused the bodies");
        return;
    }
    context.set_items(context.entity_count());
    measure_step_with_collect_phase(context, fixture);
}

CONJURE_BENCHMARK(physics.step_10k_sleeping) {
    physics_fixture fixture(context.jobs(), bench_settings(true));
    if (fixture.spawn_ground() == ecs::NULL_ENTITY) {
        context.skip("the physics world refused the ground");
        return;
    }
    const physics::rigid_body_flags asleep =
      physics::rigid_body_flags::ALLOW_SLEEPING | physics::rigid_body_flags::START_ASLEEP;
    if (fixture.spawn_grid(context.entity_count(), 1, 0.5f, asleep) != context.entity_count()) {
        context.skip("the physics world refused the bodies");
        return;
    }
    fixture.run_steps(SETTLE_STEPS);
    if (fixture.physics.active_body_count() != 0) {
        context.skip("the field did not fall asleep within the settle steps");
        return;
    }
    context.set_items(context.entity_count());
    context.measure([&]() {
        fixture.run_step();
    });
}

CONJURE_BENCHMARK(physics.step_10k_sleeping_1k_triggers) {
    physics_fixture fixture(context.jobs(), bench_settings(true));
    if (fixture.spawn_ground() == ecs::NULL_ENTITY) {
        context.skip("the physics world refused the ground");
        return;
    }
    const physics::rigid_body_flags asleep =
      physics::rigid_body_flags::ALLOW_SLEEPING | physics::rigid_body_flags::START_ASLEEP;
    if (fixture.spawn_grid(context.entity_count(), 1, 0.5f, asleep) != context.entity_count()) {
        context.skip("the physics world refused the bodies");
        return;
    }
    // A static trigger stays an active kinematic sensor in Jolt so that it sees the sleeping boxes inside
    // it (code sweep F408, 14_physics.md P21): this is the step cost of a level full of trigger volumes.
    u32 volumes = 0;
    if (fixture.spawn_trigger_volumes(context.entity_count(), volumes) != volumes) {
        context.skip("the physics world refused the trigger volumes");
        return;
    }
    u32 entered = 0;
    for (u32 index = 0; index < SETTLE_STEPS; ++index) {
        fixture.run_step();
        for (const physics::contact_event &event : fixture.physics.contact_events()) {
            entered += event.kind == physics::contact_kind::TRIGGER_ENTER ? 1u : 0u;
        }
    }
    if (fixture.physics.active_body_count() != 0) {
        context.skip("the field did not fall asleep within the settle steps");
        return;
    }
    // Every box sits in exactly one volume: anything else measures a different scene.
    if (entered != context.entity_count() || fixture.physics.stats().droppedContactEvents != 0) {
        context.skip("the trigger volumes did not report every sleeping box once");
        return;
    }
    context.set_items(context.entity_count());
    context.measure([&]() {
        fixture.run_step();
    });
}

CONJURE_BENCHMARK(physics.sync_10k) {
    physics_fixture fixture(context.jobs(), bench_settings(false));
    if (!build_active_field(fixture, context.entity_count())) {
        context.skip("the physics world refused the bodies");
        return;
    }
    // The design row is the sync the engine frame runs: physics.pull_transforms is PARALLEL over chunks
    // when driven through a scheduler with a job system, while pull_transforms() alone takes the serial
    // fallback. The serial figure is kept as an informational phase.
    physics_schedule schedule(fixture, context.jobs());
    if (!schedule.ready()) {
        context.skip(schedule.failure);
        return;
    }
    const u32 measured = context.options().measuredIterations;
    schedule.reserve(context.options().warmupIterations + measured);
    context.set_items(context.entity_count());
    context.measure([&]() {
        schedule.run_fixed_end();
    });
    context.add_phase("physics.pull_transforms", physics_schedule::tail(schedule.pullMilliseconds, measured));
    context.add_phase("physics.contact_events", physics_schedule::tail(schedule.contactsMilliseconds, measured));
    context.add_phase("SERIAL_PULL", time_serial_pull(fixture, measured));
}

CONJURE_BENCHMARK(physics.step_2k_settling) {
    physics_fixture fixture(context.jobs(), bench_settings(false));
    if (fixture.spawn_ground() == ecs::NULL_ENTITY) {
        context.skip("the physics world refused the ground");
        return;
    }
    // 1,000 columns of two boxes dropped from a quarter metre: box-on-box and box-on-ground contacts.
    if (fixture.spawn_grid(SETTLING_BOX_COUNT, 2, 0.75f, physics::rigid_body_flags::NONE) != SETTLING_BOX_COUNT) {
        context.skip("the physics world refused the bodies");
        return;
    }
    fixture.run_steps(30);
    context.set_items(SETTLING_BOX_COUNT);
    measure_step_with_collect_phase(context, fixture);
}

CONJURE_BENCHMARK(physics.step_10k_calm_stacks) {
    const u32 count = context.entity_count();
    physics_fixture fixture(context.jobs(), bench_settings(true));
    const ecs::entity plate = fixture.spawn_box(
      math::vec3(0.0f, -0.5f, 0.0f),
      physics::motion_type::KINEMATIC,
      math::vec3(GROUND_HALF_EXTENT, 0.5f, GROUND_HALF_EXTENT),
      physics::rigid_body_flags::NONE
    );
    if (count < 2 || count % 2 != 0 || plate == ecs::NULL_ENTITY
      || fixture.spawn_grid(count, 2, 0.5f, physics::rigid_body_flags::ALLOW_SLEEPING) != count) {
        context.fail("the calm stacks need a plate and an even number of boxes");
        return;
    }
    // Sleeping is on. Only the plate keeps each two-box column awake after its timer expires.
    fixture.run_steps(180);
    const auto calm = [&]() {
        return fixture.physics.active_body_count() == count + 1 && fixture.physics.contact_events().size() == count
          && fixture.physics.stats().droppedContactEvents == 0;
    };
    if (!calm()) {
        context.fail("expected every box awake and in contact after settling");
        return;
    }
    context.set_items(count);
    measure_step_with_collect_phase(context, fixture);
    if (!calm()) {
        context.fail("a column stopped resting on the plate during measurement");
    }
}

CONJURE_BENCHMARK(physics.step_10k_sleep_together) {
    // All the boxes fall asleep in the same step. Jolt reports their contact removals in
    // the next one. Time both, and report the removal step on its own as well.
    const u32 count = context.entity_count();
    physics::physics_settings settings = bench_settings(true);
    settings.timeBeforeSleepSeconds = STEP_SECONDS;
    settings.maxQueuedCommands = count;
    physics_fixture fixture(context.jobs(), settings);
    if (fixture.spawn_ground() == ecs::NULL_ENTITY) {
        context.fail("the physics world refused the floor");
        return;
    }
    std::vector<ecs::entity> boxes = {};
    boxes.reserve(count);
    const u32 side = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(count))));
    const f32 origin = -static_cast<f32>(side - 1) * GRID_SPACING * 0.5f;
    for (u32 index = 0; index < count; ++index) {
        const f32 x = origin + static_cast<f32>(index % side) * GRID_SPACING;
        const f32 z = origin + static_cast<f32>(index / side) * GRID_SPACING;
        const ecs::entity box = fixture.spawn_box(
          math::vec3(x, 0.5f, z),
          physics::motion_type::DYNAMIC,
          math::vec3(0.5f),
          physics::rigid_body_flags::ALLOW_SLEEPING
        );
        if (box == ecs::NULL_ENTITY) {
            context.fail("the physics world refused a box");
            return;
        }
        boxes.push_back(box);
    }
    fixture.run_steps(30);
    const auto prepare = [&]() {
        for (const ecs::entity box : boxes) {
            if (!fixture.physics.wake(box).has_value()) {
                context.fail("could not wake the whole field");
                return;
            }
        }
        fixture.physics.push_transforms(STEP_SECONDS);
        if (fixture.physics.active_body_count() != count) {
            context.fail("expected every box awake before the sleep step");
        }
    };
    prepare();
    const u32 measured = context.options().measuredIterations;
    std::vector<f64> removals = {};
    removals.reserve(measured + 1);
    bool slept = false;
    context.set_items(count);
    context.measure_fastest(
      measured,
      measured,
      [&]() {
          fixture.run_step();
          slept = fixture.physics.active_body_count() == 0 && fixture.physics.contact_events().size() == count;
          const u64 start = core::ticks_now();
          fixture.run_step();
          const u64 end = core::ticks_now();
          removals.push_back(core::ticks_to_seconds(end - start) * 1000.0);
      },
      [&]() {
          const auto events = fixture.physics.contact_events();
          if (!slept || fixture.physics.active_body_count() != 0 || events.size() != count) {
              context.fail("the field did not sleep together or lost a contact removal");
              return;
          }
          for (const physics::contact_event &event : events) {
              if (event.kind != physics::contact_kind::EXIT) {
                  context.fail("expected one exit per sleeping box");
                  return;
              }
          }
          prepare();
      }
    );
    if (removals.size() > measured) {
        context.add_phase("physics.sleep_removals", physics_schedule::tail(removals, measured));
    }
}
