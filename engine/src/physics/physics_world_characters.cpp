#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/containers/small_vector.h"
#include "conjure/core/log.h"
#include "conjure/core/math/math_utils.h"
#include "conjure/scene/components.h"

#include <Jolt/Geometry/Plane.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace conjure::physics {

namespace {

    constexpr f32 MIN_CAPSULE_DIMENSION = 0.01f;

    // Jolt retains a rejected contact in GetActiveContacts(), so a crate still on the head is visible
    // again on the next step. A body filter on the query would lose it every other step.
    // The inner capsule keeps its solid contact throughout.
    class rider_filter final : public JPH::CharacterContactListener {
        private:
            // Jolt collects at most 256 hits by default. MoveToContact can append its one extra hit.
            core::small_vector<JPH::BodyID, 257> mRiders = {};

        public:
            [[nodiscard]] bool is_rider(const JPH::BodyID &id) const noexcept {
                return std::find(mRiders.begin(), mRiders.end(), id) != mRiders.end();
            }

            void remember(const body_record &row, const JPH::PhysicsSystem &system) {
                // The virtual contacts include predictions. Check Jolt's last pair cache for an actual
                // inner-body contact and resolve the full id against this push's bodies and masses.
                for (const auto &contact : row.character->GetActiveContacts()) {
                    if (contact.mMotionTypeB != JPH::EMotionType::Dynamic || contact.mIsSensorB
                      || contact.mDistance > 0.0f || contact.mBodyB.IsInvalid()) {
                        continue;
                    }
                    const JPH::Body *body = system.GetBodyLockInterfaceNoLock().TryGetBody(contact.mBodyB);
                    // A body with several colliders can touch at more than one of them and still rides once.
                    if (body != nullptr && !is_rider(contact.mBodyB) && row.can_carry(*body, -contact.mContactNormal)
                      && system.WereBodiesInContact(row.bodyId, contact.mBodyB)) {
                        mRiders.push_back(contact.mBodyB);
                    }
                }
            }

            [[nodiscard]] bool empty() const noexcept {
                return mRiders.empty();
            }

            /// <summary>
            /// The character walked at 'before' in the last step and at 'now' in this one: gives the riders the
            /// change as a whole. Friction at the one point where they touch the round head would tip them over
            /// as soon as the character speeds up or slows down. Their damping counts from the head they ride,
            /// so what it takes from the walking speed comes back too. A change that friction could not hold in
            /// 'seconds' is left to the contact: the body slides or tips.
            /// </summary>
            void carry(
              const body_record &row,
              JPH::PhysicsSystem &system,
              JPH::Vec3Arg before,
              JPH::Vec3Arg now,
              f32 seconds
            ) const {
                if (mRiders.empty() || (before.IsNearZero() && now.IsNearZero())) {
                    return;
                }
                const f32 weightSpeed = system.GetGravity().Length() * seconds;
                const JPH::BodyLockInterface &bodies = system.GetBodyLockInterfaceNoLock();
                const JPH::Body *head = bodies.TryGetBody(row.bodyId);
                if (head == nullptr) {
                    return;
                }
                for (const JPH::BodyID &id : mRiders) {
                    const JPH::Body *rider = bodies.TryGetBody(id);
                    if (rider == nullptr) {
                        continue;
                    }
                    const JPH::SubShapeID whole = {};
                    const f32 friction = system.GetCombineFriction()(*head, whole, *rider, whole);
                    const f32 damping = rider->GetMotionProperties()->GetLinearDamping();
                    const JPH::Vec3 change = now - before + now * (damping * seconds);
                    if (change.Length() <= friction * weightSpeed) {
                        system.GetBodyInterfaceNoLock().AddLinearVelocity(id, change);
                    }
                }
            }

            bool OnContactValidate(
              const JPH::CharacterVirtual *,
              const JPH::BodyID &id,
              const JPH::SubShapeID &
            ) override {
                return !is_rider(id);
            }
    };

