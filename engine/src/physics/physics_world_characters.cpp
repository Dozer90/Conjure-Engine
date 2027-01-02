#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/containers/small_vector.h"
#include "conjure/core/log.h"
#include "conjure/core/math/math_utils.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"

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
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <utility>

namespace conjure::physics {

namespace {

    constexpr f32 MIN_CAPSULE_DIMENSION = 0.01f;

    // OnGround is the last sweep's answer. The push may have removed the supporting body or
    // replaced it with a sensor. Check its full Jolt id outside PhysicsSystem::Update.
    [[nodiscard]] bool has_jump_support(const JPH::PhysicsSystem &system, const JPH::CharacterVirtual &character) {
        const JPH::BodyID id = character.GetGroundBodyID();
        const auto *body = id.IsInvalid() ? nullptr : system.GetBodyLockInterfaceNoLock().TryGetBody(id);
        return body != nullptr && !body->IsSensor();
    }

    // Jolt retains a rejected contact in GetActiveContacts(), so a crate still on the head is visible
    // again on the next step. A body filter on the query would lose it every other step.
    // The inner capsule keeps its solid contact throughout.
    class rider_filter final : public JPH::CharacterContactListener {
        private:
            // Jolt collects at most 256 hits by default. MoveToContact can append its one extra hit.
            core::small_vector<JPH::BodyID, 257> mRiders = {};
            one_way_filter &mFilter;
            const JPH::PhysicsSystem &mSystem;
            f32 mStairReach = 0.0f;
            f32 mStepHeight = 0.0f;

        public:
            rider_filter(one_way_filter &filter, const JPH::PhysicsSystem &system, f32 stairReach, f32 height) :
              mFilter(filter), mSystem(system), mStairReach(stairReach), mStepHeight(height) {}

            void remember(const body_record &row, const JPH::PhysicsSystem &system) {
                // The virtual contacts include predictions. Check Jolt's last pair cache for an actual
                // inner-body contact and resolve the full id against this push's bodies and masses.
                for (const auto &contact : row.character->GetActiveContacts()) {
                    if (contact.mMotionTypeB != JPH::EMotionType::Dynamic || contact.mIsSensorB
                      || contact.mDistance > 0.0f || contact.mBodyB.IsInvalid()) {
                        continue;
                    }
                    const JPH::Body *body = system.GetBodyLockInterfaceNoLock().TryGetBody(contact.mBodyB);
                    if (body != nullptr && row.can_carry(*body, -contact.mContactNormal)
                      && system.WereBodiesInContact(row.bodyId, contact.mBodyB)) {
                        mRiders.push_back(contact.mBodyB);
                    }
                }
            }

            [[nodiscard]] bool empty() const noexcept {
                return mRiders.empty();
            }

