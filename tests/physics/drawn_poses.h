#pragma once

// Where the renderer would draw the entities of a physics_fixture: the scene's transform pass
// (scene.propagate_transforms) run over the fixture's world as a frame between two fixed steps. Its entities
// come from the scene, so they carry what the pass writes (world_transform, render_world_transform).
// Declare it after the fixture: it must go before the fixture detaches physics.

#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/core/string_id.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/transform_system.h"

namespace physics_test {

    /// <summary>
    /// The scene and its transform pass on the world of a physics_fixture.
    /// </summary>
    class drawn_poses {
        public:
            conjure::ecs::world &world;                       // the fixture's
            conjure::scene::scene scene;                      // no default: bound to the world
            conjure::scene::transform_system transforms;      // no default: bound to the scene
            conjure::ecs::scheduler scheduler;                // no default: bound to the world
            conjure::ecs::frame_info frame = {};

        public:
            explicit drawn_poses(physics_fixture &fixture) :
                world(fixture.world),
                scene(fixture.world, nullptr),
                transforms(scene),
                scheduler(fixture.world, nullptr) {
                CONJURE_REQUIRE_OK(scheduler.add_system(transforms.describe()));
                CONJURE_REQUIRE_OK(scheduler.finalise());
                frame.deltaTime = STEP;
                frame.fixedDeltaTime = STEP;
            }

            drawn_poses(const drawn_poses &) = delete;
            drawn_poses &operator=(const drawn_poses &) = delete;

        public:
            /// <summary>
            /// A scene entity at 'position'.
            /// </summary>
            [[nodiscard]] conjure::ecs::entity create_at(const conjure::math::vec3 &position) {
                const conjure::core::result<conjure::ecs::entity> created = scene.create_entity(
                  conjure::core::string_id("prop")
                );
                REQUIRE(created.has_value());
                move_to(created.value(), position);
                return created.value();
            }

            /// <summary>
            /// Writes the entity's local_transform position, as game code does.
            /// </summary>
            void move_to(conjure::ecs::entity target, const conjure::math::vec3 &position) {
                conjure::scene::local_transform *local = world.get<conjure::scene::local_transform>(target);
                REQUIRE(local != nullptr);
                local->position = position;
            }

            /// <summary>
            /// Runs the pass as a frame that lies 'alpha' of the way from the last fixed step to the next, and
            /// returns where 'target' is drawn.
            /// </summary>
            [[nodiscard]] conjure::math::vec3 draw(conjure::ecs::entity target, conjure::f32 alpha = 0.5f) {
                ++frame.frameIndex;
                frame.interpolationAlpha = alpha;
                scheduler.run_phase(conjure::ecs::system_phase::TRANSFORM, frame);
                const conjure::ecs::world &seen = world;
                const conjure::scene::render_world_transform *drawn =
                  seen.get<conjure::scene::render_world_transform>(target);
                REQUIRE(drawn != nullptr);
                return conjure::math::vec3(drawn->matrix[3]);
            }
    };
}