    /// <summary>
    /// The capsule of a character with its feet at the origin (character_capsule_of): Jolt positions a
    /// CharacterVirtual at its base, so the capsule is lifted by half its total height.
    /// </summary>
    [[nodiscard]] JPH::RefConst<JPH::Shape> make_character_shape(const character_controller &controller) {
        const character_capsule shape = character_capsule_of(controller);
        const JPH::RefConst<JPH::Shape> capsule = JPH::RefConst<JPH::Shape>(
          JPH::CapsuleShapeSettings(shape.halfHeight, shape.radius).Create().Get()
        );
        const JPH::Vec3 lift(0.0f, shape.lift, 0.0f);
        return JPH::RefConst<JPH::Shape>(
          JPH::RotatedTranslatedShapeSettings(lift, JPH::Quat::sIdentity(), capsule.GetPtr()).Create().Get()
        );
    }

    /// <summary>
    /// Puts the solid capsule where the character would have it with its feet at 'feet': above them by the
    /// character's padding, as Jolt does.
    /// </summary>
    void place_inner_body(JPH::PhysicsSystem &system, const body_record &row, JPH::RVec3Arg feet) {
        const JPH::Vec3 lift = row.character->GetCharacterPadding() * row.character->GetUp();
        system.GetBodyInterfaceNoLock().SetPosition(row.bodyId, feet + lift, JPH::EActivation::DontActivate);
    }

    [[nodiscard]] ground_state to_ground_state(JPH::CharacterBase::EGroundState state) noexcept {
        switch (state) {
            case JPH::CharacterBase::EGroundState::OnGround:
                return ground_state::ON_GROUND;
            case JPH::CharacterBase::EGroundState::OnSteepGround:
                return ground_state::ON_STEEP_GROUND;
            case JPH::CharacterBase::EGroundState::NotSupported:
                return ground_state::NOT_SUPPORTED;
            case JPH::CharacterBase::EGroundState::InAir:
                return ground_state::IN_AIR;
        }
        return ground_state::IN_AIR;
    }

    /// <summary>
    /// True when a field that shapes the character changed (runtime fields excluded).
    /// </summary>
    [[nodiscard]] bool authored_fields_differ(const character_controller &a, const character_controller &b) noexcept {
        return a.radius != b.radius || a.height != b.height || a.maxSlopeAngleRadians != b.maxSlopeAngleRadians
          || a.stepHeight != b.stepHeight || a.mass != b.mass || a.maxStrength != b.maxStrength
          || a.padding != b.padding || a.layer != b.layer || a.flags != b.flags;
    }

    void fill_settings(JPH::CharacterVirtualSettings &settings, const character_controller &controller, u8 layer) {
        const f32 radius = character_capsule_of(controller).radius;
        settings.mShape = make_character_shape(controller);
        settings.mInnerBodyShape = settings.mShape;
        settings.mInnerBodyLayer = jolt::object_layer(layer, motion_type::KINEMATIC);
        settings.mMaxSlopeAngle = math::clamp(controller.maxSlopeAngleRadians, 0.0f, std::numbers::pi_v<f32> / 2.0f);
        settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
        settings.mMass = std::max(controller.mass, 0.0f);
        settings.mMaxStrength = std::max(controller.maxStrength, 0.0f);
        settings.mCharacterPadding = std::max(controller.padding, 0.0f);
    }
}

bool body_record::can_carry(const JPH::Body &body, JPH::Vec3Arg normal) const noexcept {
    if (!body.IsDynamic() || body.IsSensor() || character == nullptr) {
        return false;
    }
    const f32 upward = normal.Dot(character->GetUp());
    const f32 mass = character->GetMass();
    // Jolt has already resolved mass zero from the shape. An immovable body has zero inverse mass.
    return upward > 0.0f && upward >= character->GetCosMaxSlopeAngle() && mass > 0.0f
      && body.GetMotionProperties()->GetInverseMass() >= 1.0f / mass;
}

character_capsule character_capsule_of(const character_controller &controller) noexcept {
    character_capsule capsule = {};
    capsule.radius = std::max(std::abs(controller.radius), MIN_CAPSULE_DIMENSION);
    capsule.halfHeight = std::max(std::abs(controller.height) * 0.5f - capsule.radius, MIN_CAPSULE_DIMENSION);
    capsule.lift = capsule.halfHeight + capsule.radius;
    return capsule;
}

