#include "physics/shape_builder.h"

#include "physics/collision_mesh_internal.h"
#include "physics/jolt_conversions.h"

#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/physics/log_category.h"

#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/core/math/math_utils.h"
#include "conjure/scene/entity_label.h"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ScaleHelpers.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <string>
#include <utility>

namespace conjure::physics {

namespace {

    /// <summary>
    /// One collider turned into a leaf: the shape plus its placement inside the entity.
    /// </summary>
    struct leaf {
        JPH::RefConst<JPH::Shape> shape = {};
        math::vec3 offset = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        u64 key = 0;
        one_way_face face = one_way_face::OFF;
        leaf_kind kind = leaf_kind::BOX;
    };

    [[nodiscard]] math::vec3 normal_of(one_way_face face) {
        switch (face) {
            case one_way_face::UP: return {0.0f, 1.0f, 0.0f};
            case one_way_face::DOWN: return {0.0f, -1.0f, 0.0f};
            case one_way_face::RIGHT: return {1.0f, 0.0f, 0.0f};
            case one_way_face::LEFT: return {-1.0f, 0.0f, 0.0f};
            case one_way_face::FORWARD: return {0.0f, 0.0f, -1.0f};
            case one_way_face::BACK: return {0.0f, 0.0f, 1.0f};
            default: return math::vec3(0.0f);
        }
    }

    /// <summary>
    /// Accumulates the cache key of a leaf from its kind and dimensions (float bits, so equal values
    /// hash equal).
    /// </summary>
    class key_builder {
        private:
            u64 mHash = core::hash::FNV1A64_OFFSET_BASIS;

        public:
            void add(u8 value) noexcept {
                mHash = core::hash::fnv1a64_step(mHash, value);
            }

            void add(u32 value) noexcept {
                for (u32 shift = 0; shift < 32; shift += 8) {
                    add(static_cast<u8>((value >> shift) & 0xFFu));
                }
            }

            void add(u64 value) noexcept {
                add(static_cast<u32>(value & 0xFFFFFFFFu));
                add(static_cast<u32>(value >> 32));
            }

            void add(f32 value) noexcept {
                add(std::bit_cast<u32>(value));
            }

            void add(const math::vec3 &value) noexcept {
                add(value.x);
                add(value.y);
                add(value.z);
            }

            void add(const math::quat &value) noexcept {
                add(value.x);
                add(value.y);
                add(value.z);
                add(value.w);
            }

            void add(bool value) noexcept {
                add(static_cast<u8>(value ? 1 : 0));
            }

            void add(const core::uuid &value) noexcept {
                add(value.high());
                add(value.low());
            }

            [[nodiscard]] u64 value() const noexcept {
                return mHash;
            }
    };

    [[nodiscard]] bool is_identity_placement(const math::vec3 &offset, const math::quat &rotation) noexcept {
        return math::nearly_zero(offset) && math::same_rotation(rotation, math::quat(1.0f, 0.0f, 0.0f, 0.0f));
    }

    [[nodiscard]] bool is_unit_scale(const math::vec3 &scale) noexcept {
        return math::nearly_equal(scale, math::vec3(1.0f), 1.0e-6f);
    }

    [[nodiscard]] f32 min_component(const math::vec3 &value) noexcept {
        return std::min(value.x, std::min(value.y, value.z));
    }

    [[nodiscard]] core::log_label label_of(const shape_build_input &input) {
        return input.world != nullptr ? scene::label_of(*input.world, input.entity) :
          core::log_label{.text = std::format("{}", input.entity)};
    }

    /// <summary>
    /// Finds or creates a leaf shape through the cache.
    /// </summary>
    template <typename Factory>
    [[nodiscard]] JPH::RefConst<JPH::Shape> cached_leaf(
      shape_cache &cache,
      u64 key,
      const shape_build_input &input,
      const char *what,
      Factory &&factory
    ) {
        JPH::RefConst<JPH::Shape> found = cache.find(key);
        if (found != nullptr) {
            return found;
        }
        const JPH::Shape::ShapeResult created = factory();
        if (created.HasError()) {
            if (!input.queryOnly) {
                CONJURE_LOG_WARN(
                  LOG_PHYSICS,
                  "entity {}: {} shape failed (SHAPE_CREATE_FAILED): {}",
                  label_of(input),
                  what,
                  created.GetError().c_str()
                );
            }
            return nullptr;
        }
        JPH::RefConst<JPH::Shape> shape(created.Get());
        cache.insert(key, shape);
        return shape;
    }