            bool OnContactValidate(
              const JPH::CharacterVirtual *actor,
              const JPH::BodyID &id,
              const JPH::SubShapeID &shape
            ) override {
                if (!mFilter.empty()) {
                    const auto *body = mSystem.GetBodyLockInterfaceNoLock().TryGetBody(id);
                    if (body != nullptr && !mFilter.accepts_character(*actor, *body, shape, mStairReach, mStepHeight)) {
                        return false;
                    }
                }
                return std::find(mRiders.begin(), mRiders.end(), id) == mRiders.end();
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

    constexpr f32 COUNTER_SLIDE_SECONDS = 0.25f;
    constexpr f32 MIN_WALKING_SPEED = 0.01f;      // metres per second

    // Before the body step the owner thread can read the support directly. Use the full id: a
    // platform removed since the last sweep can no longer change the speed the character acquired.
    void slide_on_ground(
      body_record &row,
      const JPH::PhysicsSystem &system,
      f32 gravityStep,
      JPH::Vec3Arg walking,
      f32 kept
    ) {
        const JPH::CharacterVirtual &character = *row.character;
        const JPH::Body *ground = system.GetBodyLockInterfaceNoLock().TryGetBody(character.GetGroundBodyID());
        if (ground == nullptr || !ground->IsInBroadPhase()) {
            return;
        }
        const JPH::Vec3 up = character.GetUp();
        const JPH::Vec3 speed = ground->GetPointVelocity(character.GetGroundPosition());
        const JPH::Vec3 target = speed - speed.Dot(up) * up;
        const JPH::Vec3 previous = jolt::to_jolt(row.carriedVelocity);
        const JPH::Vec3 change = target - previous;
        // Jolt combines friction by geometric mean. Limit the whole change, including a turn at
        // constant speed. Walking and lift motion never enter this calculation.
        const f32 friction = std::sqrt(std::max(0.0f, row.surface.friction * ground->GetFriction()));
        const f32 limit = friction * gravityStep;
        const f32 distance = change.Length();
        JPH::Vec3 carried = distance > limit ? previous + change * (limit / distance) : target;
        // Feet can work against a slide where a box cannot. Leave the part that already goes the way it walks.
        const f32 pace = walking.Length();
        if (kept < 1.0f && pace > MIN_WALKING_SPEED) {
            const JPH::Vec3 slide = carried - target;
            const JPH::Vec3 way = walking / pace;
            const JPH::Vec3 along = std::max(slide.Dot(way), 0.0f) * way;
            carried = target + along + (slide - along) * kept;
        }
        row.carriedVelocity = jolt::from_jolt(carried);
    }

    /// <summary>
    /// The share of a slide that is left after one step of walking. Independent of the step's length: what
    /// 'counter' takes is measured over a quarter of a second.
    /// </summary>
    [[nodiscard]] f32 slide_kept(f32 counter, f32 fixedDeltaTime) noexcept {
        if (!(counter > 0.0f)) {
            return 1.0f;
        }
        return counter >= 1.0f ? 0.0f : std::pow(1.0f - counter, fixedDeltaTime / COUNTER_SLIDE_SECONDS);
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
  const math::transform &pose,
  ecs::command_buffer &deferred
) {
    if (characterCount >= settings.maxCharacters) {
        ++stats.bodiesWithoutShape;
        if (!queryOnly && !bodyLimitLoggedThisStep) {
            bodyLimitLoggedThisStep = true;
            CONJURE_LOG_ERROR(
              LOG_PHYSICS,
              "character limit reached (BODY_LIMIT_REACHED, maxCharacters = {}); entity {} stays pending",
              settings.maxCharacters,
              scene::label_of(*world, target)
            );
        }
        // A character that waits has nothing to write the interpolated_transform its component brought, and
        // would be drawn where it stood then (#349). It comes back with the character, below.
        remove_interpolated(target, deferred);
        return false;
    }
    const u8 layer = resolve_layer(target, controller.layer);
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
        if (!queryOnly && !bodyLimitLoggedThisStep) {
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

bool physics_world::character_try_jump(ecs::entity target, f32 speed) noexcept {
    if (!mState->is_owner_thread() || mState->busy.load(std::memory_order_acquire)
      || !std::isfinite(speed) || speed <= 0.0f) {
        return false;
    }
    body_record *row = mState->find_row(target);
    if (row == nullptr || row->character == nullptr || row->skipGroundCarry || row->jumpSpeed != 0.0f
      || row->character->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround
      || !has_jump_support(*mState->physicsSystem, *row->character)) {
        return false;
    }
    row->jumpSpeed = speed;
    return true;
}

void physics_world::state::step_characters(f32 fixedDeltaTime) {
    refresh_row_lists();
    const JPH::Vec3 joltGravity = jolt::to_jolt(gravity);
    for (const u32 rowIndex : characterRows) {
        body_record &row = records[rowIndex];
        if (row.is_free() || row.kind != record_kind::CHARACTER || row.character == nullptr) {
            continue;
        }
        const f32 requested = std::exchange(row.jumpSpeed, 0.0f);
        const character_controller *controller = read_counting<character_controller>(row.entity);
        if (controller == nullptr) {
            if (!row.hasDesiredVelocity) {
                row.stepVelocity = math::vec3(0.0f);
            }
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
        bool released = false;
        const bool dropping = !oneWay.empty() && oneWay.passing_ground(character, released);
        const bool grounded = !dropping && groundState == JPH::CharacterBase::EGroundState::OnGround;
        if (dropping) {
            extended.mStickToFloorStepDown = JPH::Vec3::sZero();
            extended.mWalkStairsStepUp = JPH::Vec3::sZero();
        }
        const JPH::Vec3 up = character.GetUp();
        const bool repositioned = row.skipGroundCarry;
        const platform_leave policy = controller->whenLeavingAPlatform;
        const bool keepEdge = policy == platform_leave::KEEP_ALL_SPEED
          || policy == platform_leave::KEEP_ALL_BUT_DOWNWARD_SPEED;
        if (row.skipGroundCarry) {
            // Moved to a new position since its last step: that ground state describes the place it left, so
            // this step carries nothing (the teleport cleared carriedVelocity) and the next one looks again.
            row.skipGroundCarry = false;
            row.carrier = {};
        } else if (!controller->rideMovingGround || (dropping && !released)) {
            row.carriedVelocity = math::vec3(0.0f);
            row.carrier = {};
        } else if (grounded || released) {
            // The ground may have changed its velocity since the last update (a platform the push just
            // moved): ask its body again, as Jolt's own character sample does, and carry the character with
            // the horizontal part (code sweep F421).
            character.UpdateGroundVelocity();
            if (controller->slideOnMovingGround) {
                slide_on_ground(
                  row,
                  *physicsSystem,
                  joltGravity.Length() * fixedDeltaTime,
                  velocity - velocity.Dot(up) * up,
                  slide_kept(controller->counterSlide, fixedDeltaTime)
                );
            } else {
                const JPH::Vec3 groundVelocity = character.GetGroundVelocity();
                row.carriedVelocity = jolt::from_jolt(groundVelocity - groundVelocity.Dot(up) * up);
            }
            row.carrier = character.GetGroundBodyID();
        } else if (groundState != JPH::CharacterBase::EGroundState::InAir
          && (!keepEdge || row.carrier.IsInvalid() || row.carrier != character.GetGroundBodyID())) {
            // A rounded lip may still be the platform just left. Only the two full-speed policies carry
            // through it, and never onto a different body's slope.
            // It touches ground that does not carry it (too steep, or under its edge only): what the last
            // ground gave it ends here. Kept, it would push the character along a slope it slides down, and
            // where CancelVelocityTowardsSteepSlopes below takes that push out again, the pull would still
            // subtract it and report a velocity the character does not have. In the air it stays: a jump
            // keeps the speed of the platform it left.
            row.carriedVelocity = math::vec3(0.0f);
            row.carrier = {};
        }
        // The default keeps the original lift threshold, including the vertical rule after teleport.
        // For other choices distinguish an upward input from the speed a rising lift wrote last step.
        const bool choose = grounded && !repositioned && controller->rideMovingGround
          && policy != platform_leave::KEEP_SIDEWAYS_SPEED;
        const f32 groundVertical = controller->rideMovingGround ? character.GetGroundVelocity().Dot(up) : 0.0f;
        const f32 vertical = velocity.Dot(up);
        // An explicit speed is unambiguous even when it equals the lift speed the last pull wrote.
        // Only the legacy Move path infers a jump from a change of velocity.
        const bool launch = requested > 0.0f && grounded && !repositioned
          && has_jump_support(*physicsSystem, character);
        const bool jump = launch || (choose && vertical > 0.0f && vertical != character.GetLinearVelocity().Dot(up));
        const bool keepRise = policy == platform_leave::KEEP_ALL_BUT_DOWNWARD_SPEED && groundVertical > 0.0f;
        const f32 departure = policy == platform_leave::KEEP_ALL_SPEED || keepRise ? groundVertical : 0.0f;
        const bool applyGravity = has_flag(controller->flags, character_flags::APPLY_GRAVITY);
        const bool followLift = vertical - groundVertical < 0.1f
          || (choose && !jump && policy == platform_leave::DROP_SPEED);
        if (released && controller->rideMovingGround && !repositioned) {
            // Start falling with the chosen share once. Replace a vertical share inherited from the
            // lift, but keep a new velocity the script supplied for this step.
            if (policy == platform_leave::DROP_SPEED) {
                row.carriedVelocity = math::vec3(0.0f);
            }
            const bool inherited = applyGravity && vertical == character.GetLinearVelocity().Dot(up);
            velocity += (departure - (inherited ? vertical : 0.0f)) * up;
            row.carrier = {};
        }
        if (jump) {
            if (launch) {
                velocity = velocity - vertical * up + requested * up;
            }
            if (policy == platform_leave::DROP_SPEED) {
                row.carriedVelocity = math::vec3(0.0f);
            }
            velocity += departure * up;
            extended.mStickToFloorStepDown = JPH::Vec3::sZero();
        } else if (applyGravity) {
            if (grounded) {
                // Grounded: the vertical component follows the ground (what Jolt's own character sample
                // does) unless the script set an upward velocity this step, which is a jump.
                if (followLift) {
                    velocity += (groundVertical - vertical) * up;
                }
            } else {
                velocity += joltGravity * fixedDeltaTime;
            }
        }
        // The pull subtracts the same vector again, so nothing compounds from step to step.
        velocity += jolt::to_jolt(row.carriedVelocity);
        if (!dropping) {
            velocity = character.CancelVelocityTowardsSteepSlopes(velocity);
        }
        character.SetLinearVelocity(velocity);

        // An upward move (including a rising lift) must still meet the body overhead. A stair also
        // begins with an upward sweep, which a body touching the head would block at its very start.
        rider_filter riders(oneWay, *physicsSystem, stepHeight + extended.mWalkStairsStepForwardTest,
          grounded && !jump ? extended.mWalkStairsStepUp.GetY() : 0.0f);
        if (!oneWay.empty()) {
            character.SetListener(&riders);
        }
        const bool walksUnder = has_flag(controller->flags, character_flags::WALK_UNDER_OBJECTS);
        if (walksUnder && !repositioned && velocity.Dot(up) <= 0.0f) {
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
        if (!oneWay.empty()) {
            oneWay.touched_character(character);
        }
        if (choose && !jump && character.GetGroundState() != JPH::CharacterBase::EGroundState::OnGround) {
            // Walking off is known only after the sweep. Keep the character's own part in the pull,
            // replacing a lift's share once, with no change to the movement already simulated.
            if (auto *platform = platform_of(row.entity); platform != nullptr) {
                platform->departed = true;
                platform->sweepVertical = velocity.Dot(up);
            }
            JPH::Vec3 leaving = character.GetLinearVelocity();
            if (policy == platform_leave::DROP_SPEED) {
                leaving -= jolt::to_jolt(row.carriedVelocity);
                row.carriedVelocity = math::vec3(0.0f);
            }
            leaving += (departure - (applyGravity && followLift ? groundVertical : 0.0f)) * up;
            character.SetLinearVelocity(leaving);
        }
        // Friction follows the motion actually achieved, including what the ground contributed.
        // A character pressing into a wall must not drive a crate forward while standing still.
        const JPH::Vec3 moved = JPH::Vec3(character.GetPosition() - start);
        row.stepVelocity = jolt::from_jolt((moved - up * moved.Dot(up)) / fixedDeltaTime);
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