bool physics_world::state::create_character(
  ecs::entity target,
  const character_controller &controller,
  ecs::command_buffer &deferred
) {
    if (characterCount >= settings.maxCharacters) {
        ++stats.bodiesWithoutShape;
        if (!bodyLimitLoggedThisStep) {
            bodyLimitLoggedThisStep = true;
            CONJURE_LOG_ERROR(
              LOG_PHYSICS,
              "character limit reached (BODY_LIMIT_REACHED, maxCharacters = {}); entity {} stays pending",
              settings.maxCharacters,
              target
            );
        }
        // A character that waits has nothing to write the interpolated_transform its component brought, and
        // would be drawn where it stood then (#349). It comes back with the character, below.
        remove_interpolated(target, deferred);
        return false;
    }
    const u8 layer = resolve_layer(target, controller.layer);
    const math::transform pose = compose_world_pose(target);

    JPH::CharacterVirtualSettings characterSettings = {};
    fill_settings(characterSettings, controller, layer);
    JPH::Ref<JPH::CharacterVirtual> character = jolt::make_jolt_ref<JPH::CharacterVirtual>(
      &characterSettings,
      jolt::to_jolt(pose.position),
      jolt::to_jolt(pose.rotation),
      target.to_u64(),
      physicsSystem.get()
    );
    const JPH::BodyID inner = character->GetInnerBodyID();
    if (inner.IsInvalid()) {
        ++stats.bodiesWithoutShape;
        if (!bodyLimitLoggedThisStep) {
            bodyLimitLoggedThisStep = true;
            CONJURE_LOG_ERROR(
              LOG_PHYSICS,
              "body limit reached (BODY_LIMIT_REACHED); character {} stays pending",
              target
            );
        }
        remove_interpolated(target, deferred);
        return false;
    }
    character->SetLinearVelocity(jolt::to_jolt(controller.velocity));

    body_record &row = claim_row(inner, target);
    row.kind = record_kind::CHARACTER;
    row.motion = motion_type::KINEMATIC;
    row.layer = layer;
    row.hasParent = world->has_raw(target, ids.parent);
    row.characterMirror = controller;
    row.lastPulled = pose;
    row.lastScale = pose.scale;
    row.character = character;
    listed_row_changed(row);
    awake[inner.GetIndex()].store(1, std::memory_order_relaxed);
    ++characterCount;
    add_interpolated(target, deferred);
    return true;
}

void physics_world::state::rebuild_character(body_record &row, const character_controller &controller) {
    if (!authored_fields_differ(row.characterMirror, controller)) {
        return;
    }
    const u8 layer = resolve_layer(row.entity, controller.layer);
    JPH::CharacterVirtualSettings characterSettings = {};
    fill_settings(characterSettings, controller, layer);

    // The inner body keeps its id so the row (and every contact pair keyed on it) stays valid: the old
    // character's destructor frees the id and the new one is created with it.
    const character_controller &previous = row.characterMirror;
    if (controller.radius != previous.radius || controller.height != previous.height
      || controller.padding != previous.padding || layer != row.layer) {
        note_support_gone(support_state_of(row));
    }
    const JPH::RVec3 position = row.character->GetPosition();
    const JPH::Quat rotation = row.character->GetRotation();
    const JPH::Vec3 velocity = row.character->GetLinearVelocity();
    characterSettings.mInnerBodyIDOverride = row.bodyId;
    row.character = nullptr;

    JPH::Ref<JPH::CharacterVirtual> character = jolt::make_jolt_ref<JPH::CharacterVirtual>(
      &characterSettings,
      position,
      rotation,
      row.entity.to_u64(),
      physicsSystem.get()
    );
    character->SetLinearVelocity(velocity);
    row.character = character;
    row.layer = layer;
    row.characterMirror = controller;
}