    void append_box(
      const shape_build_input &input,
      shape_cache &cache,
      std::array<leaf, 5> &leaves,
      usize &count
    ) {
        const box_collider &box = *input.box;
        const math::vec3 halfExtents = glm::max(glm::abs(box.halfExtents), math::vec3(1.0e-4f));
        const f32 convexRadius = std::min(JPH::cDefaultConvexRadius, min_component(halfExtents) * 0.5f);
        key_builder key = {};
        key.add(static_cast<u8>(leaf_kind::BOX));
        key.add(halfExtents);
        key.add(convexRadius);
        leaf &entry = leaves[count];
        entry.shape = cached_leaf(cache, key.value(), input, "box", [&]() {
            return JPH::BoxShapeSettings(jolt::to_jolt(halfExtents), convexRadius).Create();
        });
        if (entry.shape == nullptr) {
            return;
        }
        entry.face = box.oneWay;
        entry.kind = leaf_kind::BOX;
        entry.offset = box.offset;
        entry.rotation = box.rotation;
        entry.key = key.value();
        ++count;
    }

    void append_sphere(
      const shape_build_input &input,
      shape_cache &cache,
      std::array<leaf, 5> &leaves,
      usize &count
    ) {
        const sphere_collider &sphere = *input.sphere;
        const f32 radius = std::max(std::abs(sphere.radius), 1.0e-4f);
        key_builder key = {};
        key.add(static_cast<u8>(leaf_kind::SPHERE));
        key.add(radius);
        leaf &entry = leaves[count];
        entry.shape = cached_leaf(cache, key.value(), input, "sphere", [&]() {
            return JPH::SphereShapeSettings(radius).Create();
        });
        if (entry.shape == nullptr) {
            return;
        }
        entry.face = sphere.oneWay;
        entry.kind = leaf_kind::SPHERE;
        entry.offset = sphere.offset;
        entry.key = key.value();
        ++count;
    }

    void append_capsule(
      const shape_build_input &input,
      shape_cache &cache,
      std::array<leaf, 5> &leaves,
      usize &count
    ) {
        const capsule_collider &capsule = *input.capsule;
        const f32 radius = std::max(std::abs(capsule.radius), 1.0e-4f);
        const f32 halfHeight = std::max(std::abs(capsule.halfHeight), 1.0e-4f);
        key_builder key = {};
        key.add(static_cast<u8>(leaf_kind::CAPSULE));
        key.add(radius);
        key.add(halfHeight);
        leaf &entry = leaves[count];
        entry.shape = cached_leaf(cache, key.value(), input, "capsule", [&]() {
            return JPH::CapsuleShapeSettings(halfHeight, radius).Create();
        });
        if (entry.shape == nullptr) {
            return;
        }
        entry.face = capsule.oneWay;
        entry.kind = leaf_kind::CAPSULE;
        entry.offset = capsule.offset;
        entry.rotation = capsule.rotation;
        entry.key = key.value();
        ++count;
    }

    void append_convex(
      const shape_build_input &input,
      shape_cache &cache,
      std::array<leaf, 5> &leaves,
      usize &count,
      shape_build_result &out
    ) {
        const convex_collider &convex = *input.convex;
        if (convex.mesh.id().is_null()) {
            return;
        }
        const collision_mesh_asset *mesh = convex.mesh.get();
        if (mesh == nullptr) {
            // build_shape checked that the asset is loaded before building any leaf.
            return;
        }
        out.convexAsset = convex.mesh.id();
        const f32 convexRadius = std::max(convex.convexRadius, 0.0f);
        key_builder key = {};
        key.add(static_cast<u8>(leaf_kind::CONVEX));
        key.add(convex.mesh.id());
        key.add(convex.mesh.version());
        key.add(convexRadius);
        leaf &entry = leaves[count];
        JPH::RefConst<JPH::Shape> found = cache.find(key.value());
        if (found == nullptr) {
            core::result<JPH::RefConst<JPH::Shape>> built = detail::build_convex_shape(*mesh, convexRadius);
            if (!built.has_value()) {
                if (!input.queryOnly) {
                    CONJURE_LOG_WARN(
                      LOG_PHYSICS, "entity {}, mesh {}: {}. For a thin piece try a Box Collider.",
                      label_of(input), convex.mesh.id().to_string(), built.get_error().to_string()
                    );
                }
                return;
            }
            found = std::move(built).value();
            cache.insert(key.value(), found);
        }
        entry.shape = found;
        entry.face = convex.oneWay;
        entry.kind = leaf_kind::CONVEX;
        entry.offset = convex.offset;
        entry.rotation = convex.rotation;
        entry.key = key.value();
        ++count;
    }

