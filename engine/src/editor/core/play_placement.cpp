#include "editor/core/play_placement.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"

#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/main_camera.h"
#include "conjure/engine/project.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "engine/scene_gravity.h"
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/subsystems/renderer_components.h"
    #include "conjure/renderer/components.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace conjure::editor::play_placement {

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    namespace {
        constexpr math::vec3 UP(0.0f, 1.0f, 0.0f);

        // The menu uses the same ownership and shape rules as physics without building a snapshot.
        // A trigger, a nested body or an unsupported dynamic mesh cannot stand in for solid feet.
        [[nodiscard]] bool has_solid(const scene::scene &scene, ecs::entity owner) {
            const auto &world = scene.world();
            bool found = false;
            scene.tree().for_each_in_subtree(owner, [&](ecs::entity part) {
                if (found || !scene.is_active(part)) {
                    return;
                }
                const physics::collider_set set{
                  world.get_enabled<physics::box_collider>(part),
                  world.get_enabled<physics::sphere_collider>(part),
                  world.get_enabled<physics::capsule_collider>(part),
                  world.get_enabled<physics::convex_collider>(part),
                  world.get_enabled<physics::mesh_collider>(part),
                };
                const auto solids = set.matching(false);
                if (!solids.any()) {
                    return;
                }
                if (part != owner) {
                    const auto plan = physics::plan_child_colliders(world, part, set);
                    if (!plan.joined || plan.owner != owner || plan.invalid) {
                        return;
                    }
                }
                const auto body = physics::plan_collider_body(solids, physics::motion_type::DYNAMIC, math::vec3(1.0f));
                found = body.builds() || body.pending;
            });
            return found;
        }

        [[nodiscard]] bool jointed(editor_context &context, ecs::entity player) {
            if (!context.components().id_of<physics::joint>().is_valid()) {
                return false;
            }
            const auto &scene = context.scene();
            bool attached = false;
            context.world().view<const physics::joint>().for_each([&](ecs::entity holder, const physics::joint &link) {
                if (attached || !scene.is_active(holder)) {
                    return;
                }
                const auto first = link.body == physics::joint_body::PARENT ? scene.tree().parent_of(holder) : holder;
                if (first != player && (link.toWorld || link.other != player)) {
                    return;
                }
                attached = scene.is_active(first) && link.valid() &&
                  (link.toWorld || (link.other != first && scene.is_active(link.other)));
            });
            return attached;
        }

        // A sphere travelling the segment between the two end caps covers the entire capsule.
        // Check the starting cap separately. A cast away from a starting overlap can miss it.
        [[nodiscard]] bool fits(
          const physics::physics_world &world,
          const physics::query_filter &filter,
          const physics::capsule_shape_desc &shape,
          const math::transform &centre
        ) {
            const auto axis = centre.rotation * UP;
            math::transform bottom = {};
            bottom.position = centre.position - axis * shape.halfHeight;
            std::array<ecs::entity, 1> hit = {};
            const physics::sphere_shape_desc endCap{shape.radius};
            return world.overlap_sphere(bottom.position, shape.radius, hit, filter) == 0 &&
              !world.shape_cast(endCap, bottom, axis, 2.0f * shape.halfHeight, filter);
        }

        [[nodiscard]] bool top_down(editor_context &context) {
            const auto *project = context.project();
            const auto fallback = project ? project->description().physics.gravity :
              context.physics()->settings().gravity;
            const auto value = context.scene().settings().root()[engine::detail::SCENE_GRAVITY];
            return engine::detail::scene_gravity(value).value_or(fallback) == math::vec3(0.0f);
        }

        [[nodiscard]] core::result<math::vec3> find_start(
          editor_context &context,
          ecs::entity entity,
          const physics::character_controller *controller,
          u8 layer,
          const math::transform &pose,
          bool twoD
        ) {
            // A build or import may have finished since the menu was opened. Use current transforms,
            // collider assets and layers, without stepping or changing the simulation.
            CONJURE_TRY_ASSIGN(const auto *world, context.query_physics());
            if (world == nullptr) {
                return core::make_error(protocol_error_code::NOT_AVAILABLE, "Play from Here needs physics.");
            }
            if (!world->has_body(entity)) {
                return core::make_error(protocol_error_code::NOT_AVAILABLE, controller ?
                  "Physics couldn't place the character. Check its transform and the character limit." :
                  "Physics couldn't place the Rigid Body. Check its colliders and transform.");
            }
            if (const auto *project = context.project()) {
                physics::physics_layer_table layers = {};
                const auto section = project->description().extensions.root()["physics_layers"];
                if (section.is_valid() && !section.is_null()) {
                    CONJURE_TRY_ASSIGN(layers, physics::physics_layer_table::from_json(section));
                }
                if (world->layers() != layers) {
                    return core::make_error(protocol_error_code::STALE_STATE,
                      "Collision layers changed on disk. Reopen the project before using Play from Here.");
                }
            }
            if (world->layers().name(layer).is_null()) {
                layer = 0;
            }
            physics::query_filter filter = {};
            filter.ignore = entity;
            filter.layers = world->layers().collision_mask(layer);
            const auto &view = context.camera();
            math::ray ray = view.screen_ray(math::vec2(0.5f), context.viewport_aspect());
            f32 distance = view.far_plane() - view.near_plane();
            if (twoD) {
                ray.origin = view.position();
                ray.origin.z = pose.position.z;
                ray.direction = -UP;
                distance = view.far_plane();
            }
            std::optional<physics::raycast_hit> floor = {};
            if (!twoD || !top_down(context)) {
                floor = world->raycast(ray, distance, filter);
                if (!floor || floor->distance <= 0.0f) {
                    return core::make_error(protocol_error_code::INVALID_ARGS,
                      "Aim at a floor with a collider and try again.");
                }
            }
            if (!controller) {
                if (floor && !(floor->normal.y > 0.0f)) {
                    return core::make_error(protocol_error_code::INVALID_ARGS,
                      "This surface is too steep. Aim at a flatter floor.");
                }
                const auto spot = floor ? world->body_placement(entity, *floor) :
                  world->body_placement(entity, ray.origin);
                if (!spot) {
                    return core::make_error(protocol_error_code::INVALID_ARGS, floor ?
                      "There isn't room for the Rigid Body here. Aim at a clear floor." :
                      "The centre of the view is blocked. Aim at a clear spot.");
                }
                return *spot;
            }

            const auto capsule = physics::character_capsule_of(*controller);
            const auto radius = capsule.radius + std::max(0.0f, controller->padding);
            const physics::capsule_shape_desc shape{radius, capsule.halfHeight};
            const auto axis = pose.rotation * UP;
            const auto lift = axis * capsule.lift;
            math::transform centre = {};
            centre.rotation = pose.rotation;
            if (!floor) {
                centre.position = ray.origin + lift;
                if (!fits(*world, filter, shape, centre)) {
                    return core::make_error(protocol_error_code::INVALID_ARGS,
                      "The centre of the view is blocked. Aim at a clear spot.");
                }
                return ray.origin;
            }
            const auto angle = std::clamp(controller->maxSlopeAngleRadians, 0.0f, std::numbers::pi_v<f32> * 0.5f);
            const auto walkable = [angle](const math::vec3 &normal) {
                return normal.y > 0.0f && normal.y >= std::cos(angle);
            };
            if (!walkable(floor->normal)) {
                return core::make_error(protocol_error_code::INVALID_ARGS,
                  "This surface is too steep. Aim at a flatter floor.");
            }

            // Lift the padded capsule just above the tangent plane, then sweep onto the actual
            // surface. A different contact, including an overhang, must never become a new floor.
            const f32 along = glm::dot(axis, floor->normal);
            const f32 rise = (radius + capsule.halfHeight * std::abs(along) - capsule.lift * along) / floor->normal.y;
            constexpr f32 GAP = 0.002f;
            centre.position = floor->point + lift + UP * (rise + GAP);
            const auto down = world->shape_cast(shape, centre, -UP, rise + 2.0f * GAP, filter);
            if (!down || down->distance <= 0.0f || down->entity != floor->entity || down->part != floor->part ||
              !walkable(down->normal) || !fits(*world, filter, shape, centre)) {
                return core::make_error(protocol_error_code::INVALID_ARGS,
                  "There isn't room for the character here. Aim at a clear floor.");
            }
            return centre.position - UP * down->distance - lift;
        }

        [[nodiscard]] core::result<math::transform> player_pose(editor_context &context, target subject) {
            const auto &scene = context.scene();
            const auto entity = subject.entity;
            const bool character = subject.kind == target_kind::CHARACTER;
            const auto *body = scene.world().get_enabled<physics::rigid_body>(entity);
            const auto *controller = scene.world().get_enabled<physics::character_controller>(entity);
            const auto local = scene.local_transform_of(entity);
            const auto current = scene.world_transform_of(entity);
            if (!local || !current || (character ? controller == nullptr : body == nullptr)) {
                return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND, character ?
                  "The character needs an enabled Character Controller and a transform." :
                  "The player needs an enabled Rigid Body and a transform.");
            }
            // The physics pull uses inverse TRS. With a nonuniform parent its axes can shear,
            // so even the first pull could shift or twist the player away from the checked pose.
            math::transform parent = {};
            for (auto next = scene.tree().parent_of(entity); !next.is_null(); next = scene.tree().parent_of(next)) {
                const auto step = scene.local_transform_of(next);
                if (!step || !(step->scale.x > 0.0f) || step->scale.x != step->scale.y ||
                  step->scale.x != step->scale.z) {
                    return core::make_error(protocol_error_code::INVALID_ARGS, character ?
                      "Use a positive, uniform scale on the character's parents before playing from here." :
                      "Use a positive, uniform scale on the Rigid Body's parents before playing from here.");
                }
                parent = *step * parent;
            }
            const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
            auto pose = *current;
            pose.rotation = glm::normalize(pose.rotation);
            if (character && !twoD) {
                const auto up = pose.rotation * UP;
                const auto front = pose.rotation * math::vec3(0.0f, 0.0f, -1.0f);
                const auto aim = context.camera().forward();
                const auto flat = aim - up * glm::dot(aim, up);
                if (glm::length(flat) > 1.0e-5f) {
                    const auto turn = std::atan2(glm::dot(up, glm::cross(front, flat)), glm::dot(front, flat));
                    pose.rotation = glm::normalize(glm::angleAxis(turn, up) * pose.rotation);
                }
            }
            const auto layer = character ? controller->layer : body->layer;
            CONJURE_TRY_ASSIGN(pose.position, find_start(context, entity, controller, layer, pose, twoD));
            auto result = parent.inverse() * pose;
            result.scale = local->scale;
            if (!character || twoD) {
                result.rotation = local->rotation;
            }
            const auto matrix = view_placement::world_matrix(scene, scene.tree().parent_of(entity));
            if (!matrix || !(glm::length(math::vec3(*matrix * result.to_matrix()[3]) - pose.position) <= 1.0e-4f)) {
                return core::make_error(protocol_error_code::INVALID_ARGS, character ?
                  "The character can't reach that spot accurately. Check its parents and distance from the origin." :
                  "The Rigid Body can't reach that spot accurately. Check its parents and distance from the origin.");
            }
            return result;
        }
    }