void physics_world::state::step_characters(f32 fixedDeltaTime) {
    refresh_row_lists();
    const JPH::Vec3 joltGravity = jolt::to_jolt(gravity);
    for (const u32 rowIndex : characterRows) {
        body_record &row = records[rowIndex];
        if (row.is_free() || row.kind != record_kind::CHARACTER || row.character == nullptr) {
            continue;
        }
        const character_controller *controller = read_counting<character_controller>(row.entity);
        if (controller == nullptr) {
            if (!row.hasDesiredVelocity) {
                row.stepVelocity = math::vec3(0.0f);
            }
            row.walkedVelocity = math::vec3(0.0f);
            continue;
        }
        JPH::CharacterVirtual &character = *row.character;
        const f32 stepHeight = std::max(controller->stepHeight, 0.0f);
        JPH::CharacterVirtual::ExtendedUpdateSettings extended = {};
        extended.mStickToFloorStepDown = has_flag(controller->flags, character_flags::STICK_TO_FLOOR)
          ? JPH::Vec3(0.0f, -stepHeight, 0.0f)
          : JPH::Vec3::sZero();
        extended.mWalkStairsStepUp = has_flag(controller->flags, character_flags::WALK_STAIRS)
          ? JPH::Vec3(0.0f, stepHeight, 0.0f)
          : JPH::Vec3::sZero();

        // A queued character_move replaces the component's velocity for this step (the push never
        // writes the component, which the push system declares as a read).
        JPH::Vec3 velocity = jolt::to_jolt(row.hasDesiredVelocity ? row.stepVelocity : controller->velocity);
        row.hasDesiredVelocity = false;

        // The ground state is the one the last update left: where the character stands as this step starts.
        const JPH::CharacterBase::EGroundState groundState = character.GetGroundState();
        const bool grounded = groundState == JPH::CharacterBase::EGroundState::OnGround;
        const JPH::Vec3 up = character.GetUp();
        const bool repositioned = row.skipGroundCarry;
        if (row.skipGroundCarry) {
            // Moved to a new position since its last step: that ground state describes the place it left, so
            // this step carries nothing (the teleport cleared carriedVelocity) and the next one looks again.
            row.skipGroundCarry = false;
        } else if (grounded) {
            // The ground may have changed its velocity since the last update (a platform the push just
            // moved): ask its body again, as Jolt's own character sample does, and carry the character with
            // the horizontal part (code sweep F421).
            character.UpdateGroundVelocity();
            const JPH::Vec3 groundVelocity = character.GetGroundVelocity();
            row.carriedVelocity = jolt::from_jolt(groundVelocity - groundVelocity.Dot(up) * up);
        } else if (groundState != JPH::CharacterBase::EGroundState::InAir) {
            // It touches ground that does not carry it (too steep, or under its edge only): what the last
            // ground gave it ends here. Kept, it would push the character along a slope it slides down, and
            // where CancelVelocityTowardsSteepSlopes below takes that push out again, the pull would still
            // subtract it and report a velocity the character does not have. In the air it stays: a jump
            // keeps the speed of the platform it left.
            row.carriedVelocity = math::vec3(0.0f);
        }
        if (has_flag(controller->flags, character_flags::APPLY_GRAVITY)) {
            if (grounded) {
                // Grounded: the vertical component follows the ground (what Jolt's own character sample
                // does) unless the script set an upward velocity this step, which is a jump.
                const f32 vertical = velocity.Dot(up);
                const f32 groundVertical = character.GetGroundVelocity().Dot(up);
                if (vertical - groundVertical < 0.1f) {
                    velocity += (groundVertical - vertical) * up;
                }
            } else {
                velocity += joltGravity * fixedDeltaTime;
            }
        }
        // The pull subtracts the same vector again, so nothing compounds from step to step.
        velocity += jolt::to_jolt(row.carriedVelocity);
        velocity = character.CancelVelocityTowardsSteepSlopes(velocity);
        character.SetLinearVelocity(velocity);

        // An upward move (including a rising lift) must still meet the body overhead. A stair also
        // begins with an upward sweep, which a body touching the head would block at its very start.
        rider_filter riders = {};
        if (!repositioned && velocity.Dot(up) <= 0.0f) {
            riders.remember(row, *physicsSystem);
            if (!riders.empty()) {
                character.SetListener(&riders);
                extended.mWalkStairsStepUp = JPH::Vec3::sZero();
            }
        }
        const JPH::RVec3 start = character.GetPosition();
        const JPH::ObjectLayer objectLayer = jolt::object_layer(row.layer, motion_type::KINEMATIC);
        character.ExtendedUpdate(
          fixedDeltaTime,
          joltGravity,
          extended,
          physicsSystem->GetDefaultBroadPhaseLayerFilter(objectLayer),
          physicsSystem->GetDefaultLayerFilter(objectLayer),
          JPH::BodyFilter(),
          JPH::ShapeFilter(),
          *tempAllocator
        );
        character.SetListener(nullptr);
        // Friction follows the motion actually achieved, including what the ground contributed.
        // A character pressing into a wall must not drive a crate forward while standing still.
        const JPH::Vec3 moved = JPH::Vec3(character.GetPosition() - start);
        const JPH::Vec3 along = moved - up * moved.Dot(up);
        const JPH::Vec3 walked = along / fixedDeltaTime;
        riders.carry(row, *physicsSystem, jolt::to_jolt(row.walkedVelocity), walked, fixedDeltaTime);
        row.walkedVelocity = jolt::from_jolt(walked);
        row.stepVelocity = row.walkedVelocity;
        // The character has made its move, and what it carries makes the same move during the Jolt step. Until
        // then the inner body waits under the load: one step ahead, the round head would tip it over backwards.
        if (!riders.empty() && !along.IsNearZero()) {
            place_inner_body(*physicsSystem, row, character.GetPosition() - along);
            row.trailsLoad = true;
        }
    }
}

