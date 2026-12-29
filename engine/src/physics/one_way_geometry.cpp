#include "physics/one_way_geometry.h"

#include "physics/jolt_conversions.h"

#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexShape.h>
#include <Jolt/Physics/Collision/Shape/DecoratedShape.h>

#include <algorithm>
#include <cmath>

namespace conjure::physics::one_way {
    pose at(const JPH::Body &body) {
        return {body.GetPosition(), body.GetRotation()};
    }

    pose relative_to(const pose &actor, const pose &base) {
        const auto inverse = base.rotation.Conjugated();
        return {JPH::RVec3(inverse * JPH::Vec3(actor.position - base.position)), inverse * actor.rotation};
    }

    plane moved(const plane &face, const pose &by) {
        return {by.rotation * face.normal, JPH::Vec3(by.position) + by.rotation * face.point};
    }

    pose move_of(const one_way_surface &from, const one_way_surface &to) {
        const auto turn = jolt::to_jolt(to.rotation) * jolt::to_jolt(from.rotation).Conjugated();
        // A collider that grows takes along what stands on it, so follow its surface. A mesh has no single one.
        const bool mesh = to.kind == leaf_kind::MESH;
        const auto before = jolt::to_jolt(mesh ? from.position : from.point);
        const auto after = jolt::to_jolt(mesh ? to.position : to.point);
        return {JPH::RVec3(after - turn * before), turn};
    }

    contact contact_of(
      const JPH::CollideShapeResult &hit, bool platformFirst, JPH::RVec3Arg offset, const pose &base
    ) {
        contact result = {};
        const auto toPlatform = base.rotation.Conjugated();
        const auto shift = JPH::Vec3(offset - base.position);
        result.onPlatform = toPlatform * (shift + (platformFirst ? hit.mContactPointOn1 : hit.mContactPointOn2));
        result.onActor = toPlatform * (shift + (platformFirst ? hit.mContactPointOn2 : hit.mContactPointOn1));
        result.depth = hit.mPenetrationDepth;
        // The active edge fix changes only the axis, so the two points tell the direction more truly.
        const auto between = result.depth > 0.0f
          ? result.onPlatform - result.onActor : result.onActor - result.onPlatform;
        const auto axis = toPlatform * (platformFirst ? hit.mPenetrationAxis : -hit.mPenetrationAxis);
        result.normal = (between.Length() > TOUCHING ? between : axis).NormalizedOr(JPH::Vec3::sZero());
        return result;
    }

    surface surface_of(
      const JPH::Shape &platform, const one_way_surface &piece, JPH::SubShapeID id, JPH::Vec3Arg where
    ) {
        const auto axis = jolt::to_jolt(piece.normal);
        const auto center = platform.GetCenterOfMass();
        surface result = {{axis, jolt::to_jolt(piece.point)}};
        if (piece.kind == leaf_kind::MESH) {
            JPH::Shape::SupportingFace corners;
            platform.GetSupportingFace(id, axis, JPH::Vec3::sOne(), JPH::Mat44::sTranslation(center), corners);
            if (corners.size() < 3) {
                result.away = true;
                return result;
            }
            result.corners = std::array{corners[0], corners[1], corners[2]};
            // Trust the triangle's own side. A mirrored collider comes back mirrored.
            const auto normal = platform.GetSurfaceNormal(id, corners[0] - center);
            const f32 facing = normal.Dot(axis);
            if (facing > FACING) {
                result.face = {normal, corners[0]};
            } else {
                // An end wall bears at its upper edge. A body that lands deep at the border of a closed mesh
                // can meet the wall before the top.
                result.away = facing < -FACING;
                result.face.point = *std::max_element(corners.begin(), corners.end(),
                  [&](JPH::Vec3Arg a, JPH::Vec3Arg b) { return axis.Dot(a) < axis.Dot(b); });
            }
        } else if (piece.kind == leaf_kind::CONVEX) {
            const auto leaf = leaf_of(platform, id, JPH::Quat::sIdentity());
            if (leaf.mShape->GetSubType() == JPH::EShapeSubType::ConvexHull) {
                const auto scale = leaf.GetShapeScale();
                const auto inside = (leaf.mShapeRotation.Conjugated()
                  * (where - center - JPH::Vec3(leaf.mShapePositionCOM))) / scale;
                f32 best = FACING;
                for (const auto &side : static_cast<const JPH::ConvexHullShape &>(*leaf.mShape).GetPlanes()) {
                    const auto scaled = side.GetNormal() / scale;
                    const f32 length = scaled.Length();
                    const f32 distance = side.SignedDistance(inside) / length;
                    const auto normal = leaf.mShapeRotation * (scaled / length);
                    if (std::abs(distance) <= SLACK && normal.Dot(axis) > best) {
                        best = normal.Dot(axis);
                        result.face = {normal, where - distance * normal};
                    }
                }
            }
        }
        return result;
    }

