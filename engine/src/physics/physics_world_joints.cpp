#include "physics/physics_world_internal.h"

#include "physics/collision_mesh_internal.h"
#include "physics/jolt_conversions.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

namespace conjure::physics {

namespace {

    [[nodiscard]] u64 joint_pair(u32 a, u32 b) {
        return (u64{std::min(a, b)} << 32) | std::max(a, b);
    }

    [[nodiscard]] bool joint_precedes(const joint_record &link, ecs::entity holder) {
        return link.holder.to_u64() < holder.to_u64();
    }

    [[nodiscard]] math::vec3 joint_normal(const math::vec3 &axis) {
        const auto magnitude = glm::abs(axis);
        math::vec3 seed(1.0f, 0.0f, 0.0f);
        if (magnitude.y < magnitude.x && magnitude.y <= magnitude.z) {
            seed = math::vec3(0.0f, 1.0f, 0.0f);
        } else if (magnitude.z < magnitude.x && magnitude.z < magnitude.y) {
            seed = math::vec3(0.0f, 0.0f, 1.0f);
        }
        return glm::normalize(seed - axis * glm::dot(axis, seed));
    }

    // The shape in use knows whether a requested scale succeeded or fell back to unscaled.
    [[nodiscard]] math::vec3 joint_scale(const JPH::Shape *shape) {
        if (shape->GetSubType() == JPH::EShapeSubType::Scaled && shape->GetUserData() != detail::MESH_UNIT_CONVERSION) {
            return jolt::from_jolt(static_cast<const JPH::ScaledShape *>(shape)->GetScale());
        }
        return math::vec3(1.0f);
    }

    void tune_drive(JPH::MotorSettings &motor, const joint &value) {
        motor = JPH::MotorSettings{}; // A cap of zero restores Jolt's unlimited motor.
        motor.mSpringSettings.mFrequency = value.frequency;
        motor.mSpringSettings.mDamping = value.damping;
        if (value.maxForce > 0.0f) {
            motor.SetTorqueLimit(value.maxForce);
            motor.SetForceLimit(value.maxForce);
        }
    }

    struct joint_frame {
        math::vec3 pivot = {};
        math::vec3 axis = {};
        math::vec3 normal = {};
    };

    // A hinge is free to twist about its axis. A rail is free to travel along it.
    [[nodiscard]] bool frame_fits(
      const joint_record &link, const joint_frame &frame, const JPH::Body &a, const JPH::Body &b
    ) {
        const auto kind = link.authored.kind;
        if (kind == joint_kind::DISTANCE) {
            return false; // Recreate the authored offset for a world rope.
        }
        const auto rotation = jolt::from_jolt(a.GetRotation());
        const auto undo = glm::conjugate(jolt::from_jolt(b.GetRotation()));
        const auto separation = jolt::from_jolt(a.GetPosition() - b.GetPosition());
        auto error = undo * (separation + rotation * frame.pivot) - link.secondScale * link.pivot;
        if (kind == joint_kind::SLIDER) {
            error -= glm::dot(error, link.axis) * link.axis;
        }
        constexpr f32 METRES = 0.01f;
        if (glm::dot(error, error) > METRES * METRES) {
            return false;
        }
        const auto axis = undo * (rotation * frame.axis);
        const f32 alignment = glm::dot(axis, link.axis);
        constexpr f32 COS_ONE_DEGREE = 0.9998477f;
        if (kind == joint_kind::HINGE) {
            return alignment >= COS_ONE_DEGREE;
        }
        // The trace of the relative rotation is 1 + 2 cos(angle).
        const auto normal = undo * (rotation * frame.normal);
        const auto side = glm::cross(axis, normal);
        const f32 trace = alignment + glm::dot(normal, link.normal) +
          glm::dot(side, glm::cross(link.axis, link.normal));
        return trace >= 1.0f + 2.0f * COS_ONE_DEGREE;
    }

