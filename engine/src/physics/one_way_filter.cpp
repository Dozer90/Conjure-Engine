#include "physics/one_way_filter.h"

#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/scene/components.h"

#include <Jolt/Geometry/ClosestPoint.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <tuple>

namespace conjure::physics {

namespace {
    // The highest kerb between two surfaces that still count as one floor. It is Jolt's default convex
    // radius, about what a rounded box rides over.
    constexpr f32 KERB = JPH::cDefaultConvexRadius;
    // Two surfaces within 60 degrees can be one floor, for example a ramp and the ground before it.
    constexpr f32 SAME_FLOOR = 0.5f;
    // A body that tips over a corner can lose the platform for about this long, because Jolt rounds the corner.
    constexpr f32 HOP_SECONDS = 0.05f;
    // A body that moves exactly sideways still closes in by rounding.
    constexpr f32 CLOSING = 2.0e-4f;
    // How far below a DropThrough still finds what the actor stands on.
    constexpr f32 DROP_REACH = 0.02f;
    // A DropThrough that something else holds up ends after this time, and every one after the limit. A body
    // catches a platform that goes away at v after 2v/g, so the limit covers 9.8 m/s.
    constexpr f32 DROP_HELD_SECONDS = 0.5f;
    constexpr f32 DROP_LIMIT_SECONDS = 2.0f;
    // Of a time that is counted in steps.
    constexpr f32 ROUNDING = 1.0e-4f;
    // An ordinary floor matters only to a body that can be at a one-way platform in the next step. This covers a
    // push of 30 m/s that nobody could foresee.
    constexpr f32 REACH = 0.5f;
    // Past this many platforms, looking for a near one costs more than to remember every floor.
    constexpr usize FEW_PLATFORMS = 32;

    [[nodiscard]] const one_way_surface *find_face(const std::vector<one_way_surface> &faces, JPH::SubShapeID shape) {
        for (const auto &face : faces) {
            if ((shape.GetValue() & face.mask) == face.prefix) {
                return &face;
            }
        }
        return nullptr;
    }

