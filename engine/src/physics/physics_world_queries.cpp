#include "physics/jolt_conversions.h"
#include "physics/jolt_layers.h"
#include "physics/one_way_geometry.h"
#include "physics/physics_world_internal.h"

#include "conjure/core/assert.h"
#include "conjure/core/math/math_utils.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CompoundShape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <variant>

namespace conjure::physics {

namespace {

    /// <summary>
    /// The longest ray or sweep a query casts: maxDistance is clamped to it, so an infinite one means unlimited
    /// instead of scaling the direction into infinities and NaNs.
    /// </summary>
    constexpr f32 MAX_RAY_DISTANCE = 1.0e6f;

} // namespace

// Resolve the outer compound only. Lower bits in the remainder can select a
// second collider on the object or a triangle, neither of which changes its identity.
[[nodiscard]] hit_part part_of(
  const part_table &table,
  const JPH::Body &body,
  JPH::SubShapeID id
) noexcept {
    const u64 owner = body.GetUserData();
    if (!table.empty()) {
        const auto found = table.find(owner);
        if (found != table.end()) {
            const auto &pieces = found->second.pieces;
            if (pieces.size() == 1) {
                // Jolt folds a single entry into a positioned shape.
                return {pieces.front().entity, 0, pieces.front().retired};
            }
            if (!pieces.empty() && body.GetShape()->GetSubType() == JPH::EShapeSubType::StaticCompound) {
                const auto *compound = static_cast<const JPH::CompoundShape *>(body.GetShape());
                // A character's previous support may predate a compound rebuild.
            if (!compound->IsSubShapeIDValid(id)) {
                return {ecs::entity::from_u64(owner), 0, true};
            }
            JPH::SubShapeID remainder = {};
                const auto index = compound->GetSubShapeIndexFromID(id, remainder);
                const u32 part = compound->GetCompoundUserData(index);
                if (part < pieces.size()) {
                    return {pieces[part].entity, part, pieces[part].retired};
                }
            }
        }
    }
    return {ecs::entity::from_u64(owner), 0};
}

namespace {

    /// <summary>
    /// Keeps the nearest ray hit per part that fits in the caller's span (raycast_all sorts them).
    /// The body under test is handed to OnBody with its lock held, so the normal and entity can be
    /// resolved right away. Once the span is full a hit replaces the farthest one kept and the early-out
    /// fraction follows the farthest kept, so the broad phase skips everything beyond it.
    /// </summary>
    class span_ray_collector final : public JPH::CastRayCollector {
        private:
            const part_table &mTable;
            ecs::entity mIgnoredPart = {};
            std::span<raycast_hit> mOut = {};
            const JPH::RRayCast *mRay = nullptr;
            const JPH::Body *mBody = nullptr;
            f32 mMaxDistance = 0.0f;
            u32 mCount = 0;
            u32 mBodyStart = 0;

        public:
            span_ray_collector(
              const part_table &table,
              ecs::entity ignoredPart,
              std::span<raycast_hit> out,
              const JPH::RRayCast &ray,
              f32 maxDistance
            ) noexcept :
                mTable(table),
                mIgnoredPart(ignoredPart),
                mOut(out),
                mRay(&ray),
                mMaxDistance(maxDistance) {}

            [[nodiscard]] u32 count() const noexcept {
                return mCount;
            }

            void OnBody(const JPH::Body &body) override {
                mBody = &body;
                mBodyStart = mCount;
            }

