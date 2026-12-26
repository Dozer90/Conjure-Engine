#include "physics/physics_world_internal.h"

#include "physics/jolt_conversions.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/ecs/world.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>

#include <algorithm>
#include <cmath>

namespace conjure::physics {

namespace {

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
    [[nodiscard]] math::vec3 joint_scale(const JPH::Body &body) {
        const auto *shape = body.GetShape();
        if (shape->GetSubType() == JPH::EShapeSubType::Scaled) {
            return jolt::from_jolt(static_cast<const JPH::ScaledShape *>(shape)->GetScale());
        }
        return math::vec3(1.0f);
    }

    void tune_drive(JPH::MotorSettings &motor, const joint &value) {
        motor.mSpringSettings.mFrequency = value.frequency;
        motor.mSpringSettings.mDamping = value.damping;
        if (value.maxForce > 0.0f) {
            motor.SetTorqueLimit(value.maxForce);
        }
    }

    [[nodiscard]] JPH::TwoBodyConstraint *make_hinge(joint_record &link, JPH::Body &body) {
        const auto pivot = joint_scale(body) * link.authored.anchor;
        const auto axis = glm::normalize(link.authored.axis);
        const auto normal = joint_normal(axis);
        if (!link.framed) {
            const auto rotation = jolt::from_jolt(body.GetRotation());
            link.pivot = jolt::from_jolt(body.GetPosition()) + rotation * pivot;
            link.axis = rotation * axis;
            link.normal = rotation * normal;
            link.framed = true;
        }
        JPH::HingeConstraintSettings hinge = {};
        hinge.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
        hinge.mPoint1 = jolt::to_jolt(link.pivot);
        hinge.mHingeAxis1 = jolt::to_jolt(link.axis);
        hinge.mNormalAxis1 = jolt::to_jolt(link.normal);
        hinge.mPoint2 = jolt::to_jolt(pivot) - body.GetShape()->GetCenterOfMass();
        hinge.mHingeAxis2 = jolt::to_jolt(axis);
        hinge.mNormalAxis2 = jolt::to_jolt(normal);
        if (link.authored.limits) {
            hinge.mLimitsMin = link.authored.minimumAngle;
            hinge.mLimitsMax = link.authored.maximumAngle;
        }
        tune_drive(hinge.mMotorSettings, link.authored);
        auto *result = static_cast<JPH::HingeConstraint *>(hinge.Create(JPH::Body::sFixedToWorld, body));
        if (link.authored.drive == joint_drive::SPRING) {
            result->SetTargetAngle(0.0f);
            result->SetMotorState(JPH::EMotorState::Position);
        }
        return result;
    }
}

bool joint::valid() const noexcept {
    const auto squared = glm::dot(axis, axis);
    return squared >= 1.0e-10f && squared <= 1.0e10f && glm::length(anchor) <= 1.0e5f &&
      minimumAngle >= -3.14159265f && minimumAngle <= 0.0f && maximumAngle >= 0.0f &&
      maximumAngle <= 3.14159265f && minimumAngle < maximumAngle &&
      frequency >= 0.01f && frequency <= 1000.0f && damping >= 0.0f && damping <= 100.0f &&
      maxForce >= 0.0f && maxForce <= 1.0e10f && drive <= joint_drive::SPRING;
}

void physics_world::state::track_joint(ecs::entity holder) {
    const auto it = std::lower_bound(joints.begin(), joints.end(), holder, joint_precedes);
    if (it == joints.end() || it->holder != holder) {
        joints.insert(it, joint_record{.holder = holder});
    }
}

void physics_world::state::disconnect_joint(joint_record &link, bool wake) {
    if (link.constraint == nullptr) {
        return;
    }
    physicsSystem->RemoveConstraint(link.constraint.GetPtr());
    link.constraint = nullptr;
    const auto *row = find_row(link.holder);
    if (wake && row != nullptr && row->motion == motion_type::DYNAMIC) {
        wake_body(row->bodyId);
    }
}

void physics_world::state::release_joints(ecs::entity target, bool remove) {
    const auto it = std::lower_bound(joints.begin(), joints.end(), target, joint_precedes);
    if (it != joints.end() && it->holder == target) {
        disconnect_joint(*it, remove);
        if (remove) {
            joints.erase(it);
        }
    }
}

void physics_world::state::push_joints() {
    for (auto &link : joints) {
        const auto *value = read_counting<joint>(link.holder);
        const auto *row = find_row(link.holder);
        if (value == nullptr || row == nullptr || row->kind != record_kind::BODY || row->isTrigger ||
          row->motion != motion_type::DYNAMIC || !value->valid()) {
            disconnect_joint(link, true);
            link.framed = false;
            if (value != nullptr && !link.warned) {
                CONJURE_LOG_WARN(LOG_PHYSICS, "joint on {} needs a dynamic solid and a valid axis", link.holder);
                link.warned = true;
            }
            continue;
        }
        link.warned = false;
        if (link.authored != *value) {
            disconnect_joint(link, true);
            if (link.authored.anchor != value->anchor || link.authored.axis != value->axis) {
                link.framed = false;
            }
            link.authored = *value;
        }
        if (link.constraint == nullptr) {
            auto *body = physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(row->bodyId);
            if (body != nullptr) {
                link.constraint = make_hinge(link, *body);
                physicsSystem->AddConstraint(link.constraint.GetPtr());
            }
        }
    }
}
}