    void append_mesh(
      const shape_build_input &input,
      std::array<leaf, 5> &leaves,
      usize &count,
      shape_build_result &out
    ) {
        const mesh_collider &meshCollider = *input.mesh;
        if (meshCollider.mesh.id().is_null()) {
            return;
        }
        if (input.motion == motion_type::DYNAMIC) {
            if (!input.queryOnly) {
                CONJURE_LOG_WARN(
                  LOG_PHYSICS,
                  "entity {}: mesh_collider on a DYNAMIC body is ignored (UNSUPPORTED_SHAPE_FOR_MOTION). "
                  "Add a Convex Collider or a box, sphere, or capsule to this object, or set Collision to Simplified, "
                  "click Apply, and place the model again.",
                  label_of(input)
                );
            }
            return;
        }
        const collision_mesh_asset *mesh = meshCollider.mesh.get();
        if (mesh == nullptr || mesh->shapes() == nullptr || mesh->shapes()->meshShape == nullptr) {
            // build_shape checked that the asset is loaded before building any leaf.
            return;
        }
        out.meshAsset = meshCollider.mesh.id();
        leaf &entry = leaves[count];
        entry.face = meshCollider.oneWay;
        entry.kind = leaf_kind::MESH;
        entry.shape = mesh->shapes()->meshShape;
        key_builder key = {};
        key.add(static_cast<u8>(leaf_kind::MESH));
        key.add(meshCollider.mesh.id());
        key.add(meshCollider.mesh.version());
        entry.key = key.value();
        ++count;
    }

    /// <summary>
    /// True when a convex or mesh collider that would be built references an asset that is not loaded yet.
    /// A mesh_collider on a dynamic body is dropped anyway, so its asset does not count.
    /// </summary>
    [[nodiscard]] bool asset_pending(const shape_build_input &input) noexcept {
        if (input.convex != nullptr && !input.convex->mesh.id().is_null() && input.convex->mesh.get() == nullptr) {
            return true;
        }
        if (input.mesh == nullptr || input.mesh->mesh.id().is_null() || input.motion == motion_type::DYNAMIC) {
            return false;
        }
        const collision_mesh_asset *mesh = input.mesh->mesh.get();
        return mesh == nullptr || mesh->shapes() == nullptr || mesh->shapes()->meshShape == nullptr;
    }

    /// <summary>
    /// The number of colliders that have something to build once no asset is pending: every box, sphere and
    /// capsule, a convex_collider that names an asset, and a mesh_collider that names one on a body that is
    /// not DYNAMIC. One of them that makes no leaf was refused by Jolt.
    /// </summary>
    [[nodiscard]] usize buildable_count(const shape_build_input &input) noexcept {
        usize count = 0;
        count += input.box != nullptr ? 1u : 0u;
        count += input.sphere != nullptr ? 1u : 0u;
        count += input.capsule != nullptr ? 1u : 0u;
        count += input.convex != nullptr && !input.convex->mesh.id().is_null() ? 1u : 0u;
        const bool meshBuilds = input.mesh != nullptr && !input.mesh->mesh.id().is_null()
          && input.motion != motion_type::DYNAMIC;
        count += meshBuilds ? 1u : 0u;
        return count;
    }

    /// <summary>
    /// Counts the colliders present and those marked as a trigger.
    /// </summary>
    void gather_trigger_flags(const shape_build_input &input, u32 &triggers, u32 &colliders) noexcept {
        const auto count = [&](bool present, bool trigger) {
            if (!present) {
                return;
            }
            ++colliders;
            if (trigger) {
                ++triggers;
            }
        };
        count(input.box != nullptr, input.box != nullptr && input.box->isTrigger);
        count(input.sphere != nullptr, input.sphere != nullptr && input.sphere->isTrigger);
        count(input.capsule != nullptr, input.capsule != nullptr && input.capsule->isTrigger);
        count(input.convex != nullptr, input.convex != nullptr && input.convex->isTrigger);
        count(input.mesh != nullptr, input.mesh != nullptr && input.mesh->isTrigger);
    }