            void AddHit(const JPH::RayCastResult &result) override {
                if (mBody == nullptr) {
                    return;
                }
                const auto part = part_of(mTable, *mBody, result.mSubShapeID2);
                if (part.retired || part.entity == mIgnoredPart) {
                    return;
                }
                // Multiple triangles or colliders of one part share a slot, regardless of traversal order.
                const auto owner = ecs::entity::from_u64(mBody->GetUserData());
                // Until the span fills, this body's hits are contiguous. After eviction they can be anywhere.
                u32 slot = mCount == mOut.size() ? 0 : mBodyStart;
                while (slot < mCount && (mOut[slot].entity != owner || mOut[slot].part != part.entity)) {
                    ++slot;
                }
                if (slot == mOut.size()) {
                    slot = farthest();
                }
                if (slot < mCount && result.mFraction >= mOut[slot].fraction) {
                    return;
                }
                raycast_hit &hit = mOut[slot];
                const JPH::Vec3 point = mRay->GetPointOnRay(result.mFraction);
                hit.entity = owner;
                hit.part = part.entity;
                hit.point = jolt::from_jolt(point);
                hit.normal = jolt::from_jolt(mBody->GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point));
                hit.fraction = result.mFraction;
                hit.distance = result.mFraction * mMaxDistance;
                hit.layer = jolt::physics_layer_of(mBody->GetObjectLayer());
                hit.isTrigger = mBody->IsSensor();
                if (slot == mCount) {
                    ++mCount;
                }
                if (mCount == mOut.size()) {
                    // Only ever shrinks: the farthest kept hit is replaced by a nearer one or stays.
                    UpdateEarlyOutFraction(mOut[farthest()].fraction);
                }
            }

        private:
            [[nodiscard]] u32 farthest() const noexcept {
                u32 found = 0;
                for (u32 index = 1; index < mCount; ++index) {
                    if (mOut[index].fraction > mOut[found].fraction) {
                        found = index;
                    }
                }
                return found;
            }
    };

    /// <summary>
    /// One entity per overlapping body.
    /// </summary>
    class span_overlap_collector final : public JPH::CollideShapeCollector {
        private:
            const part_table &mTable;
            ecs::entity mIgnoredPart = {};
            std::span<ecs::entity> mOut = {};
            std::span<ecs::entity> mParts = {};
            u32 mFirst = 0;
            const JPH::Body *mBody = nullptr;
            bool mAddedCurrent = false;
            u32 mCount = 0;

        public:
            span_overlap_collector(
              const part_table &table,
              ecs::entity ignoredPart,
              std::span<ecs::entity> out,
              std::span<ecs::entity> parts
            ) noexcept :
                mTable(table),
                mIgnoredPart(ignoredPart),
                mOut(out),
                mParts(parts) {}

            [[nodiscard]] u32 count() const noexcept {
                return mCount;
            }

            void OnBody(const JPH::Body &body) override {
                mBody = &body;
                mAddedCurrent = false;
            }

            void AddHit(const JPH::CollideShapeResult &result) override {
                if (mBody == nullptr) {
                    return;
                }
                if (mAddedCurrent && (mFirst == 0 || mCount > mParts.size())) {
                    return;
                }
                const auto part = part_of(mTable, *mBody, result.mSubShapeID2);
                if (part.retired || part.entity == mIgnoredPart) {
                    return;
                }
                if (mAddedCurrent) {
                    // One overlap per owner, independent of Jolt's traversal order.
                    if (part.order < mFirst) {
                        mFirst = part.order;
                        mParts[mCount - 1] = part.entity;
                    }
                    return;
                }
                if (mCount >= mOut.size()) {
                    ForceEarlyOut();
                    return;
                }
                mOut[mCount] = ecs::entity::from_u64(mBody->GetUserData());
                if (mCount < mParts.size()) {
                    mFirst = part.order;
                    mParts[mCount] = part.entity;
                }
                ++mCount;
                mAddedCurrent = true;
            }
    };

    /// <summary>
    /// Shape cast hits with the entity resolved while each body is locked. distance is the
    /// fraction of the sweep times its length in metres (the clamped maxDistance).
    /// </summary>
    class sweep_collector final : public JPH::CastShapeCollector {
        private:
            const JPH::Body *mBody = nullptr;
            const part_table &mTable;
            ecs::entity mIgnoredPart = {};
            math::vec3 mBaseOffset = math::vec3(0.0f);
            f32 mDistance = 0.0f;
            std::span<shape_cast_hit> mOut = {};
            bool mClosest = false;
            bool mDepthOnly = false;
            bool mAtStart = false;
            u32 mCount = 0;