void physics_world::state::settle_trailing_characters() {
    for (const u32 rowIndex : characterRows) {
        body_record &row = records[rowIndex];
        if (!row.trailsLoad) {
            continue;
        }
        row.trailsLoad = false;
        place_inner_body(*physicsSystem, row, row.character->GetPosition());
    }
}

void physics_world::state::pull_characters() {
    refresh_row_lists();
    for (const u32 rowIndex : characterRows) {
        body_record &row = records[rowIndex];
        if (row.is_free() || row.kind != record_kind::CHARACTER || row.character == nullptr) {
            continue;
        }
        character_controller *controller = write_counting<character_controller>(row.entity);
        if (controller == nullptr) {
            continue;
        }
        const JPH::CharacterVirtual &character = *row.character;
        // The capsule is never scaled; lastScale is the entity's world scale as the last push that looked at
        // its transform saw it, and the render pose carries it.
        math::transform current = {};
        current.position = jolt::from_jolt(character.GetPosition());
        current.rotation = jolt::from_jolt(character.GetRotation());
        current.scale = row.lastScale;

        scene::interpolated_transform *interpolated = write<scene::interpolated_transform>(row.entity);
        if (interpolated != nullptr) {
            interpolated->previous = row.firstPull ? current : interpolated->current;
            interpolated->current = current;
            interpolated->previous.scale = row.lastScale;
        }
        row.firstPull = false;
        row.awaitingPull = false;
        row.lastPulled = current;

        // Jolt keeps the velocity the step gave it; without the ground's share it is the character's own
        // again: relative to the ground it stands on, or to the ground it last stood on while it is in the air.
        controller->velocity = jolt::from_jolt(character.GetLinearVelocity()) - row.carriedVelocity;
        controller->ground = to_ground_state(character.GetGroundState());
        controller->groundNormal = controller->ground == ground_state::IN_AIR
          ? math::vec3(0.0f, 1.0f, 0.0f)
          : jolt::from_jolt(character.GetGroundNormal());
        controller->groundEntity = controller->ground == ground_state::IN_AIR
          ? ecs::NULL_ENTITY
          : ecs::entity::from_u64(character.GetGroundUserData());
        row.characterMirror.velocity = controller->velocity;
        row.characterMirror.ground = controller->ground;
        row.characterMirror.groundNormal = controller->groundNormal;
        row.characterMirror.groundEntity = controller->groundEntity;
        write_local_pose(row.entity, current);
    }
}
}