    /// <summary>
    /// True when a leaf can carry 'scale' in its own space (its Shape::IsValidScale): no zero component, and a sphere
    /// or a capsule only a uniform one.
    /// </summary>
    [[nodiscard]] bool leaf_takes_scale(leaf_kind kind, JPH::Vec3Arg scale) noexcept {
        if (JPH::ScaleHelpers::IsZeroScale(scale)) {
            return false;
        }
        const bool round = kind == leaf_kind::SPHERE || kind == leaf_kind::CAPSULE;
        return !round || JPH::ScaleHelpers::IsUniformScale(scale.Abs());
    }

    /// <summary>
    /// True when a leaf placed by 'rotation' inside a compound can carry the compound's 'scale' (its SubShape's
    /// IsValidScale, then the leaf's own with the scale turned into its space, as CompoundShape::IsValidScale asks).
    /// </summary>
    [[nodiscard]] bool compound_leaf_takes_scale(
      leaf_kind kind,
      const math::quat &rotation,
      JPH::Vec3Arg scale
    ) noexcept {
        const JPH::Quat turn = jolt::to_jolt(rotation);
        const bool unturned = turn.IsClose(JPH::Quat::sIdentity()) || turn.IsClose(-JPH::Quat::sIdentity());
        if (unturned || JPH::ScaleHelpers::IsUniformScale(scale)) {
            return leaf_takes_scale(kind, scale);
        }
        if (!JPH::ScaleHelpers::CanScaleBeRotated(turn, scale)) {
            return false;
        }
        return leaf_takes_scale(kind, JPH::ScaleHelpers::RotateScale(turn, scale));
    }
}

collider_body_plan plan_collider_body(
  const collider_set &colliders,
  motion_type motion,
  const math::vec3 &scale
) noexcept {
    shape_build_input input = {};
    input.motion = motion;
    input.scale = scale;
    input.box = colliders.box;
    input.sphere = colliders.sphere;
    input.capsule = colliders.capsule;
    input.convex = colliders.convex;
    input.mesh = colliders.mesh;

    // The decisions build_shape makes before it builds anything, in its order and from its own helpers.
    collider_body_plan plan = {};
    u32 triggers = 0;
    u32 count = 0;
    gather_trigger_flags(input, triggers, count);
    if (count == 0) {
        return plan;
    }
    plan.pending = asset_pending(input);
    if (plan.pending) {
        return plan;
    }
    plan.isTrigger = triggers == count;
    plan.box = colliders.box != nullptr && collider_rotation(colliders.box->rotation).has_value();
    plan.sphere = colliders.sphere != nullptr;
    plan.capsule = colliders.capsule != nullptr && collider_rotation(colliders.capsule->rotation).has_value();
    plan.convex = colliders.convex != nullptr && !colliders.convex->mesh.id().is_null()
      && collider_rotation(colliders.convex->rotation).has_value();
    plan.mesh = colliders.mesh != nullptr && !colliders.mesh->mesh.id().is_null() && motion != motion_type::DYNAMIC;
    if (is_unit_scale(scale)) {
        return plan;
    }

    // The kept leaves in the builder's order, each with its placement in the body: a sphere is never turned, and a
    // mesh collider lies at the body's origin.
    struct planned_leaf {
        leaf_kind kind = leaf_kind::BOX;
        math::vec3 offset = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
    };
    std::array<planned_leaf, 5> leaves = {};
    usize leafCount = 0;
    const auto add = [&](leaf_kind kind, const math::vec3 &offset, const math::quat &rotation) {
        leaves[leafCount] = planned_leaf{kind, offset, *collider_rotation(rotation)};
        ++leafCount;
    };
    if (plan.box) {
        add(leaf_kind::BOX, colliders.box->offset, colliders.box->rotation);
    }
    if (plan.sphere) {
        add(leaf_kind::SPHERE, colliders.sphere->offset, math::quat(1.0f, 0.0f, 0.0f, 0.0f));
    }
    if (plan.capsule) {
        add(leaf_kind::CAPSULE, colliders.capsule->offset, colliders.capsule->rotation);
    }
    if (plan.convex) {
        add(leaf_kind::CONVEX, colliders.convex->offset, colliders.convex->rotation);
    }
    if (plan.mesh) {
        add(leaf_kind::MESH, math::vec3(0.0f), math::quat(1.0f, 0.0f, 0.0f, 0.0f));
    }
    if (leafCount == 0) {
        return plan;
    }

    // As build_shape asks the shape it built: a single leaf at the origin is the shape, anything else a compound.
    const JPH::Vec3 joltScale = jolt::to_jolt(scale);
    if (leafCount == 1 && is_identity_placement(leaves[0].offset, leaves[0].rotation)) {
        plan.scaled = leaf_takes_scale(leaves[0].kind, joltScale);
        return plan;
    }
    if (JPH::ScaleHelpers::IsZeroScale(joltScale)) {
        plan.scaled = false;
        return plan;
    }
    for (usize index = 0; index < leafCount; ++index) {
        if (!compound_leaf_takes_scale(leaves[index].kind, leaves[index].rotation, joltScale)) {
            plan.scaled = false;
            return plan;
        }
    }
    return plan;
}

u64 collider_signature(const shape_build_input &input) noexcept {
    // A kind's tag goes in only when the entity has that collider, so a removed collider and one whose
    // fields were all zeroed do not hash alike.
    key_builder key = {};
    if (input.box != nullptr) {
        key.add(static_cast<u8>(leaf_kind::BOX));
        key.add(input.box->halfExtents);
        key.add(input.box->offset);
        key.add(input.box->rotation);
        key.add(input.box->isTrigger);
        key.add(static_cast<u8>(input.box->oneWay));
    }
    if (input.sphere != nullptr) {
        key.add(static_cast<u8>(leaf_kind::SPHERE));
        key.add(input.sphere->radius);
        key.add(input.sphere->offset);
        key.add(input.sphere->isTrigger);
        key.add(static_cast<u8>(input.sphere->oneWay));
    }
    if (input.capsule != nullptr) {
        key.add(static_cast<u8>(leaf_kind::CAPSULE));
        key.add(input.capsule->radius);
        key.add(input.capsule->halfHeight);
        key.add(input.capsule->offset);
        key.add(input.capsule->rotation);
        key.add(input.capsule->isTrigger);
        key.add(static_cast<u8>(input.capsule->oneWay));
    }
    if (input.convex != nullptr) {
        key.add(static_cast<u8>(leaf_kind::CONVEX));
        key.add(input.convex->mesh.id());
        key.add(input.convex->offset);
        key.add(input.convex->rotation);
        key.add(input.convex->convexRadius);
        key.add(input.convex->isTrigger);
        key.add(static_cast<u8>(input.convex->oneWay));
    }
    if (input.mesh != nullptr) {
        key.add(static_cast<u8>(leaf_kind::MESH));
        key.add(input.mesh->mesh.id());
        key.add(input.mesh->isTrigger);
        key.add(static_cast<u8>(input.mesh->oneWay));
    }
    return key.value();
}

shape_build_result build_shape(const shape_build_input &input, shape_cache &cache) {
    shape_build_result out = {};
    u32 triggers = 0;
    u32 colliders = 0;
    gather_trigger_flags(input, triggers, colliders);
    out.hasCollider = colliders > 0;
    if (colliders == 0) {
        return out;
    }
    // Before anything is built or logged: a body waiting for an asset is retried every push until it loads,
    // and building the other leaves (or repeating the collider warnings) each time would be wasted.
    out.pendingAsset = asset_pending(input);
    if (out.pendingAsset) {
        return out;
    }
    if (triggers == colliders) {
        out.isTrigger = true;
    } else if (!input.queryOnly && triggers > 0) {
        CONJURE_LOG_WARN(
          LOG_PHYSICS,
          "entity {}: colliders disagree on isTrigger (MIXED_TRIGGER_FLAGS); the body is not a trigger",
          label_of(input)
        );
    }

    std::array<leaf, 5> leaves = {};
    usize leafCount = 0;
    if (input.box != nullptr) {
        append_box(input, cache, leaves, leafCount);
    }
    if (input.sphere != nullptr) {
        append_sphere(input, cache, leaves, leafCount);
    }
    if (input.capsule != nullptr) {
        append_capsule(input, cache, leaves, leafCount);
    }
    if (input.convex != nullptr) {
        append_convex(input, cache, leaves, leafCount, out);
    }
    if (input.mesh != nullptr) {
        append_mesh(input, leaves, leafCount, out);
    }
    // Drop only misplaced leaves, before either the identity shortcut or the compound sees them.
    usize kept = 0;
    for (usize index = 0; index < leafCount; ++index) {
        const auto rotation = collider_rotation(leaves[index].rotation);
        if (rotation) {
            if (kept != index) {
                leaves[kept] = std::move(leaves[index]);
            }
            leaves[kept].rotation = *rotation;
            ++kept;
        }
    }
    if (kept != leafCount) {
        if (!input.queryOnly) {
            CONJURE_LOG_WARN(LOG_PHYSICS, "entity {}: collider placement ignored (INVALID_ROTATION)", label_of(input));
        }
        leafCount = kept;
    }
    out.refused = leafCount < buildable_count(input);
    if (leafCount == 0) {
        return out;
    }

    JPH::RefConst<JPH::Shape> shape = {};
    if (leafCount == 1 && is_identity_placement(leaves[0].offset, leaves[0].rotation)) {
        shape = leaves[0].shape;
        out.leafKey = leaves[0].key;
    } else {
        JPH::StaticCompoundShapeSettings compound = {};
        for (usize index = 0; index < leafCount; ++index) {
            compound.AddShape(
              jolt::to_jolt(leaves[index].offset),
              jolt::to_jolt(leaves[index].rotation),
              leaves[index].shape,
              static_cast<u32>(index)
            );
        }
        const JPH::Shape::ShapeResult created = compound.Create();
        if (created.HasError()) {
            if (!input.queryOnly) {
                CONJURE_LOG_WARN(
                  LOG_PHYSICS,
                  "entity {}: compound shape failed (SHAPE_CREATE_FAILED): {}",
                  label_of(input),
                  created.GetError().c_str()
                );
            }
            out.refused = true;
            return out;
        }
        shape = created.Get();
    }

    const auto *unscaled = shape.GetPtr();
    if (!is_unit_scale(input.scale)) {
        const JPH::Vec3 scale = jolt::to_jolt(input.scale);
        if (!shape->IsValidScale(scale)) {
            if (!input.queryOnly) {
                CONJURE_LOG_WARN(
                  LOG_PHYSICS,
                  "entity {}: scale {} cannot be applied to its shape (INVALID_SHAPE_SCALE); built unscaled",
                  label_of(input),
                  input.scale
                );
            }
        } else {
            const JPH::Shape::ShapeResult scaled = JPH::ScaledShapeSettings(shape, scale).Create();
            if (scaled.HasError()) {
                if (!input.queryOnly) {
                    CONJURE_LOG_WARN(
                      LOG_PHYSICS,
                      "entity {}: scaled shape failed (INVALID_SHAPE_SCALE): {}; built unscaled",
                      label_of(input),
                      scaled.GetError().c_str()
                    );
                }
            } else {
                shape = scaled.Get();
                out.leafKey = 0;
            }
        }
    }
    // Jolt can reorder leaves when it builds a compound. Map its actual subshape bits back to the
    // authored leaf without changing shared cached shapes. A one-leaf compound has no index bits.
    const auto *compound = leafCount > 1 ? static_cast<const JPH::CompoundShape *>(unscaled) : nullptr;
    for (u32 i = 0; i < leafCount; ++i) {
        const leaf &piece = leaves[compound != nullptr ? compound->GetCompoundUserData(i) : 0];
        if (piece.face == one_way_face::OFF || piece.face > one_way_face::BACK || out.isTrigger) {
            continue;
        }
        const auto axis = normal_of(piece.face);
        const auto scale = shape == unscaled ? math::vec3(1.0f) : input.scale;
        one_way_surface face = {};
        face.part = input.entity;
        face.normal = glm::normalize((piece.rotation * axis) / scale);
        face.position = scale * piece.offset;
        face.rotation = piece.rotation;
        if (piece.kind != leaf_kind::MESH) {
            JPH::ConvexShape::SupportBuffer buffer;
            const auto *support = static_cast<const JPH::ConvexShape &>(*piece.shape).GetSupportFunction(
              JPH::ConvexShape::ESupportMode::IncludeConvexRadius, buffer, JPH::Vec3::sOne()
            );
            const auto highest = piece.shape->GetCenterOfMass() + support->GetSupport(jolt::to_jolt(axis));
            face.point = scale * (piece.offset + piece.rotation * jolt::from_jolt(highest));
        }
        face.kind = piece.kind;
        face.side = piece.face;
        if (compound != nullptr) {
            face.prepend(compound->GetSubShapeIDFromIndex(static_cast<int>(i), {}));
        }
        out.surfaces.push_back(face);
    }
    out.shape = shape;
    return out;
}
}