            static bool before(const shape_cast_hit &a, const shape_cast_hit &b) noexcept {
                const auto key = [](const shape_cast_hit &hit) {
                    return std::tuple(
                      hit.distance, -hit.penetrationDepth, hit.entity.to_u64(), hit.part.to_u64(),
                      hit.point.x, hit.point.y, hit.point.z, hit.normal.x, hit.normal.y, hit.normal.z
                    );
                };
                return key(a) < key(b);
            }

        public:
            sweep_collector(
              const part_table &table,
              ecs::entity ignoredPart,
              const math::vec3 &baseOffset,
              f32 distance,
              std::span<shape_cast_hit> out,
              bool closest
            ) noexcept :
                mTable(table),
                mIgnoredPart(ignoredPart),
                mBaseOffset(baseOffset),
                mDistance(distance),
                mOut(out),
                mClosest(closest) {}

            [[nodiscard]] u32 finish() {
                if (!mClosest) {
                    std::sort_heap(mOut.begin(), mOut.begin() + mCount, before);
                }
                return mCount;
            }

            void OnBody(const JPH::Body &body) override {
                mBody = &body;
            }

            [[nodiscard]] bool request_depths() {
                if (mClosest || !mAtStart) {
                    return false;
                }
                mDepthOnly = true;
                UpdateEarlyOutFraction(std::numeric_limits<f32>::min());
                return true;
            }

            void AddHit(const JPH::ShapeCastResult &result) override {
                if (mBody == nullptr || (mDepthOnly && result.mFraction > 0.0f)) {
                    return;
                }
                const f32 earlyOut = result.GetEarlyOutFraction();
                if (mClosest && mCount != 0 && earlyOut >= GetEarlyOutFraction()) {
                    return;
                }
                const auto part = part_of(mTable, *mBody, result.mSubShapeID2);
                if (part.retired || part.entity == mIgnoredPart) {
                    return;
                }
                mAtStart = mAtStart || result.mFraction == 0.0f;
                shape_cast_hit hit = {};
                hit.entity = ecs::entity::from_u64(mBody->GetUserData());
                hit.part = part.entity;
                hit.point = mBaseOffset + jolt::from_jolt(result.mContactPointOn2);
                hit.normal = -math::safe_normalize(
                  jolt::from_jolt(result.mPenetrationAxis),
                  math::vec3(0.0f, 1.0f, 0.0f)
                );
                hit.fraction = result.mFraction;
                hit.distance = result.mFraction * mDistance;
                // At a starting overlap the plain pass can measure an internal triangle. Keep its
                // hit as a fallback, but let a measured depth and normal win even for a shallow start.
                const bool unrefined = !mClosest && !mDepthOnly && result.mFraction == 0.0f;
                hit.penetrationDepth = unrefined ? 0.0f : result.mPenetrationDepth;
                hit.layer = jolt::physics_layer_of(mBody->GetObjectLayer());
                hit.isTrigger = mBody->IsSensor();
                if (mClosest) {
                    UpdateEarlyOutFraction(earlyOut);
                    mOut.front() = hit;
                    mCount = 1;
                    return;
                }

                // One mesh or compound part can yield many hits. Improve its slot in place
                // and restore the max heap before considering any other part for eviction.
                for (u32 i = 0; i < mCount; ++i) {
                    if (hit.entity == mOut[i].entity && hit.part == mOut[i].part) {
                        if (before(hit, mOut[i])) {
                            mOut[i] = hit;
                            std::make_heap(mOut.begin(), mOut.begin() + mCount, before);
                        }
                        return;
                    }
                }
                // Keep equal-distance candidates eligible even when the span is full. Traversal order
                // must not decide which part wins the last slot.
                if (mCount == mOut.size()) {
                    if (!before(hit, mOut.front())) {
                        return;
                    }
                    std::pop_heap(mOut.begin(), mOut.end(), before);
                    --mCount;
                }
                mOut[mCount++] = hit;
                std::push_heap(mOut.begin(), mOut.begin() + mCount, before);
            }
    };