    // Keep B's original local frame across a rebuild. Recompute the two scaled points
    // relative to the replacement centres of mass, without resetting angular zero.
    [[nodiscard]] joint_frame frame_of(joint_record &link, const JPH::Body &a, const JPH::Body &b) {
        joint_frame frame = {};
        frame.pivot = link.firstScale * link.authored.anchor;
        frame.axis = glm::normalize(link.authored.axis);
        frame.normal = link.authored.local_normal();
        if (link.checkFrame && link.framed) {
            link.framed = frame_fits(link, frame, a, b);
        }
        link.checkFrame = false;
        if (!link.framed) {
            const auto rotation = jolt::from_jolt(a.GetRotation());
            const auto undo = glm::conjugate(jolt::from_jolt(b.GetRotation()));
            const auto separation = jolt::from_jolt(a.GetPosition() - b.GetPosition());
            const auto pivot = separation + rotation * frame.pivot;
            if (link.authored.kind == joint_kind::DISTANCE) {
                link.pivot = link.authored.toWorld ? pivot + link.authored.worldOffset : link.authored.otherAnchor;
            } else {
                link.pivot = (undo * pivot) / link.secondScale;
            }
            link.axis = undo * (rotation * frame.axis);
            link.normal = undo * (rotation * frame.normal);
            link.framed = true;
        }
        return frame;
    }

    [[nodiscard]] JPH::Vec3 joint_point(const JPH::Body &body, const math::vec3 &point) {
        return jolt::to_jolt(point) - body.GetShape()->GetCenterOfMass();
    }

    [[nodiscard]] JPH::TwoBodyConstraint *make_weld(joint_record &link, JPH::Body &a, JPH::Body &b) {
        const auto frame = frame_of(link, a, b);
        JPH::FixedConstraintSettings weld = {};
        weld.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
        weld.mPoint1 = joint_point(b, link.secondScale * link.pivot);
        weld.mAxisX1 = jolt::to_jolt(link.axis);
        weld.mAxisY1 = jolt::to_jolt(link.normal);
        weld.mPoint2 = joint_point(a, frame.pivot);
        weld.mAxisX2 = jolt::to_jolt(frame.axis);
        weld.mAxisY2 = jolt::to_jolt(frame.normal);
        return weld.Create(b, a);
    }

    [[nodiscard]] bool strained(const joint_record &link, const JPH::Body &a, const JPH::Body &b) {
        const auto separation = jolt::from_jolt(a.GetPosition() - b.GetPosition());
        const auto from = jolt::from_jolt(a.GetRotation()) * (link.firstScale * link.authored.anchor);
        const auto to = jolt::from_jolt(b.GetRotation()) * (link.secondScale * link.pivot);
        const f32 length = glm::length(separation + from - to);
        constexpr f32 SLOP = 0.001f; // A millimetre of roundoff must not wake a taut chain.
        return length < link.authored.minimumLength - SLOP || length > link.authored.maximumLength + SLOP;
    }

    [[nodiscard]] bool driving(const joint_record &link) {
        const auto &value = link.authored;
        if (value.drive != joint_drive::SPEED) {
            return false;
        }
        const bool rail = value.kind == joint_kind::SLIDER;
        if (!rail && value.kind != joint_kind::HINGE) {
            return false;
        }
        const f32 speed = rail ? value.speed : value.angularSpeed;
        if (!value.limits || speed == 0.0f) {
            return speed != 0.0f;
        }
        const f32 position = rail ?
          static_cast<const JPH::SliderConstraint *>(link.constraint.GetPtr())->GetCurrentPosition() :
          static_cast<const JPH::HingeConstraint *>(link.constraint.GetPtr())->GetCurrentAngle();
        constexpr f32 SLOP = 0.0001f; // Metres or radians at the stop in the driven direction.
        return speed > 0.0f ? position < (rail ? value.maximumTravel : value.maximumAngle) - SLOP :
          position > (rail ? value.minimumTravel : value.minimumAngle) + SLOP;
    }

    [[nodiscard]] JPH::TwoBodyConstraint *make_distance(joint_record &link, JPH::Body &a, JPH::Body &b) {
        const auto frame = frame_of(link, a, b);
        JPH::DistanceConstraintSettings tie = {};
        tie.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
        tie.mPoint1 = joint_point(b, link.secondScale * link.pivot);
        tie.mPoint2 = joint_point(a, frame.pivot);
        tie.mMinDistance = link.authored.minimumLength;
        tie.mMaxDistance = link.authored.maximumLength;
        return tie.Create(b, a);
    }