#endif

    core::result<target> choose(editor_context &context) {
        if (!context.has_scene()) {
            return core::make_error(protocol_error_code::SCENE_NOT_OPEN, "Open a scene first.");
        }
        if (context.safe_mode()) {
            return core::make_error(protocol_error_code::SAFE_MODE, "Leave Safe Mode to play.");
        }
        if (!context.play().is_editing()) {
            return core::make_error(protocol_error_code::WRONG_PLAY_STATE, "Stop Play first.");
        }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        const auto id = context.components().id_of<physics::character_controller>();
        if (id.is_valid()) {
            ecs::entity only = {};
            ecs::entity selected = {};
            usize count = 0;
            usize selectedCount = 0;
            for (const auto *archetype : context.world().archetypes()) {
                if (!archetype->is_enabled(id)) {
                    continue;
                }
                for (u32 chunk = 0; chunk < archetype->chunk_count(); ++chunk) {
                    for (const auto entity : archetype->chunk_entities(chunk)) {
                        if (!context.scene().is_active(entity)) {
                            continue;
                        }
                        ++count;
                        only = entity;
                        const auto guid = context.scene().guid_of(entity);
                        if (guid && context.selection().contains(*guid)) {
                            selected = entity;
                            ++selectedCount;
                        }
                    }
                }
            }
            if (selectedCount == 1 || count == 1) {
                return target{selectedCount == 1 ? selected : only, target_kind::CHARACTER};
            }
            if (count > 1) {
                return core::make_error(protocol_error_code::INVALID_ARGS,
                  "Select one character with an enabled Character Controller to play from here.");
            }
        }

        const auto &scene = context.scene();
        ecs::entity player = {};
        bool missingSolid = false;
        for (const auto &guid : context.selection().guids()) {
            const auto entity = scene.find_guid(guid);
            if (!scene.is_active(entity)) {
                continue;
            }
            const auto *body = scene.world().get_enabled<physics::rigid_body>(entity);
            if (!body || body->motionType != physics::motion_type::DYNAMIC) {
                continue;
            }
            if (!has_solid(scene, entity)) {
                missingSolid = true;
                continue;
            }
            if (!player.is_null()) {
                return core::make_error(protocol_error_code::INVALID_ARGS,
                  "Select just one object with a Rigid Body to play from here.");
            }
            player = entity;
        }
        if (!player.is_null()) {
            if (jointed(context, player)) {
                return core::make_error(protocol_error_code::INVALID_ARGS,
                  "Choose a Rigid Body without joints to play from here.");
            }
            return target{player, target_kind::RIGID_BODY};
        }
        if (missingSolid) {
            return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND,
              "Add an enabled solid collider to the selected Rigid Body to play from here.");
        }