    // The same collider after its compound changed.
    [[nodiscard]] const one_way_surface *find_collider(
      const std::vector<one_way_surface> &faces, u64 part, leaf_kind kind
    ) {
        const auto found = std::find_if(faces.begin(), faces.end(), [&](const one_way_surface &face) {
            return face.part.to_u64() == part && face.kind == kind;
        });
        return found == faces.end() ? nullptr : &*found;
    }
}

void one_way_filter::motion::push(const pose &next) noexcept {
    before = count == 0 ? next : now;
    now = next;
    count = std::min(count + 1, 2u);
}

one_way_filter::leaf_key one_way_filter::key_of(
  const contact_parts &parts, const JPH::Body &actor, JPH::SubShapeID leaf
) {
    JPH::SubShapeID remainder;
    const auto *shape = actor.GetShape()->GetLeafShape(leaf, remainder);
    return {
      part_of(parts.compounds, actor, leaf).entity.to_u64(),
      shape != nullptr ? shape->GetSubType() : JPH::EShapeSubType::Empty
    };
}

/*===========================================================================*/
/*===========================================================================*/
// What the callbacks read

const one_way_surface *one_way_filter::piece_of(JPH::BodyID platform, JPH::SubShapeID shape) const {
    const auto found = mFaces.find(platform.GetIndexAndSequenceNumber());
    return found == mFaces.end() ? nullptr : find_face(found->second, shape);
}

const one_way_filter::track *one_way_filter::find(JPH::BodyID id) const {
    const auto index = id.GetIndex();
    return index < mTracks.size() && mTracks[index].id == id ? &mTracks[index] : nullptr;
}

std::span<const one_way_filter::memory> one_way_filter::memories_of(JPH::BodyID id) const {
    const auto *row = find(id);
    return row == nullptr ? std::span<const memory>() : std::span<const memory>(row->memories);
}

bool one_way_filter::is_character(JPH::BodyID id) const {
    return id.GetIndex() < mParts->records.size()
      && mParts->records[id.GetIndex()].kind == record_kind::CHARACTER;
}

// A body without a row has not moved since the filter began, so it is where it was.
one_way_filter::motion one_way_filter::motion_of(const JPH::Body &body, bool character) const {
    const auto *row = find(body.GetID());
    if (row != nullptr && row->step.count != 0) {
        return character ? row->update : row->step;
    }
    motion still = {};
    still.push(one_way::at(body));
    return still;
}

bool one_way_filter::asked(JPH::BodyID actor, JPH::BodyID platform, u64 part) const {
    return std::any_of(mRequests.begin(), mRequests.end(), [&](const request &value) {
        return value.covers(actor, platform, part);
    });
}

one_way_filter::meeting one_way_filter::meet(
  const JPH::Body &actor, JPH::SubShapeID leaf, const JPH::Body &platform,
  const one_way_surface &piece, const plane &face
) const {
    meeting here{actor, platform, piece, leaf, key_of(*mParts, actor, leaf), memories_of(actor.GetID())};
    here.face = face;
    here.character = is_character(actor.GetID())
      ? mParts->records[actor.GetID().GetIndex()].character.GetPtr() : nullptr;
    here.dt = here.character != nullptr ? mUpdateTime : mStepTime;
    const auto load = motion_of(actor, here.character != nullptr);
    const auto base = motion_of(platform, here.character != nullptr);
    here.known = load.known() && base.known();
    here.before = one_way::relative_to(load.before, base.before);
    here.now = one_way::relative_to(load.now, base.now);
    here.platformNow = base.now;
    const auto prior = mPriorFaces.find(platform.GetID().GetIndexAndSequenceNumber());
    if (prior != mPriorFaces.end()) {
        // A joined piece moved inside its platform since the last step. Take the actor's place along, so that
        // it is seen from where the piece is now.
        if (const auto *old = find_collider(prior->second, piece.part.to_u64(), piece.kind)) {
            const auto by = one_way::move_of(*old, piece);
            const auto &[position, rotation] = here.before;
            here.before = {by.position + by.rotation * JPH::Vec3(position), by.rotation * rotation};
        }
    }
    return here;
}

// A surface of any platform in the space of this one, or nothing when its body is gone.
std::optional<one_way_filter::plane> one_way_filter::seen_from(
  const meeting &here, JPH::BodyID platform, const plane &face
) const {
    if (platform == here.platform.GetID()) {
        return face;
    }
    const auto *body = mParts->bodies.TryGetBody(platform);
    if (body == nullptr) {
        return std::nullopt;
    }
    const auto where = motion_of(*body, here.character != nullptr).now;
    return one_way::moved(face, one_way::relative_to(where, here.platformNow));
}

/*===========================================================================*/
/*===========================================================================*/
// The rule

// The nearest surface that this leaf met last and that runs on through here gives its answer. What a body asked
// to drop through runs on as well, past a seam to a piece that did not bear it.
std::optional<bool> one_way_filter::goes_on(const meeting &here, const contact *touch) const {
    std::optional<bool> result = std::nullopt;
    std::tuple<f32, bool, bool> nearest = {};
    const bool pressed = touch != nullptr && touch->normal.Dot(here.face.normal) <= -one_way::FACING;
    const auto consider = [&](JPH::BodyID platform, const plane &surface, bool solid) {
        const auto face = seen_from(here, platform, surface);
        if (!face || face->normal.Dot(here.face.normal) < SAME_FLOOR) {
            return;
        }
        const f32 distance = std::abs(face->normal.Dot(here.top - face->point));
        if (distance > (solid ? std::max(KERB, here.climb) : KERB)) {
            return;
        }
        // The lift under a thin plate does not run on through the platform that the plate meets from below.
        if (solid && pressed && distance > mSlack && platform != here.platform.GetID()) {
            return;
        }
        const std::tuple rank(distance <= mSlack ? 0.0f : distance, platform != here.platform.GetID(), !solid);
        if (!result || rank < nearest) {
            result = solid;
            nearest = rank;
        }
    };
    for (const auto &other : mRequests) {
        if (other.actor == here.actor.GetID()
          && !other.covers(other.actor, here.platform.GetID(), here.piece.part.to_u64())) {
            consider(other.platform, other.face, false);
        }
    }
    // A surface from longer ago carries a ball through its hops, but not a body that has come round from below.
    const bool close = here.known && !here.memories.empty()
      && one_way::depth_below(*here.actor.GetShape(), here.leaf, here.before, here.face) <= KERB;
    for (const auto &other : here.memories) {
        const bool lately = static_cast<f32>(other.age) * here.dt <= HOP_SECONDS + ROUNDING;
        if (other.leaf == here.key && (lately || close)
          && (!other.under || other.platform == here.platform.GetID())) {
            consider(other.platform, other.face, other.solid);
        }
    }
    return result;
}

bool one_way_filter::stands(const meeting &here) const {
    if (here.character != nullptr) {
        return here.character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    }
    return std::any_of(here.memories.begin(), here.memories.end(), [&](const memory &other) {
        const auto face = other.solid && other.age == 0 && !other.under
          ? seen_from(here, other.platform, other.face) : std::nullopt;
        return face && face->normal.Dot(here.face.normal) >= SAME_FLOOR;
    });
}

// Another part of the body can still hang below the floor that this part is about to land on, for example the
// feet of a table that turned round halfway through. It then has to come back out first. The same holds for the
// part itself when it meets an inner corner of a hilly floor from below.
bool one_way_filter::hangs_below(const meeting &here) const {
    const auto &shape = *here.actor.GetShape();
    const auto &platform = *here.platform.GetShape();
    const auto up = here.face.normal;
    const auto goes_through = [&](const plane &face) {
        return face.normal.Dot(up) >= SAME_FLOOR && std::abs(face.normal.Dot(here.top - face.point)) <= KERB;
    };
    bool inside = false;
    for (const auto &other : here.memories) {
        if (other.leaf == here.key || other.under || other.age != 0 || !(other.solid || other.inside)) {
            continue;
        }
        const bool own = other.platform == here.platform.GetID();
        const auto face = seen_from(here, other.platform, other.face);
        if ((other.solid && own) || (face && goes_through(*face))) {
            if (other.solid) {
                return false;       // the body stands on this floor already
            }
            inside = true;
        }
    }
    if (inside || !here.known) {
        return inside;
    }

    // No contact tells of a part that passed through a thin floor within one step. Look up from where its middle
    // was one step ago for a piece of this floor above it. A part that this platform held last did not pass, even
    // if it sank in.
    const auto center = here.before.position + here.before.rotation * shape.GetCenterOfMass();
    const auto look_up = [&](const JPH::TransformedShape &leaf) {
        const auto id = leaf.mSubShapeIDCreator.GetID();
        const auto middle = one_way::beside(JPH::Vec3(leaf.mShapePositionCOM), up);
        const f32 depth = up.Dot(here.top - middle);
        if (inside || depth <= mSlack) {
            return;
        }
        const auto key = key_of(*mParts, here.actor, id);
        if (std::any_of(here.memories.begin(), here.memories.end(), [&](const memory &other) {
              return other.leaf == key && (other.silent || other.solid) && other.platform == here.platform.GetID();
            })) {
            return;
        }
        const JPH::RayCast ray{middle - platform.GetCenterOfMass(), (depth + KERB) * up};
        const auto goes_on_above = [&](const JPH::RayCastResult &hit) {
            if (const auto *piece = piece_of(here.platform.GetID(), hit.mSubShapeID2)) {
                const auto point = ray.GetPointOnRay(hit.mFraction) + platform.GetCenterOfMass();
                const auto above = one_way::surface_of(platform, *piece, hit.mSubShapeID2, point).face;
                const f32 tilt = above.normal.Dot(up);
                inside |= tilt >= SAME_FLOOR
                  && std::abs(up.Dot(point - here.top) + above.normal.Dot(above.point - point) / tilt) <= KERB;
            }
        };
        JPH::RayCastSettings settings = {};
        settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
        one_way::each_hit<JPH::CastRayCollector, decltype(goes_on_above)> hits(goes_on_above);
        platform.CastRay(ray, settings, {}, hits);
    };
    one_way::visit_leaves(shape, center, here.before.rotation, JPH::AABox::sBiggest(), look_up);
    return inside;
}

// The one-way piece below the middle of the leaf, or up to a kerb below its foot.
std::optional<one_way_filter::footing> one_way_filter::ground_under(const meeting &here) const {
    const auto &platform = *here.platform.GetShape();
    const auto axis = jolt::to_jolt(here.piece.normal);
    const auto leaf = one_way::leaf_of(*here.actor.GetShape(), here.leaf, here.now.rotation);
    const auto middle = one_way::beside(JPH::Vec3(leaf.mShapePositionCOM), axis);
    const auto start = JPH::Vec3(here.now.position) + here.now.rotation * here.actor.GetShape()->GetCenterOfMass()
      + middle - platform.GetCenterOfMass();
    const JPH::RayCast ray{start, -axis * (axis.Dot(middle) - one_way::foot_offset(leaf, axis) + KERB)};
    JPH::RayCastResult hit;
    if (!platform.CastRay(ray, {}, hit)) {
        return std::nullopt;
    }
    const auto *piece = piece_of(here.platform.GetID(), hit.mSubShapeID2);
    const auto point = ray.GetPointOnRay(hit.mFraction) + platform.GetCenterOfMass();
    if (piece == nullptr || one_way::surface_of(platform, *piece, hit.mSubShapeID2, point).away) {
        return std::nullopt;
    }
    return footing{piece, point};
}

// For a body that stands or lands on it, one mesh is one surface: the far side of a hill holds as well.
bool one_way_filter::on_this_mesh(const meeting &here) const {
    if (here.piece.kind != leaf_kind::MESH) {
        return false;
    }
    if (std::any_of(here.memories.begin(), here.memories.end(), [&](const memory &other) {
          return other.leaf == here.key && other.solid && !other.under && other.kind == leaf_kind::MESH
            && other.platform == here.platform.GetID() && other.part == here.piece.part.to_u64();
      })) {
        return true;
    }
    // It lands in this step if it was above the ground under its middle, and nearly touches it now.
    const auto ground = ground_under(here);
    return ground && ground->piece->kind == leaf_kind::MESH && ground->piece->part == here.piece.part
      && one_way::depth_below(*here.actor.GetShape(), here.leaf, here.before,
        {jolt::to_jolt(here.piece.normal), ground->point}) <= mSlack;
}

// 'ask' gives the closest contact, or null when there is none. A character looks for it only when he has to.
template <class Ask>
bool one_way_filter::bears(const meeting &here, const Ask &ask) const {
    const auto &shape = *here.actor.GetShape();
    const auto up = here.face.normal;
    const auto velocity = here.character != nullptr
      ? here.character->GetLinearVelocity() : here.actor.GetLinearVelocity();

    if (here.platform.IsDynamic()) {
        const contact *hit = ask();
        if (hit == nullptr) {
            return false;
        }
        if (hit->normal.Dot(up) <= -one_way::FACING) {
            // The platform is the one that lands. Only a body that rises by itself opens its underside.
            // What went in from beside can end up nearer to the underside, and goes on.
            for (const auto &other : here.memories) {
                if (other.leaf == here.key && (other.under || !other.solid)
                  && other.platform == here.platform.GetID()) {
                    return other.solid;
                }
            }
            // Without a pose from before, one was put on the other.
            const auto upward = here.platformNow.rotation * up;
            return stands(here) || (!here.known && hit->depth <= KERB)
              || velocity.Dot(upward) <= std::max(0.0f, -here.platform.GetLinearVelocity().Dot(upward));
        }
    }

    // A body brings its contact along. A character would have to look for it.
    if (const auto answer = goes_on(here, here.character == nullptr ? ask() : nullptr)) {
        return *answer;
    }

    const f32 below = one_way::depth_below(shape, here.leaf, here.now, here.face);
    const contact *hit = nullptr;
    if (here.known) {
        bool above = one_way::depth_below(shape, here.leaf, here.before, here.face) <= mSlack;
        if (!above && below <= mSlack) {
            hit = ask();
            above = hit != nullptr && hit->depth <= one_way::TOUCHING;
        }
        if (above) {
            return !hangs_below(here);
        }
    } else if (below <= mSlack) {
        return true;
    }

    if (hit == nullptr) {
        hit = ask();
    }
    if (hit == nullptr) {
        return false;
    }
    const f32 facing = hit->normal.Dot(up);
    const bool apart = hit->depth <= one_way::TOUCHING;
    if (!here.known && !apart) {
        // It was put here. Nothing tells where it came from.
        return below <= KERB || (hit->depth <= KERB && facing >= SAME_FLOOR);
    }
    if (facing <= one_way::FACING) {
        return false;
    }

    // It comes down on the end of the platform: apart one step ago, and moving down onto it, not into its side.
    JPH::Vec3 movement;
    if (apart) {
        const auto world = [&](JPH::Vec3Arg point) {
            return here.platformNow.position + here.platformNow.rotation * point;
        };
        // Jolt sweeps a Continuous body in a straight line, and reports the point where it arrives.
        const bool straight = here.character != nullptr
          || here.actor.GetMotionProperties()->GetMotionQuality() == JPH::EMotionQuality::LinearCast;
        const auto speed = (straight ? velocity : here.actor.GetPointVelocity(world(hit->onActor)))
          - here.platform.GetPointVelocity(world(hit->onPlatform));
        movement = here.platformNow.rotation.Conjugated() * speed * here.dt;
    } else {
        const auto local = here.now.rotation.Conjugated() * (hit->onActor - JPH::Vec3(here.now.position));
        movement = hit->onActor - JPH::Vec3(here.before.position) - here.before.rotation * local;
    }
    const f32 closing = -movement.Dot(hit->normal);
    const f32 corner = one_way::rounded_off(one_way::leaf_of(shape, here.leaf, here.now.rotation), hit->normal);
    if (closing <= CLOSING || hit->depth > closing + corner + mSlack) {
        return false;
    }
    // Down onto the piece itself, or down along the axis, for example on a crest whose far side falls away.
    const auto falls = [&](JPH::Vec3Arg axis) {
        return -movement.Dot(axis) * std::max(0.0f, hit->normal.Dot(axis)) * 3.0f >= closing;
    };
    return (falls(up) || falls(jolt::to_jolt(here.piece.normal)) || on_this_mesh(here)) && !hangs_below(here);
}

/*===========================================================================*/
/*===========================================================================*/
// Bodies

one_way_filter::memory one_way_filter::memory_of(const meeting &here, const contact *hit, bool solid) const {
    memory value = {};
    value.actor = here.actor.GetID();
    value.leaf = here.key;
    value.platform = here.platform.GetID();
    value.part = here.piece.part.to_u64();
    value.kind = here.piece.kind;
    value.solid = solid;
    value.under = hit != nullptr && here.platform.IsDynamic() && hit->normal.Dot(here.face.normal) <= -one_way::FACING;
    value.face = {here.face.normal, here.top};
    // A load can stand on the platform with one part while another hangs past its end. That part does not speak
    // for the body.
    value.silent = !solid && std::any_of(here.memories.begin(), here.memories.end(), [&](const memory &other) {
        return other.platform == value.platform
          && (other.leaf == here.key ? !other.solid && other.silent : other.solid && other.age == 0 && !other.under);
    });
    value.inside = !solid && hit != nullptr && hit->depth > mSlack && !value.silent;
    return value;
}

bool one_way_filter::accepts(
  const JPH::Body &first,
  const JPH::Body &second,
  JPH::RVec3Arg offset,
  const JPH::CollideShapeResult &hit,
  bool record
) {
    if (!mIgnored.empty() && ignored(first, hit.mSubShapeID1, second, hit.mSubShapeID2)) {
        return false;
    }
    if (first.IsSensor() || second.IsSensor() || (!has_faces(first.GetID()) && !has_faces(second.GetID()))) {
        return true;
    }
    bool judged = false;
    bool solid = false;
    bool released = false;
    std::array<std::optional<memory>, 2> met = {};
    const auto judge = [&](const JPH::Body &actor, const JPH::Body &platform, bool platformFirst) {
        const auto shape = platformFirst ? hit.mSubShapeID1 : hit.mSubShapeID2;
        const auto *piece = piece_of(platform.GetID(), shape);
        // A body's own setting must never open the static floor or an ordinary kinematic lift.
        if (piece == nullptr || (!actor.IsDynamic() && !is_character(actor.GetID()))) {
            return;
        }
        judged = true;
        // Jolt measured against the platform where it is now. In the Continuous pass a lift has already moved.
        const auto touch = one_way::contact_of(hit, platformFirst, offset, one_way::at(platform));
        const auto found = one_way::surface_of(*platform.GetShape(), *piece, shape, touch.onPlatform);
        if (found.away) {
            return;
        }
        auto here = meet(actor, platformFirst ? hit.mSubShapeID2 : hit.mSubShapeID1, platform, *piece, found.face);
        here.top = one_way::onto(touch.onPlatform, here.face.normal, here.face.point);
        const bool held = bears(here, [&]() { return &touch; });
        const bool drops = asked(actor.GetID(), platform.GetID(), piece->part.to_u64());
        solid |= held;
        released |= drops;
        if (!record) {
            return;
        }
        const bool open = !held || drops;
        auto value = memory_of(here, &touch, !open);
        // An open memory within the slack would let the body pass for ever. A body that slid down the end is
        // judged anew there, and finds no wall of its own. The underside of a loose platform that is only near
        // has not been passed yet either.
        if (open ? one_way::depth_below(*actor.GetShape(), here.leaf, here.now, here.face) > mSlack
              && (!drops || touch.depth > mSlack) && (!value.under || touch.depth > one_way::TOUCHING)
            : value.under || touch.normal.Dot(here.face.normal) > one_way::FACING
              || one_way::depth_below(*actor.GetShape(), here.leaf, here.before, here.face) <= mSlack) {
            met[platformFirst ? 0 : 1] = value;
        }
        if (held && drops) {
            value.held = true;
            note(value);
        }
    };
    judge(second, first, true);
    judge(first, second, false);
    const bool bearing = !judged || (solid && !released);
    for (const auto &value : met) {
        // Jolt merges the contacts of a level floor into one and reports only that, so note them all here.
        if (value && value->solid == bearing) {
            note(*value);
        }
    }
    return bearing;
}

void one_way_filter::note(const memory &value) {
    const u32 slot = core::jobs::job_system::current_parallel_slot();
    CONJURE_ASSERT(slot < mNotes.size(), "one-way slot {} outside [0, {})", slot, mNotes.size());
    if (slot < mNotes.size()) {
        mNotes[slot].push_back(value);
    }
}

void one_way_filter::note_contact(
  const JPH::Body &actor, JPH::SubShapeID leaf, const JPH::Body &platform, JPH::SubShapeID shape,
  JPH::Vec3Arg normal, JPH::RVec3Arg point, std::vector<memory> &into
) const {
    const auto base = one_way::at(platform);
    const auto toPlatform = base.rotation.Conjugated();
    memory value = {};
    value.actor = actor.GetID();
    value.platform = platform.GetID();
    value.solid = true;
    value.face = {toPlatform * normal, toPlatform * JPH::Vec3(point - base.position)};
    if (const auto *piece = piece_of(value.platform, shape)) {
        const auto bearing = one_way::surface_of(*platform.GetShape(), *piece, shape, value.face.point);
        const f32 facing = value.face.normal.Dot(bearing.face.normal);
        value.under = platform.IsDynamic() && facing <= -one_way::FACING;
        if (facing <= one_way::FACING && !value.under) {
            return;     // A body that slid down the end is judged anew there, and finds no wall of its own.
        }
        value.part = piece->part.to_u64();
        value.kind = piece->kind;
        value.repeated = !is_character(value.actor);
        value.face = {bearing.face.normal, one_way::onto(value.face.point, bearing.face.normal, bearing.face.point)};
    }
    value.leaf = key_of(*mParts, actor, leaf);
    into.push_back(value);
}

void one_way_filter::touched(
  const JPH::Body &first, const JPH::Body &second, const JPH::ContactManifold &manifold
) {
    const u32 slot = core::jobs::job_system::current_parallel_slot();
    if (mFaces.empty() || slot >= mNotes.size() || first.IsSensor() || second.IsSensor()
      || manifold.mRelativeContactPointsOn1.empty()) {
        return;
    }
    const bool ordinary = !has_faces(first.GetID()) && !has_faces(second.GetID());
    const auto matters = [&](const JPH::Body &actor) {
        const auto *row = ordinary ? find(actor.GetID()) : nullptr;
        return actor.IsDynamic() && (row == nullptr || row->near || !row->memories.empty());
    };
    if (matters(first)) {
        note_contact(first, manifold.mSubShapeID1, second, manifold.mSubShapeID2,
          -manifold.mWorldSpaceNormal, manifold.GetWorldSpaceContactPointOn2(0), mNotes[slot]);
    }
    if (matters(second)) {
        note_contact(second, manifold.mSubShapeID2, first, manifold.mSubShapeID1,
          manifold.mWorldSpaceNormal, manifold.GetWorldSpaceContactPointOn1(0), mNotes[slot]);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Characters

const one_way_filter::contact *one_way_filter::probe_contact(
  const JPH::Body &actor, const JPH::Body &platform, JPH::SubShapeID shape, f32 reach
) {
    const auto same = [&](const probe &value) {
        return value.actor == actor.GetID() && value.platform == platform.GetID();
    };
    if (std::none_of(mProbes.begin(), mProbes.end(), same)) {
        mProbes.push_back({actor.GetID(), platform.GetID()});     // no hit of its own, only that it was asked
        const auto keep = [&](const contact &touch, JPH::SubShapeID shapeHit, JPH::SubShapeID) {
            mProbes.push_back({actor.GetID(), platform.GetID(), shapeHit, touch});
        };
        one_way::visit_contacts(platform, actor, reach, keep);
    }
    const contact *deepest = nullptr;
    for (const auto &value : mProbes) {
        if (same(value) && value.shape == shape && value.hit
          && (deepest == nullptr || value.hit->depth > deepest->depth)) {
            deepest = &*value.hit;
        }
    }
    return deepest;
}

// Jolt asks at several test positions of one ExtendedUpdate and passes no geometry. All of them get the answer
// for where the character stood as the step began.
bool one_way_filter::accepts_character(
  const JPH::CharacterVirtual &actor,
  const JPH::Body &platform,
  JPH::SubShapeID shape,
  f32 stairReach,
  f32 stepHeight
) {
    const auto *body = mParts->bodies.TryGetBody(actor.GetInnerBodyID());
    if (body == nullptr || (!mIgnored.empty() && ignored(*body, {}, platform, shape))) {
        return false;
    }
    const auto *piece = piece_of(platform.GetID(), shape);
    if (piece == nullptr || platform.IsSensor()) {
        return true;
    }
    const f32 reach = actor.GetCharacterPadding() + JPH::CharacterVirtualSettings{}.mPredictiveContactDistance
      + stairReach + actor.GetLinearVelocity().Length() * mUpdateTime;
    const auto ask = [&]() { return probe_contact(*body, platform, shape, reach); };

    const auto where = one_way::relative_to(motion_of(*body, true).now, motion_of(platform, true).now);
    const auto axis = jolt::to_jolt(piece->normal);
    const auto center = JPH::Vec3(where.position) + where.rotation * body->GetShape()->GetCenterOfMass();
    auto foot = center + axis * one_way::foot_offset(one_way::leaf_of(*body->GetShape(), {}, where.rotation), axis);
    if (piece->kind == leaf_kind::CONVEX) {
        // The side of a hull that bears depends on where he touches it.
        const auto *hit = ask();
        if (hit == nullptr) {
            return false;
        }
        foot = hit->onPlatform;
    }
    const auto bearing = one_way::surface_of(*platform.GetShape(), *piece, shape, foot);
    if (bearing.away) {
        return false;
    }
    if (bearing.corners) {
        const auto &[a, b, c] = *bearing.corners;
        u32 set = 0;
        foot += JPH::ClosestPoint::GetClosestPointOnTriangle(a - foot, b - foot, c - foot, set);
    }
    auto here = meet(*body, {}, platform, *piece, bearing.face);
    here.top = one_way::onto(foot, here.face.normal, here.face.point);
    here.climb = stepHeight;
    const bool held = bears(here, ask);
    const bool drops = asked(body->GetID(), platform.GetID(), piece->part.to_u64());
    if (held && !drops) {
        return true;
    }
    const auto *hit = platform.IsDynamic() || drops ? ask() : nullptr;
    auto value = memory_of(here, hit, false);
    if (one_way::depth_below(*body->GetShape(), {}, here.now, here.face) > mSlack
      && (!drops || (hit != nullptr && hit->depth > mSlack))
      && (!value.under || (hit != nullptr && hit->depth > one_way::TOUCHING))) {
        mCharacterNotes.push_back(value);
    }
    if (held) {
        value.held = true;
        mCharacterNotes.push_back(value);
    }
    return false;
}

void one_way_filter::touched_character(const JPH::CharacterVirtual &actor) {
    const auto *body = mParts->bodies.TryGetBody(actor.GetInnerBodyID());
    if (body == nullptr || mFaces.empty()) {
        return;
    }
    for (const auto &value : actor.GetActiveContacts()) {
        const auto *platform = mParts->bodies.TryGetBody(value.mBodyB);
        if (platform != nullptr && value.mHadCollision && !value.mWasDiscarded && !value.mIsSensorB) {
            note_contact(*body, {}, *platform, value.mSubShapeIDB, value.mSurfaceNormal, value.mPosition,
              mCharacterNotes);
        }
    }
}

bool one_way_filter::passing_ground(const JPH::CharacterVirtual &actor, bool &released) const {
    released = false;
    const auto id = actor.GetGroundBodyID();
    const auto *body = mParts->bodies.TryGetBody(actor.GetInnerBodyID());
    const auto *ground = mParts->bodies.TryGetBody(id);
    if (body == nullptr || ground == nullptr) {
        return false;
    }
    if (!mIgnored.empty() && ignored(*body, {}, *ground, actor.GetGroundSubShapeID())) {
        released = actor.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        return true;
    }
    const auto *piece = piece_of(id, actor.GetGroundSubShapeID());
    if (piece == nullptr) {
        return false;
    }
    const u64 part = piece->part.to_u64();
    released = asked(body->GetID(), id, part);
    const auto memories = memories_of(body->GetID());
    return released || std::any_of(memories.begin(), memories.end(), [&](const memory &value) {
        return !value.solid && value.platform == id && value.part == part && value.kind == piece->kind;
    });
}

/*===========================================================================*/
/*===========================================================================*/
// DropThrough

bool one_way_filter::granted(JPH::BodyID actor, const JPH::Body &platform, ecs::entity target) const {
    const u64 part = target.to_u64();
    return std::any_of(mRequests.begin(), mRequests.end(), [&](const request &value) {
        return part == platform.GetUserData()
          ? value.actor == actor && value.platform == platform.GetID() : value.covers(actor, platform.GetID(), part);
    });
}

bool one_way_filter::drop(
  const JPH::Body &actor,
  const JPH::Body &platform,
  ecs::entity target,
  const JPH::CharacterVirtual *character,
  const contact_parts &parts
) {
    if (actor.IsSensor() || platform.IsSensor() || actor.GetID() == platform.GetID()
      || !has_faces(platform.GetID()) || (character == nullptr && !actor.IsDynamic())) {
        return false;
    }
    f32 reach = DROP_REACH;
    f32 footprint = 0.0f;
    if (character != nullptr) {
        if (character->GetGroundBodyID() != platform.GetID()
          || character->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround) {
            return false;
        }
        // He floats above the ground by his padding, and a lift that goes down has moved on from under him.
        const f32 travel = -platform.GetPointVelocity(character->GetGroundPosition()).Dot(character->GetGroundNormal());
        reach += character->GetCharacterPadding() + std::max(0.0f, travel) * mUpdateTime;
        // Beside a seam his round foot hangs over the next piece. It counts as under him up to 45 degrees.
        footprint = (JPH::sqrt(2.0f) - 1.0f) * character->GetShape()->GetLocalBounds().GetExtent().GetX();
    }
    const u64 part = target.to_u64() == platform.GetUserData() ? 0 : target.to_u64();
    request wanted{actor.GetID(), platform.GetID(), part};
    const auto where = one_way::relative_to(one_way::at(actor), one_way::at(platform));
    const auto memories = memories_of(actor.GetID());
    std::optional<f32> deepest = std::nullopt;
    const auto consider = [&](const contact &touch, JPH::SubShapeID shape, JPH::SubShapeID leaf) {
        const auto *piece = piece_of(platform.GetID(), shape);
        if (piece == nullptr || (part != 0 && piece->part.to_u64() != part) || (deepest && touch.depth <= *deepest)) {
            return;
        }
        const auto bearing = one_way::surface_of(*platform.GetShape(), *piece, shape, touch.onPlatform);
        if (bearing.away || touch.normal.Dot(bearing.face.normal) <= one_way::FACING) {
            return;
        }
        const plane face{
          bearing.face.normal, one_way::onto(touch.onPlatform, bearing.face.normal, bearing.face.point)
        };
        const auto key = key_of(parts, actor, leaf);
        const bool bore = std::any_of(memories.begin(), memories.end(), [&](const memory &other) {
            return other.leaf == key && other.solid && !other.under && other.platform == platform.GetID()
              && other.part == piece->part.to_u64() && other.kind == piece->kind
              && other.face.normal.Dot(face.normal) >= SAME_FLOOR
              && std::abs(other.face.normal.Dot(face.point - other.face.point)) <= KERB;
        });
        const f32 below = one_way::depth_below(*actor.GetShape(), leaf, where, face);
        if (below >= -reach && (bore || below <= mSlack)) {
            deepest = touch.depth;
            wanted.face = face;
            wanted.stoodOn = piece->part.to_u64();
            wanted.kind = piece->kind;
        }
    };
    one_way::visit_contacts(platform, actor, reach + footprint, consider);
    if (!deepest) {
        return false;
    }
    if (std::none_of(mRequests.begin(), mRequests.end(), [&](const request &value) {
          return value.actor == wanted.actor && value.platform == wanted.platform && value.part == part;
      })) {
        mRequests.push_back(wanted);
        std::erase_if(track_of(actor.GetID()).memories, [&](const memory &value) {
            return value.platform == platform.GetID() && (part == 0 || value.part == part);
        });
    }
    return true;
}

/*===========================================================================*/
/*===========================================================================*/
// Between the steps

one_way_filter::track &one_way_filter::track_of(JPH::BodyID id) {
    const auto index = id.GetIndex();
    if (index >= mTracks.size()) {
        mTracks.resize(static_cast<usize>(index) + 1);
    }
    auto &row = mTracks[index];
    if (row.id != id) {
        row.clear();
        row.id = id;
    }
    return row;
}

void one_way_filter::before_reshape(JPH::BodyID id) {
    // The step after an edit still asks where a joined piece was before it.
    const auto old = mFaces.find(id.GetIndexAndSequenceNumber());
    if (old != mFaces.end()) {
        mPriorFaces.try_emplace(old->first, old->second);
    }
}

void one_way_filter::install(JPH::BodyID id, const std::vector<one_way_surface> &faces) {
    const u32 key = id.GetIndexAndSequenceNumber();
    const auto old = mFaces.find(key);
    if (old == mFaces.end() && faces.empty()) {
        return;
    }
    if (old != mFaces.end()) {
        // How a collider moved, if it is still there. What an actor met of it moves along.
        const auto shift_of = [&](u64 part, leaf_kind kind) -> std::optional<pose> {
            const auto *before = find_collider(old->second, part, kind);
            const auto *after = find_collider(faces, part, kind);
            if (before == nullptr || after == nullptr || before->side != after->side) {
                return std::nullopt;
            }
            return one_way::move_of(*before, *after);
        };
        for (auto &row : mTracks) {
            std::erase_if(row.memories, [&](memory &value) {
                if (value.platform != id || value.part == 0) {
                    return false;
                }
                const auto by = shift_of(value.part, value.kind);
                if (by) {
                    value.face = one_way::moved(value.face, *by);
                }
                return !by;
            });
        }
        std::erase_if(mRequests, [&](request &value) {
            if (value.platform != id) {
                return false;
            }
            if (const auto by = shift_of(value.stoodOn, value.kind)) {
                value.face = one_way::moved(value.face, *by);
            }
            return std::none_of(faces.begin(), faces.end(), [&](const one_way_surface &face) {
                const u64 part = face.part.to_u64();
                return (value.part == 0 || value.part == part) && shift_of(part, face.kind);
            });
        });
    }
    if (!faces.empty()) {
        mFaces.insert_or_assign(key, faces);
        return;
    }
    mFaces.erase(key);
    mPriorFaces.erase(key);
    if (mFaces.empty()) {
        clear_tracks();
    }
}

void one_way_filter::forget(JPH::BodyID id) {
    hierarchy_changed();
    const u32 key = id.GetIndexAndSequenceNumber();
    mFaces.erase(key);
    mPriorFaces.erase(key);
    mTeleports.erase(key);
    if (mFaces.empty()) {
        clear_tracks();
        return;
    }
    if (find(id) != nullptr) {
        mTracks[id.GetIndex()].clear();
    }
    std::erase_if(mRequests, [&](const request &value) { return value.actor == id || value.platform == id; });
}

void one_way_filter::clear_tracks() {
    mTracks.clear();
    mMoving.clear();
    mRenewed.clear();
    mRequests.clear();
    mTeleports.clear();
    mPriorFaces.clear();
}

void one_way_filter::teleported(JPH::BodyID id, const JPH::BodyInterface &bodies) {
    if (!mFaces.empty()) {
        pose from = {};
        bodies.GetPositionAndRotation(id, from.position, from.rotation);
        mTeleports.try_emplace(id.GetIndexAndSequenceNumber(), from);
    }
}

// A teleport ends what the filter knows about an actor. Moving a platform changes nothing about its passages.
void one_way_filter::settle_teleports(JPH::PhysicsSystem &system) {
    std::erase_if(mTeleports, [&](const auto &entry) {
        const JPH::BodyID id(entry.first);
        const auto *body = mParts->bodies.TryGetBody(id);
        if (body == nullptr || (!body->IsDynamic() && !is_character(id))) {
            return true;
        }
        // Parent composition moves a passenger along with a lift that moves with its transform. MoveKinematic
        // brings the lift itself there only at the end of the step.
        const auto carries = [&](JPH::BodyID platform) {
            const auto *base = mParts->bodies.TryGetBody(platform);
            const auto &support = mParts->records[platform.GetIndex()];
            if (base == nullptr || !support.movesWithTransform) {
                return false;
            }
            const auto before = one_way::relative_to(entry.second, one_way::at(*base));
            const auto after = one_way::relative_to(one_way::at(*body),
              {jolt::to_jolt(support.lastPulled.position), jolt::to_jolt(support.lastPulled.rotation)});
            return after.position.IsClose(before.position, 1.0e-8f) && after.rotation.IsClose(before.rotation, 1.0e-8f);
        };
        auto &row = track_of(id);
        if (std::any_of(row.memories.begin(), row.memories.end(), [&](const memory &value) {
              return carries(value.platform);
            }) || std::any_of(mRequests.begin(), mRequests.end(), [&](const request &value) {
              return value.actor == id && carries(value.platform);
            })) {
            return false;
        }
        row.clear();
        row.id = id;
        std::erase_if(mRequests, [&](const request &value) { return value.actor == id; });
        system.GetBodyInterfaceNoLock().InvalidateContactCache(id);
        return true;
    });
}

// Where a body has to be to matter to a platform in this step or the next. None when there are too many to ask.
void one_way_filter::find_reaches() {
    mReaches.clear();
    if (mFaces.size() > FEW_PLATFORMS) {
        return;
    }
    for (const auto &row : mFaces) {
        const auto *body = mParts->bodies.TryGetBody(JPH::BodyID(row.first));
        if (body != nullptr) {
            auto bounds = body->GetWorldSpaceBounds();
            bounds.ExpandBy(JPH::Vec3::sReplicate(REACH + 2.0f * mStepTime * body->GetLinearVelocity().Length()));
            mReaches.push_back(bounds);
        }
    }
}

// 'update' marks the first collision step of an Update. A character moves only once per Update, so the later
// steps leave his row alone.
void one_way_filter::roll_poses(JPH::PhysicsSystem &system, bool update) {
    const auto list = [&](JPH::BodyID id) {
        auto &row = track_of(id);
        if (!row.listed) {
            row.listed = true;
            mMoving.push_back(id.GetIndex());
        }
    };
    const auto *active = system.GetActiveBodiesUnsafe(JPH::EBodyType::RigidBody);
    const u32 count = system.GetNumActiveBodies(JPH::EBodyType::RigidBody);
    for (u32 i = 0; i < count; ++i) {
        list(active[i]);
    }
    if (update) {
        for (const auto &row : mFaces) {
            list(JPH::BodyID(row.first));       // a static platform can be moved without ever being active
        }
    }
    find_reaches();
    std::erase_if(mMoving, [&](u32 index) {
        auto &row = mTracks[index];
        const auto *body = mParts->bodies.TryGetBody(row.id);
        if (body == nullptr) {
            row.listed = false;
            return true;
        }
        row.awake = body->IsActive();
        row.near = mReaches.empty() || !row.awake;
        if (!row.near) {
            auto bounds = body->GetWorldSpaceBounds();
            bounds.ExpandBy(JPH::Vec3::sReplicate(2.0f * mStepTime * body->GetLinearVelocity().Length()));
            row.near = std::any_of(mReaches.begin(), mReaches.end(),
              [&](const JPH::AABox &reach) { return reach.Overlaps(bounds); });
        }
        if (!update && is_character(row.id)) {
            return false;
        }
        auto now = one_way::at(*body);
        if (update) {
            const auto carried = mTeleports.find(row.id.GetIndexAndSequenceNumber());
            if (carried != mTeleports.end()) {
                now = carried->second;
            }
            row.update.push(now);
        }
        row.step.push(now);
        // Once a body has come to rest, its last two poses are the same and nothing more has to be saved.
        const auto still = [](const motion &value) {
            return value.known() && value.before.position == value.now.position
              && value.before.rotation == value.now.rotation;
        };
        row.listed = row.awake || !still(row.step) || !still(row.update);
        return !row.listed;
    });
    if (update) {
        mTeleports.clear();
    }
}

void one_way_filter::roll_requests(bool update) {
    std::erase_if(mRequests, [&](request &value) {
        const bool character = is_character(value.actor);
        if (!update && character) {
            return false;
        }
        const auto *actor = mParts->bodies.TryGetBody(value.actor);
        const auto *platform = mParts->bodies.TryGetBody(value.platform);
        if (actor == nullptr || platform == nullptr) {
            return true;
        }
        if (!value.begun) {
            value.begun = true;
            return false;
        }
        const f32 dt = character ? mUpdateTime : mStepTime;
        value.age += dt;
        value.heldFor += value.held ? dt : 0.0f;
        // Through means that the whole body was below in both poses. A fast lift can be above it in only one.
        const auto load = motion_of(*actor, character);
        const auto base = motion_of(*platform, character);
        const auto &shape = *actor->GetShape();
        const std::array places{
          one_way::relative_to(load.before, base.before), one_way::relative_to(load.now, base.now)
        };
        bool below = !value.held;
        one_way::visit_leaves(shape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::AABox::sBiggest(),
          [&](const JPH::TransformedShape &leaf) {
              below = below && std::all_of(places.begin(), places.end(), [&](const pose &where) {
                  return one_way::depth_below(shape, leaf.mSubShapeIDCreator.GetID(), where, value.face) > mSlack;
              });
          });
        value.held = false;
        return below || value.heldFor >= DROP_HELD_SECONDS - ROUNDING || value.age >= DROP_LIMIT_SECONDS - ROUNDING;
    });
}

void one_way_filter::take(const memory &value) {
    if (value.held) {
        for (auto &wanted : mRequests) {
            wanted.held |= wanted.covers(value.actor, value.platform, value.part);
        }
        return;
    }
    auto &row = track_of(value.actor);
    if (!row.near && value.part == 0) {
        // Far from every platform, a floor only ends what this part still remembers of one.
        std::erase_if(row.memories, [&](const memory &old) { return old.leaf == value.leaf && old.age != 0; });
        return;
    }
    if (!row.renewed) {
        row.renewed = true;
        mRenewed.push_back(value.actor.GetIndex());
        for (auto &old : row.memories) {
            ++old.age;
        }
    }
    row.memories.push_back(value);
}

// Jolt repeats its answers for a pair that hardly moves, without asking. It then names one piece for all level
// ones under a body, so what the body met there in the step before still holds.
void one_way_filter::keep_repeated(std::vector<memory> &memories) {
    const auto met_now = [&](JPH::BodyID platform, bool repeated) {
        return std::any_of(memories.begin(), memories.end(), [&](const memory &other) {
            return other.platform == platform && other.part != 0 && other.age == 0 && other.repeated == repeated;
        });
    };
    for (auto &value : memories) {
        if (value.part == 0 || !value.solid || !met_now(value.platform, true)) {
            continue;
        }
        const bool judged = met_now(value.platform, false);
        if (value.repeated && value.age == 0 && judged) {
            value.solid = false;        // The answer itself is there as well, and names every piece.
            value.age = 1;
        } else if (value.age == 1 && !judged) {
            value.age = 0;
            value.repeated = true;
        }
    }
}

// What a part met in the last step replaces what it met before. Without anything new it keeps only where it
// stood, and in a sleeping body it keeps everything.
void one_way_filter::roll_memories(bool update) {
    for (auto &slot : mNotes) {
        for (const auto &value : slot) {
            take(value);
        }
        slot.clear();
    }
    if (update) {
        for (const auto &value : mCharacterNotes) {
            take(value);
        }
        mCharacterNotes.clear();
    }
    for (const u32 index : mMoving) {
        auto &row = mTracks[index];
        if (row.awake && !row.renewed && (update || !is_character(row.id))) {
            std::erase_if(row.memories, [](memory &value) {
                ++value.age;
                return !value.solid || value.under;
            });
        }
    }
    for (const u32 index : mRenewed) {
        auto &row = mTracks[index];
        row.renewed = false;
        // Many triangles of a flat grid make one surface. Sorted, so that the order of the jobs cannot show.
        const auto what = [](const memory &value) {
            return std::tuple(value.leaf, value.age, value.platform.GetIndexAndSequenceNumber(), value.part,
              value.kind, value.solid, value.under, value.inside, value.silent);
        };
        const auto rank = [&](const memory &value) {
            const auto &[normal, point] = value.face;
            return std::tuple_cat(what(value), std::tuple(normal.GetX(), normal.GetY(), normal.GetZ(),
              point.GetX(), point.GetY(), point.GetZ()));
        };
        auto &memories = row.memories;
        keep_repeated(memories);
        std::sort(memories.begin(), memories.end(),
          [&](const memory &a, const memory &b) { return rank(a) < rank(b); });
        usize kept = 0;
        for (const auto &value : memories) {
            const std::span<const memory> before(memories.data(), kept);
            const bool replaced = !before.empty() && before.back().leaf == value.leaf && before.back().age == 0;
            if (value.age != 0 && (replaced || !value.solid || value.under)) {
                continue;
            }
            if (std::none_of(before.begin(), before.end(), [&](const memory &other) {
                  return what(other) == what(value) && other.face.normal.Dot(value.face.normal) >= 0.9999f
                    && std::abs(other.face.normal.Dot(value.face.point - other.face.point)) <= one_way::TOUCHING;
                })) {
                memories[kept++] = value;
            }
        }
        memories.resize(kept);
    }
    mRenewed.clear();
}

// Jolt repeats its last answer while a pair hardly moves. What passes has to be judged again in every step.
void one_way_filter::refresh_contacts(JPH::PhysicsSystem &system) const {
    auto &bodies = system.GetBodyInterfaceNoLock();
    for (const u32 index : mMoving) {
        const auto &row = mTracks[index];
        if (row.awake && std::any_of(row.memories.begin(), row.memories.end(),
              [](const memory &value) { return !value.solid; })) {
            bodies.InvalidateContactCache(row.id);
        }
    }
    for (const auto &value : mRequests) {
        bodies.InvalidateContactCache(value.actor);
    }
}

void one_way_filter::begin_step(
  JPH::PhysicsSystem &system, const contact_parts &parts, f32 dt, u32 collisionSteps, u32 slotCount
) {
    mParts = &parts;
    if (mFaces.empty()) {
        return;
    }
    mUpdateTime = dt;
    mStepTime = dt / static_cast<f32>(collisionSteps);
    mSlack = system.GetPhysicsSettings().mPenetrationSlop + one_way::SLACK;
    if (mNotes.size() < slotCount) {
        mNotes.resize(slotCount);
    }
    settle_teleports(system);
    roll_poses(system, true);
    roll_requests(true);
    refresh_contacts(system);
    // Without an active body Jolt leaves its Update at once, but not while a listener waits.
    if (collisionSteps > 1 && system.GetNumActiveBodies(JPH::EBodyType::RigidBody) != 0) {
        system.AddStepListener(this);
        mListening = true;
    }
}

void one_way_filter::OnStep(const JPH::PhysicsStepListenerContext &context) {
    if (context.mIsFirstStep) {
        return;     // begin_step has done it, before the characters moved
    }
    mPriorFaces.clear();
    roll_memories(false);
    roll_poses(*context.mPhysicsSystem, false);
    roll_requests(false);
    refresh_contacts(*context.mPhysicsSystem);
}

void one_way_filter::end_step(JPH::PhysicsSystem &system) {
    if (mListening) {
        system.RemoveStepListener(this);
        mListening = false;
    }
    if (!mFaces.empty()) {
        roll_memories(true);
    }
    mPriorFaces.clear();
    mProbes.clear();
    mParts = nullptr;
}

/*===========================================================================*/
/*===========================================================================*/
// Ignored pairs

bool one_way_filter::set_ignored(u64 a, u64 b, bool ignore) {
    const std::pair<u64, u64> key = std::minmax(a, b);
    const bool changed = ignore ? mIgnored.insert(key).second : mIgnored.erase(key) != 0;
    if (changed) {
        mChangedPairs.insert(key);
        mPathsDirty = true;
    }
    return changed;
}

void one_way_filter::check_parents(ecs::world &world, ecs::component_id parent, u64 since) {
    if (mIgnored.empty() || mPathsDirty) {
        return;
    }
    ecs::query_desc desc = {};
    desc.with.set(parent);
    desc.changed.set(parent);
    desc.sinceVersion = since;
    if (!mParentChanges) {
        mParentChanges.emplace(world, desc);
    } else {
        mParentChanges->reset(desc);
    }
    mParentChanges->for_each_chunk([this](ecs::chunk_view &) {
        mPathsDirty = true;
    });
}

void one_way_filter::purge_ignored(
  const ecs::world *world, JPH::PhysicsSystem *system, const contact_parts *parts
) {
    if (world == nullptr) {
        mIgnored.clear();
        mIgnoredRoots.clear();
        mAncestors.clear();
        mChangedPairs.clear();
        mParentChanges.reset();
        mPathsDirty = false;
        return;
    }
    if (!mPathsDirty || parts == nullptr) {
        return;
    }
    mPathsDirty = false;
    const auto expired = [&](const auto &key) {
        return !world->is_alive(ecs::entity::from_u64(key.first))
          || !world->is_alive(ecs::entity::from_u64(key.second));
    };
    // Destruction removes the old contact itself. Expiring its rule must not wake the other tree.
    std::erase_if(mIgnored, expired);
    std::set<u64> changed = {};
    for (const auto &key : mChangedPairs) {
        if (!expired(key)) {
            changed.insert(key.first);
            changed.insert(key.second);
        }
    }
    mChangedPairs.clear();

    // A raw ECS world can have parent links without the scene's derived children lists.
    std::set<u64> previousRoots = {};
    previousRoots.swap(mIgnoredRoots);
    for (const auto &[left, right] : mIgnored) {
        mIgnoredRoots.insert(left);
        mIgnoredRoots.insert(right);
    }
    std::map<u64, std::vector<u64>> next = {};
    std::multimap<u64, JPH::BodyID> members = {};
    std::multimap<u64, JPH::BodyID> moved = {};
    const auto collect = [&](ecs::entity child, JPH::BodyID body) {
        const u64 id = child.to_u64();
        const auto member = [&](u64 root) {
            if (system != nullptr && (mIgnoredRoots.contains(root) || changed.contains(root))) {
                members.emplace(root, body);
            }
        };
        member(id);
        std::vector<u64> path = {};
        auto current = child;
        for (u32 depth = 0; depth < 64 && world->is_alive(current); ++depth) {
            const auto *parent = world->get<scene::parent>(current);
            if (parent == nullptr || parent->value.is_null()) {
                break;
            }
            current = parent->value;
            member(current.to_u64());
            if (mIgnoredRoots.contains(current.to_u64())) {
                path.push_back(current.to_u64());
            }
        }
        std::sort(path.begin(), path.end());
        if (system != nullptr) {
            const auto prior = mAncestors.find(id);
            const std::vector<u64> empty = {};
            const auto &before = prior == mAncestors.end() ? empty : prior->second;
            if (before != path) {
                std::vector<u64> difference = {};
                std::set_symmetric_difference(path.begin(), path.end(), before.begin(), before.end(),
                  std::back_inserter(difference));
                for (const u64 root : difference) {
                    if (mIgnoredRoots.contains(root) && previousRoots.contains(root)) {
                        moved.emplace(root, body);
                    }
                }
            }
        }
        if (!path.empty()) {
            next.insert_or_assign(id, std::move(path));
        }
    };
    for (const auto &row : parts->records) {
        if (row.is_free()) {
            continue;
        }
        collect(row.entity, row.bodyId);
        const auto group = parts->compounds.find(row.entity.to_u64());
        if (group != parts->compounds.end()) {
            for (const u64 child : group->second.children) {
                collect(ecs::entity::from_u64(child), row.bodyId);
            }
        }
    }
    mAncestors.swap(next);
    if (system == nullptr) {
        return;
    }

    const auto refresh = [&](JPH::BodyID body) {
        const auto *object = parts->bodies.TryGetBody(body);
        if (object != nullptr) {
            system->GetBodyInterface().InvalidateContactCache(body);
            if (object->IsDynamic()) {
                system->GetBodyInterface().ActivateBody(body);
            }
        }
    };
    for (const auto &[root, body] : members) {
        if (changed.contains(root)) {
            refresh(body);
        }
    }
    if (moved.empty()) {
        return;
    }
    // A static support can gain or lose an ignored ancestor without moving in space. Use the
    // same reach as wake_resting_bodies, confined to the opposite side of this rule.
    const auto &settings = system->GetPhysicsSettings();
    const auto reach = JPH::Vec3::sReplicate(settings.mSpeculativeContactDistance + settings.mPenetrationSlop);
    const auto wake_touching = [&](u64 root, u64 other) {
        const auto [first, last] = moved.equal_range(root);
        for (auto it = first; it != last; ++it) {
            const auto *body = parts->bodies.TryGetBody(it->second);
            if (body == nullptr) {
                continue;
            }
            auto bounds = body->GetWorldSpaceBounds();
            bounds.ExpandBy(reach);
            const auto [begin, end] = members.equal_range(other);
            for (auto partner = begin; partner != end; ++partner) {
                const auto *target = parts->bodies.TryGetBody(partner->second);
                if (target != nullptr && bounds.Overlaps(target->GetWorldSpaceBounds())) {
                    refresh(it->second);
                    refresh(partner->second);
                }
            }
        }
    };
    for (const auto &[left, right] : mIgnored) {
        wake_touching(left, right);
        wake_touching(right, left);
    }
}

bool one_way_filter::ignored(
  const JPH::Body &a,
  JPH::SubShapeID shapeA,
  const JPH::Body &b,
  JPH::SubShapeID shapeB
) const {
    // Joined solids report the owner and a leaf. An attached sensor has its own body reporting the child.
    const auto handles = [this](const JPH::Body &body, JPH::SubShapeID shape) -> std::pair<u64, u64> {
        const u64 id = body.GetUserData();
        if (body.IsSensor()) {
            const auto child = mParts->children.find(id);
            if (child != mParts->children.end() && child->second.sensorId == body.GetID()) {
                return {child->second.plan.owner.to_u64(), id};
            }
            return {id, id};
        }
        return {id, part_of(mParts->compounds, body, shape).entity.to_u64()};
    };
    const auto [first, partA] = handles(a, shapeA);
    const auto [second, partB] = handles(b, shapeB);
    const auto blocked = [this](u64 x, u64 y) {
        const auto left = mAncestors.find(x);
        const auto right = mAncestors.find(y);
        const auto against = [&](u64 aId) {
            return mIgnored.contains(std::minmax(aId, y)) || (right != mAncestors.end()
              && std::any_of(right->second.begin(), right->second.end(), [&](u64 bId) {
                  return mIgnored.contains(std::minmax(aId, bId));
              }));
        };
        return against(x) || (left != mAncestors.end()
          && std::any_of(left->second.begin(), left->second.end(), against));
    };
    return blocked(first, second) || (first != partA && blocked(partA, second))
      || (second != partB && blocked(first, partB))
      || (first != partA && second != partB && blocked(partA, partB));
}

/*===========================================================================*/
/*===========================================================================*/
// The public calls

bool physics_world::ignore_collision(ecs::entity a, ecs::entity b, bool ignore) {
    state &s = *mState;
    if (!s.is_owner_thread() || s.busy.load(std::memory_order_acquire) || s.world == nullptr || a == b
      || !s.world->is_alive(a) || !s.world->is_alive(b)) {
        return false;
    }
    if (!s.oneWay.set_ignored(a.to_u64(), b.to_u64(), ignore)) {
        return true;
    }
    // Revalidate both cached contacts and cached rejections. A sleeping body must notice lost support.
    auto &bodies = s.physicsSystem->GetBodyInterface();
    const auto &locks = s.physicsSystem->GetBodyLockInterfaceNoLock();
    const auto refresh = [&](ecs::entity entity) {
        const auto *row = s.find_row(entity);
        if (row == nullptr) {
            return;
        }
        bodies.InvalidateContactCache(row->bodyId);
        const auto *body = locks.TryGetBody(row->bodyId);
        if (body != nullptr && body->IsDynamic()) {
            bodies.ActivateBody(row->bodyId);
        }
    };
    const auto &world = *s.world;
    const auto refreshTree = [&](const auto &self, ecs::entity entity, u32 depth) -> void {
        refresh(entity);
        const auto part = s.childColliders.find(entity.to_u64());
        if (part != s.childColliders.end() && part->second.plan.joined) {
            refresh(part->second.plan.owner);
        }
        if (const auto *row = s.find_row(entity)) {
            const u32 id = row->bodyId.GetIndexAndSequenceNumber();
            for (auto it = s.sensorsByOwner.lower_bound({id, 0});
                 it != s.sensorsByOwner.end() && it->first == id; ++it) {
                refresh(ecs::entity::from_u64(it->second));
            }
        }
        const auto *children = world.get<scene::children>(entity);
        if (children != nullptr && depth < 64) {
            for (const auto child : children->entities) {
                const auto *parent = world.get<scene::parent>(child);
                if (parent != nullptr && parent->value == entity) {
                    self(self, child, depth + 1);
                }
            }
        }
    };
    refreshTree(refreshTree, a, 0);
    refreshTree(refreshTree, b, 0);
    return true;
}

bool physics_world::drop_through(ecs::entity actor, ecs::entity platform) {
    state &s = *mState;
    if (!s.is_owner_thread() || s.busy.load(std::memory_order_acquire) || s.oneWay.empty()) {
        return false;
    }
    const auto *load = s.find_row(actor);
    const auto child = s.childColliders.find(platform.to_u64());
    const auto *base = s.find_row(child != s.childColliders.end() && child->second.plan.joined
      ? child->second.plan.owner : platform);
    if (load == nullptr || base == nullptr || load == base) {
        return false;
    }
    const auto &locks = s.physicsSystem->GetBodyLockInterfaceNoLock();
    const auto *body = locks.TryGetBody(load->bodyId);
    const auto *support = locks.TryGetBody(base->bodyId);
    if (body == nullptr || support == nullptr) {
        return false;
    }
    // An earlier request may have named just one child. A second request naming the owner
    // can still open the other supporting pieces.
    const bool granted = s.oneWay.granted(load->bodyId, *support, platform);
    const contact_parts parts{s.compounds, s.childColliders, locks, s.records};
    if (!s.oneWay.drop(*body, *support, platform, load->character.GetPtr(), parts)) {
        return granted;
    }
    auto &bodies = s.physicsSystem->GetBodyInterface();
    bodies.InvalidateContactCache(load->bodyId);
    if (body->IsDynamic()) {
        bodies.ActivateBody(load->bodyId);
    }
    return true;
}
}