    JPH::TransformedShape leaf_of(const JPH::Shape &shape, JPH::SubShapeID id, JPH::QuatArg rotation) {
        JPH::TransformedShape leaf(JPH::RVec3::sZero(), rotation, &shape, {});
        while (leaf.mShape->GetType() == JPH::EShapeType::Compound
          || leaf.mShape->GetType() == JPH::EShapeType::Decorated) {
            JPH::SubShapeID next;
            leaf = leaf.GetSubShapeTransformedShape(id, next);
            id = next;
        }
        return leaf;
    }

    f32 foot_offset(const JPH::TransformedShape &leaf, JPH::Vec3Arg up) {
        if (leaf.mShape->GetType() != JPH::EShapeType::Convex) {
            return 0.0f;    // Only dynamic bodies and character capsules can approach the one-way side.
        }
        const auto direction = leaf.mShapeRotation.Conjugated() * -up;
        const auto &convex = static_cast<const JPH::ConvexShape &>(*leaf.mShape);
        JPH::ConvexShape::SupportBuffer buffer;
        const auto *round = convex.GetSupportFunction(
          JPH::ConvexShape::ESupportMode::ExcludeConvexRadius, buffer, leaf.GetShapeScale()
        );
        return up.Dot(JPH::Vec3(leaf.mShapePositionCOM)) - direction.Dot(round->GetSupport(direction))
          - round->GetConvexRadius();
    }

    f32 rounded_off(const JPH::TransformedShape &leaf, JPH::Vec3Arg up) {
        if (leaf.mShape->GetType() != JPH::EShapeType::Convex) {
            return 0.0f;
        }
        const auto direction = leaf.mShapeRotation.Conjugated() * -up;
        JPH::ConvexShape::SupportBuffer buffer;
        const auto *sharp = static_cast<const JPH::ConvexShape &>(*leaf.mShape).GetSupportFunction(
          JPH::ConvexShape::ESupportMode::IncludeConvexRadius, buffer, leaf.GetShapeScale()
        );
        return foot_offset(leaf, up) - up.Dot(JPH::Vec3(leaf.mShapePositionCOM))
          + direction.Dot(sharp->GetSupport(direction)) + sharp->GetConvexRadius();
    }

    f32 depth_below(
      const JPH::Shape &actor, JPH::SubShapeID leaf, const pose &where, const plane &face
    ) {
        const auto center = JPH::Vec3(where.position) + where.rotation * actor.GetCenterOfMass();
        return face.normal.Dot(face.point - center) - foot_offset(leaf_of(actor, leaf, where.rotation), face.normal);
    }

    JPH::Vec3 beside(JPH::Vec3Arg middle, JPH::Vec3Arg up) {
        const auto sideways = up.GetNormalizedPerpendicular();
        return middle + 5.0f * TOUCHING * sideways + 3.0f * TOUCHING * up.Cross(sideways);
    }

    JPH::Vec3 onto(JPH::Vec3Arg point, JPH::Vec3Arg normal, JPH::Vec3Arg origin) {
        return point + normal * normal.Dot(origin - point);
    }
}
