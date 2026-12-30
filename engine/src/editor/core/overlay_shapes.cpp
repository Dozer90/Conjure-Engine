#include "editor/core/overlay_shapes.h"

#include "conjure/editor/picker.h"
#include "conjure/editor/selection_set.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/collision_mesh_asset.h"
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace conjure::editor {

    namespace {
        /// <summary>
        /// A point placed by a matrix.
        /// </summary>
        [[nodiscard]] math::vec3 placed(const math::mat4 &matrix, const math::vec3 &point) noexcept {
            return math::vec3(matrix * math::vec4(point, 1.0f));
        }

        /// <summary>
        /// A circle of 'radius' about 'centre' in the plane of the unit axes 'first' and 'second' (local space), from
        /// 'fromTurn' to 'toTurn' (fractions of a whole turn, 0 on 'first', a quarter on 'second'), in
        /// OVERLAY_CIRCLE_SEGMENTS segments a whole turn, placed by 'matrix': each segment starts where the last ended.
        /// </summary>
        [[nodiscard]] bool emit_arc(
          const math::mat4 &matrix,
          const math::vec3 &centre,
          const math::vec3 &first,
          const math::vec3 &second,
          f32 radius,
          f32 fromTurn,
          f32 toTurn,
          overlay_mark mark,
          overlay_line_sink &sink
        ) {
            const f32 turns = toTurn - fromTurn;
            const u32 segments = std::max<u32>(
              1,
              static_cast<u32>(std::lround(static_cast<f32>(OVERLAY_CIRCLE_SEGMENTS) * std::abs(turns)))
            );
            const auto point_at = [&](u32 step) {
                const f32 turn = fromTurn + turns * static_cast<f32>(step) / static_cast<f32>(segments);
                const f32 angle = turn * 2.0f * std::numbers::pi_v<f32>;
                return placed(matrix, centre + (first * std::cos(angle) + second * std::sin(angle)) * radius);
            };
            math::vec3 previous = point_at(0);
            for (u32 step = 1; step <= segments; ++step) {
                const math::vec3 next = point_at(step);
                if (!sink.line(previous, next, mark)) {
                    return false;
                }
                previous = next;
            }
            return true;
        }

        /// <summary>
        /// Every entity of the world in an archetype that has any of 'wanted' switched on and neither of the scene's
        /// disabled and inactive tags, archetype by archetype in creation order, each entity once: visit(entity)
        /// returns false to stop. At most MAX_OVERLAY_ENTITIES entities over the whole walk ('walk.visited' counts
        /// them); false when the walk stopped (the cap, or visit refusing).
        /// </summary>
        template <typename Visit>
        [[nodiscard]] bool for_each_entity_with(
          const scene::scene &scene,
          std::span<const ecs::component_id> wanted,
          overlay_walk &walk,
          Visit &&visit
        ) {
            const scene::scene_component_ids &ids = scene.ids();
            for (const ecs::archetype *archetype : scene.world().archetypes()) {
                if (archetype == nullptr || archetype->entity_count() == 0) {
                    continue;
                }
                const bool holds = std::any_of(wanted.begin(), wanted.end(), [&](ecs::component_id id) {
                    return id.is_valid() && archetype->is_enabled(id);
                });
                const bool disabled = ids.disabled.is_valid() && archetype->has(ids.disabled);
                const bool inactive = ids.inactive.is_valid() && archetype->has(ids.inactive);
                if (!holds || disabled || inactive) {
                    continue;
                }
                for (u32 chunk = 0; chunk < archetype->chunk_count(); ++chunk) {
                    for (const ecs::entity entity : archetype->chunk_entities(chunk)) {
                        if (walk.visited >= MAX_OVERLAY_ENTITIES) {
                            return false;
                        }
                        ++walk.visited;
                        if (!visit(entity)) {
                            return false;
                        }
                    }
                }
            }
            return true;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The pickable components' names, hashed at compile time: a string_id made at run time interns its name, which
        // allocates, and these are looked up every frame.
        constexpr core::string_id MESH_RENDERER_ID(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME);
        constexpr core::string_id SPRITE_ID(renderer::SPRITE_COMPONENT_TYPE_NAME);
        constexpr core::string_id CAMERA_ID(renderer::CAMERA_COMPONENT_TYPE_NAME);
        constexpr core::string_id LIGHT_ID(renderer::LIGHT_COMPONENT_TYPE_NAME);
        constexpr core::string_id SKYLIGHT_ID(renderer::SKYLIGHT_COMPONENT_TYPE_NAME);
        constexpr core::string_id EMITTER_ID(renderer::PARTICLE_EMITTER_COMPONENT_TYPE_NAME);
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        // The least half extent and radius the shape builder gives a collider (physics/shape_builder.cpp): a collider
        // of nothing is drawn as the speck the physics world collides with.
        constexpr f32 MIN_COLLIDER_DIMENSION = 1.0e-4f;

        /// <summary>
        /// The components the Physics overlay reads, each looked up once a walk.
        /// </summary>
        struct body_components {
            ecs::component_id box = {};
            ecs::component_id sphere = {};
            ecs::component_id capsule = {};
            ecs::component_id convex = {};
            ecs::component_id mesh = {};
            ecs::component_id body = {};
            ecs::component_id character = {};
        };

        /// <summary>
        /// A component's id by its registered name hashed at compile time: a name hashed at run time is interned,
        /// which allocates.
        /// </summary>
        template <typename ComponentType>
        [[nodiscard]] ecs::component_id component_of(const ecs::world &world) noexcept {
            constexpr core::string_id NAME(ecs::component_name<ComponentType>::VALUE);
            return world.registry().find(NAME);
        }

        /// <summary>
        /// An entity's component of an id looked up before; null where it has none and where it is switched off, as
        /// the physics world takes it.
        /// </summary>
        template <typename ComponentType>
        [[nodiscard]] const ComponentType *read(const ecs::world &world, ecs::entity entity, ecs::component_id id) {
            if (!world.is_component_enabled(entity, id)) {
                return nullptr;
            }
            return static_cast<const ComponentType *>(world.get_raw(entity, id));
        }

        /// <summary>
        /// Skip bare objects as scene::world_transform_of does. Apply the simulation's placement at each depth.
        /// </summary>
        [[nodiscard]] std::optional<math::transform> body_pose(const ecs::world &world, ecs::entity entity) {
            return world.has<scene::local_transform>(entity) ? physics::collider_pose(world, entity) : std::nullopt;
        }

        /// <summary>
        /// Where a collider leaf lies in its body: its offset, then its rotation (shape_builder's compound placement).
        /// </summary>
        [[nodiscard]] math::mat4 leaf_placement(const math::vec3 &offset, const math::quat &rotation) noexcept {
            // Only leaves accepted by plan_collider_body reach this point.
            const auto turn = physics::collider_rotation(rotation);
            return glm::translate(math::mat4(1.0f), offset) * glm::mat4_cast(*turn);
        }

        /// <summary>
        /// An entity's world position and rotation without its scale: where the physics world puts a body it builds
        /// unscaled, and a character.
        /// </summary>
        [[nodiscard]] math::mat4 unscaled_matrix(const math::transform &pose) noexcept {
            return glm::translate(math::mat4(1.0f), pose.position) * glm::mat4_cast(pose.rotation);
        }

        /// <summary>
        /// Grows 'bounds' by the local box from -half to half placed by 'matrix'.
        /// </summary>
        void add_box(math::aabb &bounds, const math::mat4 &matrix, const math::vec3 &half) noexcept {
            bounds.expand(math::aabb{-half, half}.transformed(matrix));
        }

        /// <summary>
        /// A convex hull's edges placed by 'worldFromHull'.
        /// </summary>
        [[nodiscard]] bool emit_outline(
          const math::mat4 &worldFromHull,
          const physics::convex_hull_outline &outline,
          overlay_mark mark,
          overlay_line_sink &sink
        ) {
            const usize cornerCount = outline.corners.size();
            for (const std::array<u32, 2> &edge : outline.edges) {
                if (edge[0] >= cornerCount || edge[1] >= cornerCount) {
                    continue;
                }
                const math::vec3 from = placed(worldFromHull, outline.corners[edge[0]]);
                const math::vec3 to = placed(worldFromHull, outline.corners[edge[1]]);
                if (!sink.line(from, to, mark)) {
                    return false;
                }
            }
            return true;
        }

        /// <summary>
        /// What drawing one entity's collision shape did: drew it, drew nothing (no body, out of the view, a hull that
        /// makes none or waits), or found the sink refusing a line, which ends the walk.
        /// </summary>
        enum class shape_drawn : u8 {
            DRAWN = 0,
            NOTHING,
            STOPPED
        };

        [[nodiscard]] shape_drawn drawn_if(bool taken) noexcept {
            return taken ? shape_drawn::DRAWN : shape_drawn::STOPPED;
        }

        /// <summary>
        /// A character's capsule (physics::character_capsule_of) at the entity's position and rotation.
        /// </summary>
        [[nodiscard]] shape_drawn emit_character(
          const physics::character_controller &controller,
          const math::transform &pose,
          overlay_line_sink &sink
        ) {
            const physics::character_capsule capsule = physics::character_capsule_of(controller);
            const math::mat4 lift = glm::translate(math::mat4(1.0f), math::vec3(0.0f, capsule.lift, 0.0f));
            const math::mat4 world = unscaled_matrix(pose) * lift;
            math::aabb bounds = {};
            add_box(bounds, world, math::vec3(capsule.radius, capsule.halfHeight + capsule.radius, capsule.radius));
            if (!sink.sees(bounds)) {
                return shape_drawn::NOTHING;
            }
            return drawn_if(emit_capsule(world, capsule.radius, capsule.halfHeight, overlay_mark::COLLIDER, sink));
        }

        /// <summary>
        /// The body a set of colliders makes (physics::plan_collider_body) placed by 'world': each kept collider at its
        /// offset and rotation. Nothing for a body that is not built, one out of the view, or one whose only shape is
        /// a convex hull that makes none or waits ('waits' notes the latter).
        /// </summary>
        [[nodiscard]] shape_drawn emit_body(
          const physics::collider_set &colliders,
          const physics::collider_body_plan &plan,
          const math::mat4 &world,
          convex_hull_cache &hulls,
          overlay_line_sink &sink,
          bool &waits
        ) {
            if (!plan.builds()) {
                return shape_drawn::NOTHING;
            }
            // Each kept collider where it lies: its offset and rotation in the body, then the body's place.
            const auto leaf = [&world](const math::vec3 &offset, const math::quat &rotation) {
                return world * leaf_placement(offset, rotation);
            };
            const math::quat unturned(1.0f, 0.0f, 0.0f, 0.0f);
            const math::mat4 boxPlace = plan.box ? leaf(colliders.box->offset, colliders.box->rotation) : world;
            const math::mat4 spherePlace = plan.sphere ? leaf(colliders.sphere->offset, unturned) : world;
            const math::mat4 capsulePlace =
              plan.capsule ? leaf(colliders.capsule->offset, colliders.capsule->rotation) : world;
            const math::mat4 hullPlace =
              plan.convex ? leaf(colliders.convex->offset, colliders.convex->rotation) : world;
            const physics::collision_mesh_asset *convexMesh = plan.convex ? colliders.convex->mesh.get() : nullptr;
            const physics::collision_mesh_asset *triangles = plan.mesh ? colliders.mesh->mesh.get() : nullptr;
            // Their sizes as the shape builder clamps them.
            const math::vec3 boxHalf = plan.box ?
              glm::max(glm::abs(colliders.box->halfExtents), math::vec3(MIN_COLLIDER_DIMENSION)) :
              math::vec3(0.0f);
            const f32 radius =
              plan.sphere ? std::max(std::abs(colliders.sphere->radius), MIN_COLLIDER_DIMENSION) : 0.0f;
            const f32 capsuleRadius =
              plan.capsule ? std::max(std::abs(colliders.capsule->radius), MIN_COLLIDER_DIMENSION) : 0.0f;
            const f32 capsuleHalfHeight =
              plan.capsule ? std::max(std::abs(colliders.capsule->halfHeight), MIN_COLLIDER_DIMENSION) : 0.0f;

            // The body's world bounds, from each kept collider's own: a body out of the view hands over nothing.
            math::aabb bounds = {};
            if (plan.box) {
                add_box(bounds, boxPlace, boxHalf);
            }
            if (plan.sphere) {
                add_box(bounds, spherePlace, math::vec3(radius));
            }
            if (plan.capsule) {
                const math::vec3 half(capsuleRadius, capsuleHalfHeight + capsuleRadius, capsuleRadius);
                add_box(bounds, capsulePlace, half);
            }
            if (convexMesh != nullptr) {
                bounds.expand(convexMesh->bounds().transformed(hullPlace));
            }
            if (triangles != nullptr) {
                bounds.expand(triangles->bounds().transformed(world));
            }
            if (!bounds.is_valid() || !sink.sees(bounds)) {
                return shape_drawn::NOTHING;
            }

            const overlay_mark mark = plan.isTrigger ? overlay_mark::TRIGGER : overlay_mark::COLLIDER;
            bool drawn = false;
            if (plan.box) {
                if (!emit_box(boxPlace, boxHalf, mark, sink)) {
                    return shape_drawn::STOPPED;
                }
                drawn = true;
            }
            if (plan.sphere) {
                if (!emit_sphere(spherePlace, radius, mark, sink)) {
                    return shape_drawn::STOPPED;
                }
                drawn = true;
            }
            if (plan.capsule) {
                if (!emit_capsule(capsulePlace, capsuleRadius, capsuleHalfHeight, mark, sink)) {
                    return shape_drawn::STOPPED;
                }
                drawn = true;
            }
            if (plan.convex) {
                const u32 waitingBefore = hulls.waiting();
                const physics::convex_hull_outline *hull = hulls.outline_of(
                  colliders.convex->mesh,
                  colliders.convex->convexRadius
                );
                waits = waits || hulls.waiting() != waitingBefore;
                if (hull != nullptr) {
                    if (!emit_outline(hullPlace, *hull, mark, sink)) {
                        return shape_drawn::STOPPED;
                    }
                    drawn = true;
                }
            }
            if (triangles != nullptr) {
                if (!emit_mesh(world, triangles->positions(), triangles->indices(), mark, sink)) {
                    return shape_drawn::STOPPED;
                }
                drawn = true;
            }
            return drawn ? shape_drawn::DRAWN : shape_drawn::NOTHING;
        }

        [[nodiscard]] physics::collider_set colliders_of(
          const ecs::world &world, ecs::entity entity, const body_components &ids
        ) {
            physics::collider_set colliders = {};
            colliders.box = read<physics::box_collider>(world, entity, ids.box);
            colliders.sphere = read<physics::sphere_collider>(world, entity, ids.sphere);
            colliders.capsule = read<physics::capsule_collider>(world, entity, ids.capsule);
            colliders.convex = read<physics::convex_collider>(world, entity, ids.convex);
            colliders.mesh = read<physics::mesh_collider>(world, entity, ids.mesh);
            return colliders;
        }

        // Live assemblies omit just the unavailable pieces on both the owner and its children.
        void omit_unavailable(physics::collider_set &set, physics::motion_type motion) {
            if (set.convex != nullptr && set.convex->mesh.get() == nullptr) {
                set.convex = nullptr;
            }
            if (set.mesh != nullptr && physics::plan_collider_body(
              {.mesh = set.mesh}, motion, math::vec3(1.0f)
            ).pending) {
                set.mesh = nullptr;
            }
        }

        // A joint can be carried by a rigid body with no shape of its own. Bound the extra
        // traversal across all such endpoints and stop at the next body or character.
        [[nodiscard]] bool child_geometry(
          const ecs::world &world,
          ecs::entity owner,
          ecs::entity node,
          const body_components &ids,
          usize &remaining,
          u32 depth = 0
        ) {
            const auto *children = world.get<scene::children>(node);
            if (children == nullptr || depth >= scene::MAX_HIERARCHY_DEPTH) {
                return false;
            }
            for (const auto child : children->entities) {
                if (remaining == 0) {
                    return false;
                }
                --remaining;
                if (read<physics::rigid_body>(world, child, ids.body) != nullptr
                  || read<physics::character_controller>(world, child, ids.character) != nullptr) {
                    continue;
                }
                const auto set = colliders_of(world, child, ids);
                const auto part = physics::plan_child_colliders(world, child, set);
                if (part.joined && part.owner == owner && !part.invalid
                  && physics::plan_collider_body(set.matching(false), part.motion, part.scale).builds()) {
                    return true;
                }
                if (child_geometry(world, owner, child, ids, remaining, depth + 1)) {
                    return true;
                }
            }
            return false;
        }

        // Mirror body eligibility and the effective scale in Edit. In Play the solver
        // owns the two endpoints, including a world end that stays put when A moves.
        [[nodiscard]] bool preview_endpoint(
          scene::scene &scene,
          ecs::entity entity,
          const body_components &ids,
          math::transform &pose,
          bool &dynamic,
          usize &remaining
        ) {
            const auto &world = std::as_const(scene.world());
            if (!scene.is_active(entity)) {
                return false;
            }
            const auto placed = body_pose(world, entity);
            if (!placed) {
                return false;
            }
            pose = *placed;
            const auto *body = read<physics::rigid_body>(world, entity, ids.body);
            if ((body == nullptr && world.has_raw(entity, ids.body)) ||
              read<physics::character_controller>(world, entity, ids.character) != nullptr) {
                return false;
            }
            const auto motion = body != nullptr ? body->motionType : physics::motion_type::STATIC;
            dynamic = dynamic || motion == physics::motion_type::DYNAMIC;
            const auto set = colliders_of(world, entity, ids);
            if (body == nullptr && physics::plan_child_colliders(world, entity, set).joined) {
                return false;
            }
            const auto plan = physics::plan_collider_body(set, motion, pose.scale);
            if (body != nullptr && !plan.builds() && !plan.pending) {
                return child_geometry(world, entity, entity, ids, remaining);
            }
            if (!plan.scaled) {
                pose.scale = math::vec3(1.0f);
            }
            return plan.builds() && !plan.isTrigger;
        }

        [[nodiscard]] shape_drawn emit_joint(
          scene::scene &scene,
          ecs::entity holder,
          const physics::joint &link,
          const body_components &ids,
          const math::transform &holderPose,
          const physics::physics_world *simulation,
          overlay_line_sink &sink,
          usize &remaining
        ) {
            std::optional<physics::joint_placement> pose = std::nullopt;
            if (simulation != nullptr) {
                pose = simulation->joint_pose(holder);
            }
            if (simulation == nullptr && link.valid()) {
                auto first = holder;
                if (link.body == physics::joint_body::PARENT) {
                    const auto *parent = std::as_const(scene.world()).get<scene::parent>(holder);
                    first = parent != nullptr ? parent->value : ecs::NULL_ENTITY;
                }
                math::transform a = {};
                math::transform b = {};
                bool dynamic = false;
                if (preview_endpoint(scene, first, ids, a, dynamic, remaining)
                  && (link.toWorld || (first != link.other && preview_endpoint(
                    scene, link.other, ids, b, dynamic, remaining
                  ))) && dynamic) {
                    auto &preview = pose.emplace();
                    preview.pivot = a.position + a.rotation * (a.scale * link.anchor);
                    preview.axis = a.rotation * glm::normalize(link.axis);
                    preview.normal = a.rotation * link.local_normal();
                    preview.origin = preview.pivot;
                    if (link.kind == physics::joint_kind::DISTANCE) {
                        preview.origin = link.toWorld ? preview.pivot + link.worldOffset :
                          b.position + b.rotation * (b.scale * link.otherAnchor);
                    }
                }
            }
            if (!pose || !link.valid()) {
                const auto point = holderPose.position;
                if (!sink.sees(math::aabb::from_center_extents(point, math::vec3(0.15f)))) {
                    return shape_drawn::NOTHING;
                }
                const math::vec3 x(0.15f, 0.15f, 0.0f);
                const math::vec3 y(-0.15f, 0.15f, 0.0f);
                return drawn_if(sink.line(point - x, point + x, overlay_mark::MISSING_JOINT) &&
                  sink.line(point - y, point + y, overlay_mark::MISSING_JOINT));
            }

            constexpr auto MARK = overlay_mark::JOINT;
            const auto centre = pose->origin;
            const auto axis = pose->axis;
            const auto normal = pose->normal;
            const auto side = glm::cross(axis, normal);
            const bool track = link.kind == physics::joint_kind::SLIDER;
            const bool tie = link.kind == physics::joint_kind::DISTANCE;
            const f32 low = link.limits ? link.minimumTravel : -0.5f;
            const f32 high = link.limits ? link.maximumTravel : 0.5f;
            const f32 reach = track ? std::max(-low, high) : (tie ? link.maximumLength : 0.0f);
            auto bounds = math::aabb::from_center_extents(centre, math::vec3(reach + 0.4f));
            bounds.expand(math::aabb::from_center_extents(pose->pivot, math::vec3(0.2f)));
            if (!sink.sees(bounds)) {
                return shape_drawn::NOTHING;
            }
            const auto tick = [&](const math::vec3 &at, const math::vec3 &direction) {
                return sink.line(at - direction * 0.1f, at + direction * 0.1f, MARK);
            };
            if (tie) {
                const auto direction = math::safe_normalize(pose->pivot - centre, -axis);
                const auto across = math::safe_normalize(glm::cross(direction, normal), side);
                return drawn_if(sink.line(centre, pose->pivot, MARK) && tick(pose->pivot, normal) &&
                  tick(centre + direction * link.maximumLength, across) &&
                  (link.minimumLength == link.maximumLength || tick(centre + direction * link.minimumLength, across)));
            }
            if (track) {
                const auto start = centre + axis * low;
                const auto end = centre + axis * high;
                return drawn_if(sink.line(start, end, MARK) && tick(pose->pivot, side) &&
                  (!link.limits || (tick(start, normal) && tick(end, normal))));
            }
            if (link.kind == physics::joint_kind::FIXED) {
                return drawn_if(tick(centre, axis) && tick(centre, normal) && tick(centre, side));
            }
            constexpr f32 TURN = 2.0f * std::numbers::pi_v<f32>;
            const auto radial = [&](f32 angle) {
                const auto ray = normal * std::cos(angle) + side * std::sin(angle);
                return sink.line(centre, centre + ray * 0.3f, MARK);
            };
            return drawn_if(sink.line(centre - axis * 0.35f, centre + axis * 0.35f, MARK) &&
              (!link.limits || (radial(link.minimumAngle) && radial(link.maximumAngle))) &&
              emit_arc(math::mat4(1.0f), centre, normal, side, 0.3f, link.limits ? link.minimumAngle / TURN : 0.0f,
                link.limits ? link.maximumAngle / TURN : 1.0f, MARK, sink));
        }
#endif
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // overlay_line_sink

    overlay_line_sink::overlay_line_sink() = default;

    overlay_line_sink::~overlay_line_sink() = default;

    bool overlay_line_sink::fading_line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark) {
        return line(from, to, mark);
    }

    f32 overlay_line_sink::pixel_size(const math::vec3 &) const {
        return 0.01f;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // convex_hull_cache

    convex_hull_cache::convex_hull_cache() = default;

    convex_hull_cache::~convex_hull_cache() = default;

    void convex_hull_cache::begin_frame() noexcept {
        ++mFrame;
        mBuildsThisFrame = 0;
        mWaiting = 0;
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    const physics::convex_hull_outline *convex_hull_cache::outline_of(
      const assets::asset_ref<physics::collision_mesh_asset> &mesh,
      f32 convexRadius
    ) {
        const physics::collision_mesh_asset *loaded = mesh.get();
        if (loaded == nullptr) {
            return nullptr;
        }
        ++mUses;
        const u32 version = mesh.version();
        // The radius by its bits: a radius that is not a number still finds its hull again.
        const u32 radiusBits = std::bit_cast<u32>(convexRadius);
        for (entry &kept : mEntries) {
            const bool same = kept.mesh == mesh.id() && kept.version == version &&
              std::bit_cast<u32>(kept.convexRadius) == radiusBits;
            if (same) {
                kept.lastUsed = mUses;
                kept.lastFrame = mFrame;
                return kept.outline.has_value() ? &*kept.outline : nullptr;
            }
        }
        if (mBuildsThisFrame >= MAX_HULL_BUILDS_PER_FRAME) {
            ++mWaiting;
            return nullptr;
        }

        // Where the cache is full, the entry drawn longest ago takes the new hull, never one this frame drew: the walk
        // draws the same colliders in the same order every frame, so evicting one it drew already would only have it
        // built again further on, and a frame that shows more hulls than the cache holds would build them forever.
        entry *slot = nullptr;
        if (mEntries.size() < MAX_CACHED_HULLS) {
            slot = &mEntries.emplace_back();
        } else {
            for (entry &kept : mEntries) {
                const bool evictable = kept.lastFrame != mFrame;
                if (evictable && (slot == nullptr || kept.lastUsed < slot->lastUsed)) {
                    slot = &kept;
                }
            }
            if (slot == nullptr) {
                ++mWaiting;
                return nullptr;
            }
        }
        ++mBuildsThisFrame;
        ++mBuilds;
        core::result<physics::convex_hull_outline> built = physics::outline_convex_hull(*loaded, convexRadius);
        slot->mesh = mesh.id();
        slot->version = version;
        slot->convexRadius = convexRadius;
        slot->lastUsed = mUses;
        slot->lastFrame = mFrame;
        slot->outline = built.has_value() ? std::optional(std::move(built).value()) : std::nullopt;
        return slot->outline.has_value() ? &*slot->outline : nullptr;
    }

    usize convex_hull_cache::size() const noexcept {
        return mEntries.size();
    }
#else
    usize convex_hull_cache::size() const noexcept {
        return 0;
    }
#endif

    /*===========================================================================*/
    /*===========================================================================*/
    // Shapes

    bool emit_box(
      const math::mat4 &worldFromBox,
      const math::vec3 &halfExtents,
      overlay_mark mark,
      overlay_line_sink &sink
    ) {
        std::array<math::vec3, 8> corners = {};
        for (u32 corner = 0; corner < corners.size(); ++corner) {
            const math::vec3 local(
              (corner & 1u) != 0 ? halfExtents.x : -halfExtents.x,
              (corner & 2u) != 0 ? halfExtents.y : -halfExtents.y,
              (corner & 4u) != 0 ? halfExtents.z : -halfExtents.z
            );
            corners[corner] = placed(worldFromBox, local);
        }
        // The corners differ in one bit along an edge: x (1), y (2) or z (4).
        for (u32 corner = 0; corner < corners.size(); ++corner) {
            for (const u32 axis : {1u, 2u, 4u}) {
                if ((corner & axis) != 0) {
                    continue;
                }
                if (!sink.line(corners[corner], corners[corner | axis], mark)) {
                    return false;
                }
            }
        }
        return true;
    }

    bool emit_aabb(const math::aabb &bounds, overlay_mark mark, overlay_line_sink &sink) {
        if (!bounds.is_valid()) {
            return true;
        }
        const math::mat4 worldFromBox = glm::translate(math::mat4(1.0f), bounds.center());
        return emit_box(worldFromBox, bounds.extents(), mark, sink);
    }

    bool emit_sphere(const math::mat4 &worldFromSphere, f32 radius, overlay_mark mark, overlay_line_sink &sink) {
        const math::vec3 x(1.0f, 0.0f, 0.0f);
        const math::vec3 y(0.0f, 1.0f, 0.0f);
        const math::vec3 z(0.0f, 0.0f, 1.0f);
        const math::vec3 centre(0.0f);
        return emit_arc(worldFromSphere, centre, x, y, radius, 0.0f, 1.0f, mark, sink) &&
          emit_arc(worldFromSphere, centre, y, z, radius, 0.0f, 1.0f, mark, sink) &&
          emit_arc(worldFromSphere, centre, z, x, radius, 0.0f, 1.0f, mark, sink);
    }

    bool emit_capsule(
      const math::mat4 &worldFromCapsule,
      f32 radius,
      f32 halfHeight,
      overlay_mark mark,
      overlay_line_sink &sink
    ) {
        const math::vec3 x(1.0f, 0.0f, 0.0f);
        const math::vec3 y(0.0f, 1.0f, 0.0f);
        const math::vec3 z(0.0f, 0.0f, 1.0f);
        const math::vec3 top(0.0f, halfHeight, 0.0f);
        const math::vec3 bottom(0.0f, -halfHeight, 0.0f);
        // Where the half spheres meet the cylinder.
        if (!emit_arc(worldFromCapsule, top, z, x, radius, 0.0f, 1.0f, mark, sink) ||
            !emit_arc(worldFromCapsule, bottom, z, x, radius, 0.0f, 1.0f, mark, sink)) {
            return false;
        }
        // The outline in the XY and ZY planes, run around once: the top half circle over its centre, down the far
        // side, the bottom half circle under its own, and up the near side, so a dashed outline runs on around it.
        for (const math::vec3 &side : {x, z}) {
            const math::vec3 offset = side * radius;
            const bool outline = emit_arc(worldFromCapsule, top, side, y, radius, 0.0f, 0.5f, mark, sink) &&
              sink.line(placed(worldFromCapsule, top - offset), placed(worldFromCapsule, bottom - offset), mark) &&
              emit_arc(worldFromCapsule, bottom, side, y, radius, 0.5f, 1.0f, mark, sink) &&
              sink.line(placed(worldFromCapsule, bottom + offset), placed(worldFromCapsule, top + offset), mark);
            if (!outline) {
                return false;
            }
        }
        return true;
    }

    bool emit_mesh(
      const math::mat4 &worldFromMesh,
      std::span<const math::vec3> positions,
      std::span<const u32> indices,
      overlay_mark mark,
      overlay_line_sink &sink
    ) {
        const usize vertexCount = positions.size();
        for (usize first = 0; first + 3 <= indices.size(); first += 3) {
            const u32 a = indices[first];
            const u32 b = indices[first + 1];
            const u32 c = indices[first + 2];
            if (a >= vertexCount || b >= vertexCount || c >= vertexCount) {
                continue;
            }
            const math::vec3 pointA = placed(worldFromMesh, positions[a]);
            const math::vec3 pointB = placed(worldFromMesh, positions[b]);
            const math::vec3 pointC = placed(worldFromMesh, positions[c]);
            const bool taken = sink.line(pointA, pointB, mark) && sink.line(pointB, pointC, mark) &&
              sink.line(pointC, pointA, mark);
            if (!taken) {
                return false;
            }
        }
        return true;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Walks

    pick_components overlay_pick_components(const scene::scene &scene) noexcept {
        pick_components ids = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const ecs::component_registry &registry = scene.world().registry();
        ids.mesh = registry.find(MESH_RENDERER_ID);
        ids.sprite = registry.find(SPRITE_ID);
        ids.camera = registry.find(CAMERA_ID);
        ids.light = registry.find(LIGHT_ID);
        ids.skylight = registry.find(SKYLIGHT_ID);
        ids.emitter = registry.find(EMITTER_ID);
#else
        (void) scene;
#endif
        return ids;
    }

    overlay_walk emit_bounds(scene::scene &scene, const selection_set &selection, overlay_line_sink &sink) {
        overlay_walk walk = {};
        const pick_components pickable = overlay_pick_components(scene);
        const std::array<ecs::component_id, 6> kinds = {
            pickable.mesh,
            pickable.sprite,
            pickable.camera,
            pickable.light,
            pickable.skylight,
            pickable.emitter,
        };
        walk.complete = for_each_entity_with(scene, kinds, walk, [&](ecs::entity entity) {
            const std::optional<math::aabb> bounds = pick_bounds(scene, pickable, entity);
            if (!bounds.has_value() || !bounds->is_valid() || !sink.sees(*bounds)) {
                return true;
            }
            const std::optional<core::uuid> guid = scene.guid_of(entity);
            const bool selected = guid.has_value() && selection.contains(*guid);
            if (!emit_aabb(*bounds, selected ? overlay_mark::SELECTED_BOUNDS : overlay_mark::BOUNDS, sink)) {
                return false;
            }
            ++walk.shapes;
            return true;
        });
        return walk;
    }

    overlay_walk emit_colliders(
      scene::scene &scene, convex_hull_cache &hulls, overlay_line_sink &sink, const physics::physics_world *simulation
    ) {
        overlay_walk walk = {};
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        const ecs::world &world = scene.world();
        body_components ids = {};
        ids.box = component_of<physics::box_collider>(world);
        ids.sphere = component_of<physics::sphere_collider>(world);
        ids.capsule = component_of<physics::capsule_collider>(world);
        ids.convex = component_of<physics::convex_collider>(world);
        ids.mesh = component_of<physics::mesh_collider>(world);
        ids.body = component_of<physics::rigid_body>(world);
        ids.character = component_of<physics::character_controller>(world);
        const auto joint = component_of<physics::joint>(world);
        const std::array<ecs::component_id, 6> kinds = {
            ids.box,
            ids.sphere,
            ids.capsule,
            ids.convex,
            ids.mesh,
            ids.character,
        };
        bool waits = false;
        const auto collider = [&](ecs::entity entity) {
            if (!scene.is_active(entity)) {
                return true;
            }
            const std::optional<math::transform> pose = body_pose(world, entity);
            if (!pose.has_value()) {
                return true;
            }
            // As physics_world::create_body: a character is its capsule, whatever colliders it has.
            const auto *character = read<physics::character_controller>(world, entity, ids.character);
            shape_drawn drawn = shape_drawn::NOTHING;
            if (character != nullptr) {
                drawn = emit_character(*character, *pose, sink);
            } else {
                const auto colliders = colliders_of(world, entity, ids);
                const auto part = physics::plan_child_colliders(world, entity, colliders);
                // In Play the whole assembly waits for first creation. Later edits can leave
                // working shapes installed while an individual mesh is still loading.
                if (part.joined && !part.invalid && (simulation == nullptr || simulation->has_body(part.owner))) {
                    const auto owner = body_pose(world, part.owner);
                    if (owner.has_value()) {
                        auto solids = colliders.matching(false);
                        if (simulation != nullptr) {
                            omit_unavailable(solids, part.motion);
                        }
                        const auto plan = physics::plan_collider_body(solids, part.motion, part.scale);
                        math::transform relative = {};
                        relative.position = part.position;
                        relative.rotation = part.rotation;
                        if (plan.scaled) {
                            relative.scale = part.scale;
                        }
                        const auto placement = unscaled_matrix(*owner) * relative.to_matrix();
                        drawn = emit_body(solids, plan, placement, hulls, sink, waits);
                    }
                }
                if (drawn != shape_drawn::STOPPED && (!part.joined || part.sensor)) {
                    auto local = part.joined ? colliders.matching(true) : colliders;
                    const auto *body = read<physics::rigid_body>(world, entity, ids.body);
                    const auto motion = body == nullptr ? physics::motion_type::STATIC : body->motionType;
                    auto plan = physics::plan_collider_body(local, motion, pose->scale);
                    const bool live = simulation != nullptr && (body != nullptr || plan.pending)
                      && simulation->has_body(entity);
                    if (body != nullptr && simulation != nullptr && !live && world.has<scene::children>(entity)) {
                        return true;
                    }
                    // A live body can keep its working shapes even after the last joined child goes.
                    if (plan.pending && live) {
                        omit_unavailable(local, motion);
                        plan = physics::plan_collider_body(local, motion, pose->scale);
                    }
                    const auto placement = plan.scaled ? pose->to_matrix() : unscaled_matrix(*pose);
                    const auto own = emit_body(local, plan, placement, hulls, sink, waits);
                    if (own != shape_drawn::NOTHING) {
                        drawn = own;
                    }
                }
            }
            if (drawn == shape_drawn::STOPPED) {
                return false;
            }
            walk.shapes += drawn == shape_drawn::DRAWN ? 1 : 0;
            return true;
        };
        usize remaining = MAX_OVERLAY_ENTITIES;
        const auto connection = [&](ecs::entity entity) {
            const auto *link = read<physics::joint>(world, entity, joint);
            if (link == nullptr || !scene.is_active(entity)) {
                return true;
            }
            const auto pose = body_pose(world, entity);
            if (!pose.has_value()) {
                return true;
            }
            const auto mark = emit_joint(scene, entity, *link, ids, *pose, simulation, sink, remaining);
            walk.shapes += mark == shape_drawn::DRAWN ? 1 : 0;
            return mark != shape_drawn::STOPPED && remaining != 0;
        };
        // A joint arc can cost more than two boxes. Give colliders first use of both budgets.
        const std::array<ecs::component_id, 1> links = {joint};
        walk.complete = for_each_entity_with(scene, kinds, walk, collider) &&
          for_each_entity_with(scene, links, walk, connection) && !waits;
#else
        (void) scene;
        (void) hulls;
        (void) simulation;
        (void) sink;
#endif
        return walk;
    }
}