    void tune_constraint(joint_record &link) {
        const auto &value = link.authored;
        const auto mode = value.drive == joint_drive::SPRING ? JPH::EMotorState::Position :
          value.drive == joint_drive::SPEED ? JPH::EMotorState::Velocity : JPH::EMotorState::Off;
        if (value.kind == joint_kind::HINGE) {
            auto *hinge = static_cast<JPH::HingeConstraint *>(link.constraint.GetPtr());
            constexpr f32 PI = std::numbers::pi_v<f32>;
            hinge->SetLimits(value.limits ? value.minimumAngle : -PI, value.limits ? value.maximumAngle : PI);
            tune_drive(hinge->GetMotorSettings(), value);
            hinge->SetTargetAngle(0.0f);
            hinge->SetTargetAngularVelocity(value.angularSpeed);
            hinge->SetMotorState(mode);
        } else if (value.kind == joint_kind::SLIDER) {
            auto *rail = static_cast<JPH::SliderConstraint *>(link.constraint.GetPtr());
            constexpr f32 END = std::numeric_limits<f32>::max();
            rail->SetLimits(value.limits ? value.minimumTravel : -END, value.limits ? value.maximumTravel : END);
            tune_drive(rail->GetMotorSettings(), value);
            rail->SetTargetPosition(0.0f);
            rail->SetTargetVelocity(value.speed);
            rail->SetMotorState(mode);
        } else if (value.kind == joint_kind::DISTANCE) {
            auto *tie = static_cast<JPH::DistanceConstraint *>(link.constraint.GetPtr());
            tie->SetDistance(value.minimumLength, value.maximumLength);
            JPH::SpringSettings spring = {};
            if (value.spring) {
                spring.mFrequency = value.frequency;
                spring.mDamping = value.damping;
            }
            tie->SetLimitsSpringSettings(spring);
        }
    }

    [[nodiscard]] JPH::TwoBodyConstraint *make_hinge(joint_record &link, JPH::Body &a, JPH::Body &b) {
        const auto frame = frame_of(link, a, b);
        JPH::HingeConstraintSettings hinge = {};
        hinge.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
        hinge.mPoint1 = joint_point(b, link.secondScale * link.pivot);
        hinge.mHingeAxis1 = jolt::to_jolt(link.axis);
        hinge.mNormalAxis1 = jolt::to_jolt(link.normal);
        hinge.mPoint2 = joint_point(a, frame.pivot);
        hinge.mHingeAxis2 = jolt::to_jolt(frame.axis);
        hinge.mNormalAxis2 = jolt::to_jolt(frame.normal);
        return hinge.Create(b, a);
    }