#endif
        const auto camera = engine::find_main_camera(context.world());
        if (camera.is_null()) {
            return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND,
              "Enable a Character Controller or a game camera, or select a player with a Rigid Body.");
        }
        return target{camera, target_kind::CAMERA};
    }

    std::string name_of(editor_context &context, target subject) {
        const auto name = context.scene().name_of(subject.entity).view();
        const auto guid = context.scene().guid_of(subject.entity);
        return name.empty() && guid ? guid->to_string() : std::string(name);
    }

    core::result<placement> prepare(editor_context &context) {
        placement start = {};
        CONJURE_TRY_ASSIGN(start.subject, choose(context));
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        if (start.subject.kind != target_kind::CAMERA) {
            CONJURE_TRY_ASSIGN(start.pose.local, player_pose(context, start.subject));
            return start;
        }
#endif
        CONJURE_TRY_ASSIGN(start.pose, view_placement::camera_from_view(context, start.subject.entity));
        return start;
    }

    core::result<void> apply(editor_context &context, const placement &start) {
        CONJURE_TRY_ASSIGN(const auto current, choose(context));
        if (current != start.subject) {
            return core::make_error(protocol_error_code::STALE_STATE, "The start object changed. Try again.");
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (current.kind == target_kind::CAMERA) {
            auto *camera = context.world().get<renderer::camera_component>(current.entity);
            if (camera == nullptr) {
                return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND, "The game camera is missing.");
            }
            CONJURE_TRY(context.scene().set_local_transform(current.entity, start.pose.local));
            auto &data = camera->cameraData;
            if (start.pose.orthographic) {
                data.projection = renderer::projection_type::ORTHOGRAPHIC;
                data.orthographicHeight = start.pose.lens;
            } else {
                data.projection = renderer::projection_type::PERSPECTIVE;
                data.verticalFovRadians = start.pose.lens;
            }
            return core::result<void>::success();
        }
#endif
        return context.scene().set_local_transform(current.entity, start.pose.local);
    }
}
