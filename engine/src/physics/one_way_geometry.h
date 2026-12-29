#pragma once

// What one_way_filter measures. Points and directions are in the space of the platform's origin unless a
// name or comment says otherwise. Nothing here knows what a body did before.

#include "physics/shape_builder.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/TransformedShape.h>

#include <array>
#include <optional>

namespace conjure::physics::one_way {
    // Jolt lets a resting body sink in by its penetration slop. The rest is rounding and the distance over
    // which it reuses a cached contact.
    inline constexpr f32 SLACK = 0.001f;
    // A contact pushes out of the solid side at all, not only sideways (6 degrees).
    inline constexpr f32 FACING = 0.1f;
    // Contacts closer than this have no usable direction between their two points.
    inline constexpr f32 TOUCHING = 1.0e-4f;

    // Of the body's origin. Its centre of mass moves when a compound changes.
    struct pose {
        JPH::RVec3 position = JPH::RVec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
    };

    struct plane {
        JPH::Vec3 normal = JPH::Vec3::sAxisY();
        JPH::Vec3 point = JPH::Vec3::sZero();
    };

    struct contact {
        JPH::Vec3 normal = JPH::Vec3::sZero();     // from the platform to the actor
        JPH::Vec3 onPlatform = JPH::Vec3::sZero();
        JPH::Vec3 onActor = JPH::Vec3::sZero();
        f32 depth = 0.0f;
    };

    // Where a one-way piece bears.
    struct surface {
        plane face = {};
        bool away = false;          // a triangle that faces away from the solid side
        std::optional<std::array<JPH::Vec3, 3>> corners = std::nullopt;
    };

    [[nodiscard]] pose at(const JPH::Body &body);
    [[nodiscard]] pose relative_to(const pose &actor, const pose &base);
    [[nodiscard]] plane moved(const plane &face, const pose &by);
    // How a collider moved inside its platform.
    [[nodiscard]] pose move_of(const one_way_surface &from, const one_way_surface &to);

    // Jolt's contact points are in the world and relative to 'offset'.
    [[nodiscard]] contact contact_of(
      const JPH::CollideShapeResult &hit, bool platformFirst, JPH::RVec3Arg offset, const pose &base
    );
    // The face of the piece that bears at 'where'.
    [[nodiscard]] surface surface_of(
      const JPH::Shape &platform, const one_way_surface &piece, JPH::SubShapeID id, JPH::Vec3Arg where
    );

    // The convex or mesh collider that a subshape id names, about the centre of mass of the whole shape.
    [[nodiscard]] JPH::TransformedShape leaf_of(const JPH::Shape &shape, JPH::SubShapeID id, JPH::QuatArg rotation);
    // How far the lowest point of a leaf lies above the origin. Another leg of an L-shaped actor can be below
    // the deck. The corners count as rounded by the convex radius, because that is when Jolt finds a contact.
    [[nodiscard]] f32 foot_offset(const JPH::TransformedShape &leaf, JPH::Vec3Arg up);
    // How much lower that point is with sharp corners. Jolt measures a deep contact with those.
    [[nodiscard]] f32 rounded_off(const JPH::TransformedShape &leaf, JPH::Vec3Arg up);
    // How deep the lowest point of a leaf lies below the plane, less than 0 above it.
    [[nodiscard]] f32 depth_below(
      const JPH::Shape &actor, JPH::SubShapeID leaf, const pose &where, const plane &face
    );

    // A ray exactly along the edge between two triangles can hit neither, so go a hair's breadth beside the middle.
    [[nodiscard]] JPH::Vec3 beside(JPH::Vec3Arg middle, JPH::Vec3Arg up);
    [[nodiscard]] JPH::Vec3 onto(JPH::Vec3Arg point, JPH::Vec3Arg normal, JPH::Vec3Arg origin);

    // Hands on every hit of a Jolt query.
    template <class Collector, class Visit>
    class each_hit final : public Collector {
        private:
            const Visit &mVisit;

        public:
            explicit each_hit(const Visit &visit) : mVisit(visit) {}

            void AddHit(const typename Collector::ResultType &hit) override {
                mVisit(hit);
            }
    };

    // The convex and mesh colliders of a shape that reach into the box.
    template <class Visit>
    void visit_leaves(
      const JPH::Shape &shape, JPH::RVec3Arg center, JPH::QuatArg rotation, const JPH::AABox &box, const Visit &visit
    ) {
        each_hit<JPH::TransformedShapeCollector, Visit> leaves(visit);
        shape.CollectTransformedShapes(box, JPH::Vec3(center), rotation, JPH::Vec3::sOne(), {}, leaves, {});
    }

    // Contacts and close points as (contact, one-way piece, leaf of the actor). Leaf by leaf, because Jolt does
    // not look for the pieces of a compound beyond the bounds of the other shape.
    template <class Visit>
    void visit_contacts(const JPH::Body &platform, const JPH::Body &actor, f32 distance, const Visit &visit) {
        const auto base = at(platform);
        const auto hand_on = [&](const JPH::CollideShapeResult &hit) {
            visit(contact_of(hit, true, platform.GetCenterOfMassPosition(), base), hit.mSubShapeID1, hit.mSubShapeID2);
        };
        each_hit<JPH::CollideShapeCollector, decltype(hand_on)> hits(hand_on);
        JPH::CollideShapeSettings settings = {};
        settings.mMaxSeparationDistance = distance;
        settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        const auto offset = JPH::RVec3(actor.GetCenterOfMassPosition() - platform.GetCenterOfMassPosition());
        auto around = actor.GetShape()->GetWorldSpaceBounds(
          JPH::RMat44::sRotationTranslation(actor.GetRotation(), offset), JPH::Vec3::sOne()
        );
        around.ExpandBy(JPH::Vec3::sReplicate(distance));
        visit_leaves(*platform.GetShape(), JPH::RVec3::sZero(), platform.GetRotation(), around,
          [&](const JPH::TransformedShape &piece) {
              visit_leaves(*actor.GetShape(), offset, actor.GetRotation(), around,
                [&](const JPH::TransformedShape &leaf) {
                    JPH::CollisionDispatch::sCollideShapeVsShape(
                      piece.mShape, leaf.mShape, piece.GetShapeScale(), leaf.GetShapeScale(),
                      piece.GetCenterOfMassTransform().ToMat44(), leaf.GetCenterOfMassTransform().ToMat44(),
                      piece.mSubShapeIDCreator, leaf.mSubShapeIDCreator, settings, hits
                    );
                });
          });
    }
}