    [[nodiscard]] JPH::TwoBodyConstraint *make_slider(joint_record &link, JPH::Body &a, JPH::Body &b) {
        const auto frame = frame_of(link, a, b);
        JPH::SliderConstraintSettings rail = {};
        rail.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
        rail.mPoint1 = joint_point(b, link.secondScale * link.pivot);
        rail.mSliderAxis1 = jolt::to_jolt(link.axis);
        rail.mNormalAxis1 = jolt::to_jolt(link.normal);
        rail.mPoint2 = joint_point(a, frame.pivot);
        rail.mSliderAxis2 = jolt::to_jolt(frame.axis);
        rail.mNormalAxis2 = jolt::to_jolt(frame.normal);
        return rail.Create(b, a);
    }
}

bool joint_filter::CanCollide(const JPH::CollisionGroup &a, const JPH::CollisionGroup &b) const {
    return b.GetGroupFilter() != this || !mPairs.contains(joint_pair(a.GetGroupID(), b.GetGroupID()));
}

void joint_filter::exclude(JPH::Body &a, JPH::Body &b, bool add) {
    const auto key = joint_pair(a.GetID().GetIndexAndSequenceNumber(), b.GetID().GetIndexAndSequenceNumber());
    if (add) {
        if (++mPairs[key] != 1) {
            return;
        }
    } else {
        const auto pair = mPairs.find(key);
        if (pair == mPairs.end() || --pair->second != 0) {
            return;
        }
        mPairs.erase(pair);
    }
    for (auto *body : {&a, &b}) {
        const auto id = body->GetID().GetIndexAndSequenceNumber();
        if (add) {
            if (++mUses[id] == 1) {
                body->SetCollisionGroup(JPH::CollisionGroup(this, id, 0));
            }
        } else if (const auto use = mUses.find(id); use != mUses.end() && --use->second == 0) {
            mUses.erase(use);
            body->SetCollisionGroup(JPH::CollisionGroup());
        }
    }
}

math::vec3 joint::local_normal() const noexcept {
    return joint_normal(glm::normalize(axis));
}

std::optional<joint_placement> physics_world::joint_pose(ecs::entity holder) const noexcept {
    if (mState->busy.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    const auto &list = mState->joints;
    const auto it = std::lower_bound(list.begin(), list.end(), holder, joint_precedes);
    if (it == list.end() || it->holder != holder || it->constraint == nullptr) {
        return std::nullopt;
    }
    const auto &a = *it->constraint->GetBody2();
    const auto &b = *it->constraint->GetBody1();
    const auto rotation = jolt::from_jolt(b.GetRotation());
    joint_placement pose = {};
    pose.pivot = jolt::from_jolt(a.GetPosition()) +
      jolt::from_jolt(a.GetRotation()) * (it->firstScale * it->authored.anchor);
    pose.origin = jolt::from_jolt(b.GetPosition()) + rotation * (it->secondScale * it->pivot);
    pose.axis = rotation * it->axis;
    pose.normal = rotation * it->normal;
    return pose;
}

bool joint::valid() const noexcept {
    return validation_error() == nullptr;
}

const char *joint::validation_error() const noexcept {
    if (toWorld && !other.is_null()) {
        return "Clear Other before turning on To World.";
    }
    if (body > joint_body::PARENT) {
        return "Choose Self or Parent for Body.";
    }
    if (kind > joint_kind::DISTANCE) {
        return "Choose Hinge, Slider, Fixed, or Distance for Kind.";
    }
    if (drive > joint_drive::SPEED) {
        return "Choose Off, Spring, or Speed for Drive.";
    }
    const auto squared = glm::dot(axis, axis);
    if (!(squared >= 1.0e-10f && squared <= 1.0e10f)) {
        return "Give Axis a vector with a length between 0.00001 and 100000.";
    }
    if (!(glm::length(anchor) <= 1.0e5f)) {
        return "Keep Anchor within 100000 metres of the local origin.";
    }
    if (!(minimumAngle >= -3.14159265f && minimumAngle <= 0.0f)) {
        return "Minimum Angle must be between -180 and 0 degrees.";
    }
    if (!(maximumAngle >= 0.0f && maximumAngle <= 3.14159265f)) {
        return "Maximum Angle must be between 0 and 180 degrees.";
    }
    if (minimumAngle >= maximumAngle) {
        return "Minimum Angle must be below Maximum Angle.";
    }
    if (!(frequency >= 0.01f && frequency <= 1000.0f)) {
        return "Frequency must be between 0.01 and 1000 hertz.";
    }
    if (!(damping >= 0.0f && damping <= 100.0f)) {
        return "Damping must be between 0 and 100.";
    }
    if (!(minimumTravel >= -1.0e5f && minimumTravel <= 0.0f)) {
        return "Minimum Travel must be between -100000 and 0 metres.";
    }
    if (!(maximumTravel >= 0.0f && maximumTravel <= 1.0e5f)) {
        return "Maximum Travel must be between 0 and 100000 metres.";
    }
    if (minimumTravel >= maximumTravel) {
        return "Minimum Travel must be below Maximum Travel.";
    }
    if (!(std::abs(speed) <= 1.0e4f)) {
        return "Keep Speed within 10000 metres per second in either direction.";
    }
    if (!(std::abs(angularSpeed) <= 1.0e4f)) {
        return "Keep Angular Speed within 572957 degrees per second in either direction.";
    }
    if (!(maxForce >= 0.0f && maxForce <= 1.0e10f)) {
        return "Max Force must be between 0 and 10000000000.";
    }
    if (!(minimumLength >= 0.0f)) {
        return "Minimum Length must be zero or greater.";
    }
    if (!(maximumLength > 0.0f && maximumLength <= 1.0e5f)) {
        return "Maximum Length must be positive and at most 100000 metres.";
    }
    if (minimumLength > maximumLength) {
        return "Minimum Length must not be above Maximum Length.";
    }
    if (spring && minimumLength != maximumLength) {
        return "Spring needs equal values for Minimum Length and Maximum Length.";
    }
    if (!(glm::length(otherAnchor) <= 1.0e5f)) {
        return "Keep Other Anchor within 100000 metres of the other body's origin.";
    }
    if (!(glm::length(worldOffset) <= 1.0e5f)) {
        return "Keep World Offset within 100000 metres of the starting pivot.";
    }
    return nullptr;
}

void physics_world::state::track_joint(ecs::entity holder, bool switchedOff) {
    const auto it = std::lower_bound(joints.begin(), joints.end(), holder, joint_precedes);
    if (it == joints.end() || it->holder != holder) {
        if (!switchedOff) {
            joints.insert(it, joint_record{.holder = holder});
        }
    } else if (it->removed) {
        // Actual replacement starts afresh, even if no push saw the component absent.
        it->removed = false;
        it->framed = switchedOff && it->framed;
        it->checkFrame = switchedOff;
    }
}

void physics_world::state::refresh_angular_cap(ecs::entity target, JPH::Body &body) {
    if (!body.IsDynamic()) {
        return;
    }
    auto *motion = body.GetMotionProperties();
    auto &caps = connections->angularCaps;
    const auto id = body.GetID().GetIndexAndSequenceNumber();
    const auto saved = caps.try_emplace(id, motion->GetMaxAngularVelocity()).first;
    f32 cap = saved->second;
    bool attached = false;
    // A second hinge can still need the higher speed after this one is released.
    const auto &index = connections->holders;
    auto it = index.lower_bound({target.to_u64(), 0});
    for (; it != index.end() && it->first == target.to_u64(); ++it) {
        const auto holder = ecs::entity::from_u64(it->second);
        const auto &value = std::lower_bound(joints.begin(), joints.end(), holder, joint_precedes)->authored;
        if (value.kind == joint_kind::HINGE) {
            attached = true;
            if (value.drive == joint_drive::SPEED) {
                cap = std::max(cap, std::abs(value.angularSpeed));
            }
        }
    }
    motion->SetMaxAngularVelocity(cap);
    if (!attached) {
        caps.erase(saved);
    }
}

void physics_world::state::disconnect_joint(joint_record &link, bool wake, ecs::entity leaving) {
    if (link.constraint == nullptr) {
        return;
    }
    auto &a = *link.constraint->GetBody2();
    auto &b = *link.constraint->GetBody1();
    physicsSystem->RemoveConstraint(link.constraint.GetPtr());
    link.constraint = nullptr;
    connections->holders.erase({link.first.to_u64(), link.holder.to_u64()});
    if (!link.authored.toWorld) {
        connections->holders.erase({link.authored.other.to_u64(), link.holder.to_u64()});
        if (!link.authored.collideConnected) {
            connections->exclude(a, b, false);
        }
    }
    const auto resume = [&](JPH::Body &body, ecs::entity entity) {
        if (link.authored.kind == joint_kind::HINGE) {
            refresh_angular_cap(entity, body);
        }
        if (wake && entity != leaving && body.IsDynamic()) {
            body.ResetSleepTimer();
            wake_body(body.GetID());
        }
    };
    resume(a, link.first);
    resume(b, link.authored.other);
}

void physics_world::state::suspend_joints(ecs::entity target) {
    // Snapshot the switch now, even if the holder has no body or is back on by the next push.
    const auto it = std::lower_bound(joints.begin(), joints.end(), target, joint_precedes);
    if (it != joints.end() && it->holder == target) {
        disconnect_joint(*it, true, target);
        it->checkFrame = true;
    }
    release_joints(target, false, true);
}

void physics_world::state::release_joints(ecs::entity target, bool remove, bool checkFrame) {
    if (remove) {
        const auto it = std::lower_bound(joints.begin(), joints.end(), target, joint_precedes);
        if (it != joints.end() && it->holder == target) {
            disconnect_joint(*it, true);
            it->removed = true;
        }
        return;
    }
    if (connections == nullptr) {
        return;
    }
    // The endpoint is leaving or about to change shape. Only wake the other end.
    auto &index = connections->holders;
    // Disconnect erases both endpoints. Even the next node can belong to this link.
    for (;;) {
        const auto it = index.lower_bound({target.to_u64(), 0});
        if (it == index.end() || it->first != target.to_u64()) {
            break;
        }
        const auto holder = ecs::entity::from_u64(it->second);
        const auto link = std::lower_bound(joints.begin(), joints.end(), holder, joint_precedes);
        disconnect_joint(*link, true, target);
        link->checkFrame |= checkFrame;
    }
}

// The authored pivot is relative to the body origin. A constraint stores it relative to the
// centre of mass instead. Translate that frame in place before SetShape releases the old shape.
void physics_world::state::update_joint_shape(const body_record &row, const JPH::Shape &next) {
    if (connections == nullptr) {
        return;
    }
    const u64 key = row.entity.to_u64();
    const auto &holders = connections->holders;
    auto it = holders.lower_bound({key, 0});
    const auto *body = physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(row.bodyId);
    if (it == holders.end() || it->first != key || body == nullptr) {
        return;
    }
    const auto group = compounds.find(key);
    const auto scale = group == compounds.end() || group->second.children.empty()
      ? joint_scale(&next) : group->second.jointScale;
    const auto delta = next.GetCenterOfMass() - body->GetShape()->GetCenterOfMass();
    for (; it != holders.end() && it->first == key; ++it) {
        const auto holder = ecs::entity::from_u64(it->second);
        const auto link = std::lower_bound(joints.begin(), joints.end(), holder, joint_precedes);
        const auto &previous = link->first == row.entity ? link->firstScale : link->secondScale;
        if (previous != scale) {
            // Every constraint at this endpoint has the same old scale. Rebuild the scaled anchors.
            release_joints(row.entity, false);
            return;
        }
        if (!delta.IsNearZero(0.0f)) {
            link->constraint->NotifyShapeChanged(row.bodyId, delta);
        }
    }
}

void physics_world::state::wake_joint_partners(ecs::entity target) {
    if (connections == nullptr) {
        return;
    }
    const auto &index = connections->holders;
    auto it = index.lower_bound({target.to_u64(), 0});
    for (; it != index.end() && it->first == target.to_u64(); ++it) {
        const auto holder = ecs::entity::from_u64(it->second);
        const auto link = std::lower_bound(joints.begin(), joints.end(), holder, joint_precedes);
        auto *other = link->first == target ? link->constraint->GetBody1() : link->constraint->GetBody2();
        if (other->IsDynamic()) {
            other->ResetSleepTimer();
            wake_body(other->GetID());
        }
    }
}

void physics_world::state::push_joints() {
    const auto endpoint = [&](ecs::entity entity) -> JPH::Body * {
        const auto *row = find_row(entity);
        if (row == nullptr || row->kind != record_kind::BODY || row->isTrigger ||
          (world->has_raw(entity, ids.rigidBody) && !world->is_component_enabled(entity, ids.rigidBody))) {
            return nullptr;
        }
        return physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(row->bodyId);
    };
    bool prune = false;
    for (auto &link : joints) {
        const auto *value = read_counting<joint>(link.holder);
        if (value == nullptr) {
            disconnect_joint(link, true);
            link.checkFrame = true;
            link.removed = !world->has_raw(link.holder, ids.jointId);
            prune |= link.removed;
            link.warned = false;
            continue;
        }
        auto first = link.holder;
        if (value->body == joint_body::PARENT) {
            const auto *parent = read<scene::parent>(link.holder);
            first = parent != nullptr ? parent->value : ecs::NULL_ENTITY;
        }
        auto *a = endpoint(first);
        auto *b = value->toWorld ? &JPH::Body::sFixedToWorld : endpoint(value->other);
        if (a == nullptr || b == nullptr || a == b || (!a->IsDynamic() && !b->IsDynamic()) || !value->valid()) {
            disconnect_joint(link, true);
            link.checkFrame = true;
            if (!link.warned) {
                CONJURE_LOG_WARN(LOG_PHYSICS, "joint on {} waiting for valid settings and solid bodies", link.holder);
                link.warned = true;
            }
            continue;
        }
        link.warned = false;
        const auto &old = link.authored;
        bool tuned = false;
        if (first != link.first || old != *value) {
            const bool reframe = first != link.first || old.body != value->body ||
              old.other != value->other || old.toWorld != value->toWorld ||
              old.kind != value->kind || old.anchor != value->anchor || old.axis != value->axis ||
              old.otherAnchor != value->otherAnchor || old.worldOffset != value->worldOffset;
            if (reframe || old.collideConnected != value->collideConnected) {
                disconnect_joint(link, true);
                link.framed &= !reframe;
            }
            tuned = link.constraint != nullptr;
            link.first = first;
            link.authored = *value;
        }
        const auto tune = [&]() {
            tune_constraint(link);
            if (value->kind == joint_kind::HINGE) {
                refresh_angular_cap(first, *a);
                refresh_angular_cap(value->other, *b);
            }
        };
        if (link.constraint != nullptr) {
            if (tuned) {
                tune();
                // An unlimited motor held at a stop builds up an impulse against it with every step. Started from
                // that one, the solver would hold the body there for as long again after the drive turns round.
                link.constraint->ResetWarmStart();
            }
            // Slow motors can move less than the sleep threshold for the entire sleep window.
            if (tuned || driving(link)) {
                for (auto *body : {a, b}) {
                    if (body->IsDynamic()) {
                        body->ResetSleepTimer();
                        if (tuned) {
                            wake_body(body->GetID());
                        }
                    }
                }
            }
            continue;
        }
        if (connections == nullptr) {
            connections = new joint_filter();
        }
        // A compound scales each object separately. Its outer shape no longer tells us the
        // scale of the joint frame, especially when the only shape is a child.
        const auto scaleOf = [&](const JPH::Body &body) {
            const auto group = compounds.find(body.GetUserData());
            return group == compounds.end() ? joint_scale(body.GetShape()) : group->second.jointScale;
        };
        link.firstScale = scaleOf(*a);
        link.secondScale = value->toWorld ? math::vec3(1.0f) : scaleOf(*b);
        connections->holders.emplace(first.to_u64(), link.holder.to_u64());
        if (!value->toWorld) {
            connections->holders.emplace(value->other.to_u64(), link.holder.to_u64());
            if (!value->collideConnected) {
                connections->exclude(*a, *b, true);
            }
        }
        bool wake = false;
        switch (value->kind) {
            case joint_kind::HINGE:
                link.constraint = make_hinge(link, *a, *b);
                wake = value->drive == joint_drive::SPEED && value->angularSpeed != 0.0f;
                break;
            case joint_kind::SLIDER:
                link.constraint = make_slider(link, *a, *b);
                wake = value->drive == joint_drive::SPEED && value->speed != 0.0f;
                break;
            case joint_kind::FIXED:
                link.constraint = make_weld(link, *a, *b);
                break;
            case joint_kind::DISTANCE:
                link.constraint = make_distance(link, *a, *b);
                wake = strained(link, *a, *b);
                break;
        }
        tune();
        physicsSystem->AddConstraint(link.constraint.GetPtr());
        if (wake) {
            for (auto *body : {a, b}) {
                if (body->IsDynamic()) {
                    body->ResetSleepTimer();
                    wake_body(body->GetID());
                }
            }
        }
    }
    if (prune) {
        std::erase_if(joints, [](const joint_record &link) { return link.removed; });
    }
}
}