    /// <summary>
    /// Runs 'callable' with an embedded (stack) Jolt shape built from the description.
    /// </summary>
    template <typename Callable>
    void with_embedded_shape(const cast_shape_desc &desc, Callable &&callable) {
        if (const sphere_shape_desc *sphere = std::get_if<sphere_shape_desc>(&desc)) {
            JPH::SphereShape shape(std::max(std::abs(sphere->radius), 1.0e-4f));
            shape.SetEmbedded();
            callable(shape);
            return;
        }
        if (const box_shape_desc *box = std::get_if<box_shape_desc>(&desc)) {
            const math::vec3 halfExtents = glm::max(glm::abs(box->halfExtents), math::vec3(1.0e-4f));
            const f32 convexRadius = std::min(
              JPH::cDefaultConvexRadius,
              std::min(halfExtents.x, std::min(halfExtents.y, halfExtents.z)) * 0.5f
            );
            JPH::BoxShape shape(jolt::to_jolt(halfExtents), convexRadius);
            shape.SetEmbedded();
            callable(shape);
            return;
        }
        const capsule_shape_desc &capsule = std::get<capsule_shape_desc>(desc);
        JPH::CapsuleShape shape(
          std::max(std::abs(capsule.halfHeight), 1.0e-4f),
          std::max(std::abs(capsule.radius), 1.0e-4f)
        );
        shape.SetEmbedded();
        callable(shape);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Queries

std::optional<raycast_hit> physics_world::raycast(
  const math::ray &ray,
  f32 maxDistance,
  const query_filter &filter
) const {
    const state &s = *mState;
    CONJURE_ASSERT(
      !s.busy.load(std::memory_order_acquire),
      "physics_world::raycast during a push, step or pull (STEP_IN_PROGRESS)"
    );
    if (s.busy.load(std::memory_order_acquire) || !(maxDistance > 0.0f)) {
        return std::nullopt;
    }
    if (!is_finite(ray.origin) || !is_finite(ray.direction)) {
        return std::nullopt;
    }
    const f32 distance = std::min(maxDistance, MAX_RAY_DISTANCE);
    const body_record *ignored = s.find_row(filter.ignore);
    const jolt::broad_phase_mask_filter broadPhase(filter);
    const jolt::layer_mask_object_filter objectLayers(filter);
    const jolt::query_body_filter bodies(ignored == nullptr ? JPH::BodyID() : ignored->bodyId, filter.includeTriggers);

    const math::vec3 direction = math::safe_normalize(ray.direction) * distance;
    const JPH::RRayCast cast(jolt::to_jolt(ray.origin), jolt::to_jolt(direction));
    // A joined child shares its owner's body. Keep searching past that piece even on a closest ray.
    if (!s.retiredGroups.empty()
      || (!filter.ignore.is_null() && s.childColliders.contains(filter.ignore.to_u64()))) {
        raycast_hit nearest = {};
        span_ray_collector collector(s.compounds, filter.ignore, std::span(&nearest, 1), cast, distance);
        // Match the closest-hit overload even when filtering requires a collector.
        JPH::RayCastSettings settings = {};
        settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
        s.physicsSystem->GetNarrowPhaseQuery().CastRay(cast, settings, collector, broadPhase, objectLayers, bodies);
        return collector.count() == 0 ? std::nullopt : std::optional(nearest);
    }
    JPH::RayCastResult result = {};
    if (!s.physicsSystem->GetNarrowPhaseQuery().CastRay(cast, result, broadPhase, objectLayers, bodies)) {
        return std::nullopt;
    }

    const JPH::BodyLockRead lock(s.physicsSystem->GetBodyLockInterface(), result.mBodyID);
    if (!lock.Succeeded()) {
        return std::nullopt;
    }
    const JPH::Body &body = lock.GetBody();
    const JPH::Vec3 point = cast.GetPointOnRay(result.mFraction);
    raycast_hit hit = {};
    hit.entity = ecs::entity::from_u64(body.GetUserData());
    hit.part = part_of(s.compounds, body, result.mSubShapeID2).entity;
    hit.point = jolt::from_jolt(point);
    hit.normal = jolt::from_jolt(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point));
    hit.fraction = result.mFraction;
    hit.distance = result.mFraction * distance;
    hit.layer = jolt::physics_layer_of(body.GetObjectLayer());
    hit.isTrigger = body.IsSensor();
    return hit;
}

u32 physics_world::raycast_all(
  const math::ray &ray,
  f32 maxDistance,
  std::span<raycast_hit> out,
  const query_filter &filter
) const {
    const state &s = *mState;
    CONJURE_ASSERT(
      !s.busy.load(std::memory_order_acquire),
      "physics_world::raycast_all during a push, step or pull (STEP_IN_PROGRESS)"
    );
    if (s.busy.load(std::memory_order_acquire) || out.empty() || !(maxDistance > 0.0f)) {
        return 0;
    }
    if (!is_finite(ray.origin) || !is_finite(ray.direction)) {
        return 0;
    }
    const f32 distance = std::min(maxDistance, MAX_RAY_DISTANCE);
    const body_record *ignored = s.find_row(filter.ignore);
    const jolt::broad_phase_mask_filter broadPhase(filter);
    const jolt::layer_mask_object_filter objectLayers(filter);
    const jolt::query_body_filter bodies(ignored == nullptr ? JPH::BodyID() : ignored->bodyId, filter.includeTriggers);

    const math::vec3 direction = math::safe_normalize(ray.direction) * distance;
    const JPH::RRayCast cast(jolt::to_jolt(ray.origin), jolt::to_jolt(direction));
    JPH::RayCastSettings settings = {};
    settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
    span_ray_collector collector(s.compounds, filter.ignore, out, cast, distance);
    s.physicsSystem->GetNarrowPhaseQuery().CastRay(cast, settings, collector, broadPhase, objectLayers, bodies);

    const u32 count = collector.count();
    // Insertion sort by fraction: the span is small and already partly ordered.
    for (u32 index = 1; index < count; ++index) {
        const raycast_hit current = out[index];
        u32 position = index;
        while (position > 0 && out[position - 1].fraction > current.fraction) {
            out[position] = out[position - 1];
            --position;
        }
        out[position] = current;
    }
    return count;
}

u32 physics_world::overlap_sphere(
  const math::vec3 &center,
  f32 radius,
  std::span<ecs::entity> out,
  const query_filter &filter,
  std::span<ecs::entity> parts
) const {
    const state &s = *mState;
    CONJURE_ASSERT(
      !s.busy.load(std::memory_order_acquire),
      "physics_world::overlap_sphere during a push, step or pull (STEP_IN_PROGRESS)"
    );
    if (s.busy.load(std::memory_order_acquire) || out.empty()) {
        return 0;
    }
    const body_record *ignored = s.find_row(filter.ignore);
    const jolt::broad_phase_mask_filter broadPhase(filter);
    const jolt::layer_mask_object_filter objectLayers(filter);
    const jolt::query_body_filter bodies(ignored == nullptr ? JPH::BodyID() : ignored->bodyId, filter.includeTriggers);

    JPH::SphereShape shape(std::max(std::abs(radius), 1.0e-4f));
    shape.SetEmbedded();
    span_overlap_collector collector(s.compounds, filter.ignore, out, parts);
    const JPH::CollideShapeSettings settings = {};
    s.physicsSystem->GetNarrowPhaseQuery().CollideShape(
      &shape,
      JPH::Vec3::sOne(),
      JPH::RMat44::sTranslation(jolt::to_jolt(center)),
      settings,
      jolt::to_jolt(center),
      collector,
      broadPhase,
      objectLayers,
      bodies
    );
    return collector.count();
}

u32 physics_world::overlap_box(
  const math::vec3 &center,
  const math::vec3 &halfExtents,
  const math::quat &rotation,
  std::span<ecs::entity> out,
  const query_filter &filter,
  std::span<ecs::entity> parts
) const {
    const state &s = *mState;
    CONJURE_ASSERT(
      !s.busy.load(std::memory_order_acquire),
      "physics_world::overlap_box during a push, step or pull (STEP_IN_PROGRESS)"
    );
    if (s.busy.load(std::memory_order_acquire) || out.empty() || !jolt::checked_rotation(rotation)) {
        return 0;
    }
    const body_record *ignored = s.find_row(filter.ignore);
    const jolt::broad_phase_mask_filter broadPhase(filter);
    const jolt::layer_mask_object_filter objectLayers(filter);
    const jolt::query_body_filter bodies(ignored == nullptr ? JPH::BodyID() : ignored->bodyId, filter.includeTriggers);

    const math::vec3 extents = glm::max(glm::abs(halfExtents), math::vec3(1.0e-4f));
    const f32 convexRadius = std::min(
      JPH::cDefaultConvexRadius,
      std::min(extents.x, std::min(extents.y, extents.z)) * 0.5f
    );
    JPH::BoxShape shape(jolt::to_jolt(extents), convexRadius);
    shape.SetEmbedded();
    span_overlap_collector collector(s.compounds, filter.ignore, out, parts);
    const JPH::CollideShapeSettings settings = {};
    s.physicsSystem->GetNarrowPhaseQuery().CollideShape(
      &shape,
      JPH::Vec3::sOne(),
      jolt::to_jolt_matrix(center, rotation),
      settings,
      jolt::to_jolt(center),
      collector,
      broadPhase,
      objectLayers,
      bodies
    );
    return collector.count();
}

std::optional<math::vec3> physics_world::body_placement(
  ecs::entity target,
  const std::variant<math::vec3, raycast_hit> &destination
) const {
    const state &s = *mState;
    CONJURE_ASSERT(
      !s.busy.load(std::memory_order_acquire),
      "physics_world::body_placement during a push, step or pull (STEP_IN_PROGRESS)"
    );
    if (s.busy.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    const auto *row = s.find_row(target);
    if (!row || row->kind != record_kind::BODY || row->motion != motion_type::DYNAMIC || row->isTrigger) {
        return std::nullopt;
    }

    // Keep the assembled shape but drop the body lock before the queries take their own locks.
    JPH::RefConst<JPH::Shape> shape = {};
    JPH::Quat rotation = JPH::Quat::sIdentity();
    {
        const JPH::BodyLockRead lock(s.physicsSystem->GetBodyLockInterface(), row->bodyId);
        if (!lock.Succeeded()) {
            return std::nullopt;
        }
        shape = lock.GetBody().GetShape();
        rotation = lock.GetBody().GetRotation();
    }
    const auto offset = rotation * shape->GetCenterOfMass();
    const auto *floor = std::get_if<raycast_hit>(&destination);
    auto position = floor ? floor->point : std::get<math::vec3>(destination);
    constexpr f32 GAP = 0.002f;
    if (floor) {
        if (!is_finite(floor->normal)) {
            return std::nullopt;
        }
        // Measure every leaf against the tangent plane in the body's frame, before adding the
        // world translation. A rotated compound's bounding box can reach well below its wheels.
        const auto normal = jolt::to_jolt(math::safe_normalize(floor->normal));
        if (!(normal.GetY() > 0.0f)) {
            return std::nullopt;
        }
        const auto bounds = shape->GetWorldSpaceBounds(
          JPH::RMat44::sRotationTranslation(rotation, offset), JPH::Vec3::sOne()
        );
        f32 lowest = std::numeric_limits<f32>::infinity();
        one_way::visit_leaves(*shape, offset, rotation, bounds, [&](const JPH::TransformedShape &leaf) {
            lowest = std::min(lowest, one_way::foot_offset(leaf, normal));
        });
        position.y += GAP - lowest / normal.GetY();
    }
    if (!is_finite(position)) {
        return std::nullopt;
    }

    const query_filter filter{.layers = layers().collision_mask(row->layer), .ignore = target};
    const jolt::broad_phase_mask_filter broadPhase(filter);
    const jolt::layer_mask_object_filter objectLayers(filter);
    const jolt::query_body_filter bodies(row->bodyId, false);
    const auto origin = jolt::to_jolt(position);
    const auto centre = JPH::RMat44::sRotationTranslation(rotation, origin + offset);
    const auto &query = s.physicsSystem->GetNarrowPhaseQuery();
    ecs::entity obstacle = {};
    span_overlap_collector overlap(s.compounds, target, {&obstacle, 1}, {});
    JPH::CollideShapeSettings settings = {};
    settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    query.CollideShape(
      shape.GetPtr(), JPH::Vec3::sOne(), centre, settings, origin, overlap, broadPhase, objectLayers, bodies
    );
    if (overlap.count() != 0) {
        return std::nullopt;
    }
    if (floor) {
        // A ledge under the pivot can end before the lowest wheel. Check actual support, without
        // dropping onto some other surface or sweeping through the level from the body's old pose.
        constexpr f32 REACH = 2.0f * GAP;
        const JPH::RShapeCast down(shape.GetPtr(), JPH::Vec3::sOne(), centre, -REACH * JPH::Vec3::sAxisY());
        shape_cast_hit hit = {};
        sweep_collector support(s.compounds, target, position, REACH, {&hit, 1}, true);
        query.CastShape(down, {}, origin, support, broadPhase, objectLayers, bodies);
        if (support.finish() == 0 || hit.entity != floor->entity || hit.part != floor->part ||
          !(hit.distance > 0.0f) || !(hit.normal.y > 0.0f)) {
            return std::nullopt;
        }
    }
    return position;
}

std::optional<shape_cast_hit> physics_world::shape_cast(
  const cast_shape_desc &shapeDesc,
  const math::transform &start,
  const math::vec3 &direction,
  f32 maxDistance,
  const query_filter &filter
) const {
    shape_cast_hit hit = {};
    if (mState->sweep_shape(shapeDesc, start, direction, maxDistance, filter, {&hit, 1}, true) == 0) {
        return std::nullopt;
    }
    return hit;
}

u32 physics_world::shape_cast_all(
  const cast_shape_desc &shapeDesc,
  const math::transform &start,
  const math::vec3 &direction,
  f32 maxDistance,
  std::span<shape_cast_hit> out,
  const query_filter &filter
) const {
    return mState->sweep_shape(shapeDesc, start, direction, maxDistance, filter, out, false);
}

u32 physics_world::state::sweep_shape(
  const cast_shape_desc &shapeDesc,
  const math::transform &start,
  const math::vec3 &direction,
  f32 maxDistance,
  const query_filter &filter,
  std::span<shape_cast_hit> out,
  bool closest
) const {
    CONJURE_ASSERT(
      !busy.load(std::memory_order_acquire),
      "physics_world::shape_cast during a push, step or pull (STEP_IN_PROGRESS)"
    );
    if (out.empty() || busy.load(std::memory_order_acquire) || !(maxDistance > 0.0f)) {
        return 0;
    }
    if (!is_finite(start.position) || !jolt::checked_rotation(start.rotation) || !is_finite(direction)) {
        return 0;
    }
    const f32 distance = std::min(maxDistance, MAX_RAY_DISTANCE);
    const math::vec3 sweep = math::safe_normalize(direction) * distance;
    const body_record *ignored = find_row(filter.ignore);
    const jolt::broad_phase_mask_filter broadPhase(filter);
    const jolt::layer_mask_object_filter objectLayers(filter);
    const jolt::query_body_filter bodies(ignored == nullptr ? JPH::BodyID() : ignored->bodyId, filter.includeTriggers);

    sweep_collector collector(compounds, filter.ignore, start.position, distance, out, closest);
    with_embedded_shape(shapeDesc, [&](const JPH::Shape &shape) {
        const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
          &shape,
          JPH::Vec3::sOne(),
          jolt::to_jolt_matrix(start.position, start.rotation),
          jolt::to_jolt(sweep)
        );
        JPH::ShapeCastSettings castSettings = {};
        const auto collect = [&]() {
            physicsSystem->GetNarrowPhaseQuery().CastShape(
              cast,
              castSettings,
              jolt::to_jolt(start.position),
              collector,
              broadPhase,
              objectLayers,
              bodies
            );
        };
        // A depth search can reject a touching box. Keep all plain hits and only
        // refine the list's starting overlaps where a depth can be determined.
        collect();
        if (collector.request_depths()) {
            castSettings.mReturnDeepestPoint = true;
            collect();
        }
    });
    return collector.finish();
}
}
