#include "physics/one_way_filter.h"

#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/scene/components.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/Shape/ConvexShape.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>

namespace conjure::physics {

namespace {
    template <class Visit>
    class pair_hits final : public JPH::CollideShapeCollector {
        private:
            const Visit &mVisit;

        public:
            explicit pair_hits(const Visit &visit) : mVisit(visit) {}

            void AddHit(const JPH::CollideShapeResult &hit) override {
                mVisit(hit);
            }
    };

    template <class Actor, class Visit>
    void visit_contacts(
      const JPH::Shape &platform, const Actor &actor, f32 distance, const Visit &visit,
      JPH::QuatArg baseRotation, JPH::QuatArg rotation, JPH::Vec3Arg relative
    ) {
        pair_hits hits(visit);
        JPH::CollideShapeSettings settings = {};
        settings.mMaxSeparationDistance = distance;
        settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::CollisionDispatch::sCollideShapeVsShape(
          &platform, actor.GetShape(), JPH::Vec3::sOne(), JPH::Vec3::sOne(),
          JPH::Mat44::sRotation(baseRotation),
          JPH::Mat44::sRotationTranslation(rotation, relative),
          {}, {}, settings, hits
        );
    }

    [[nodiscard]] JPH::Vec3 outward(const JPH::Body &body, const one_way_surface &face) {
        return body.GetRotation() * jolt::to_jolt(face.normal);
    }

    // Project just the contacting leaf. Another leg of an L-shaped actor can be below this deck.
    f32 foot_offset(const JPH::Body &actor, JPH::SubShapeID id, JPH::QuatArg rotation, JPH::Vec3Arg up) {
        JPH::TransformedShape leaf(JPH::RVec3::sZero(), rotation, actor.GetShape(), actor.GetID());
        while (leaf.mShape->GetType() == JPH::EShapeType::Compound
          || leaf.mShape->GetType() == JPH::EShapeType::Decorated) {
            JPH::SubShapeID next;
            leaf = leaf.GetSubShapeTransformedShape(id, next);
            id = next;
        }
        if (leaf.mShape->GetType() != JPH::EShapeType::Convex) {
            return 0.0f;    // Only dynamic bodies and character capsules can approach the one-way side.
        }
        const auto direction = leaf.mShapeRotation.Conjugated() * -up;
        const auto &convex = static_cast<const JPH::ConvexShape &>(*leaf.mShape);
        JPH::ConvexShape::SupportBuffer buffer;
        const auto *support = convex.GetSupportFunction(
          JPH::ConvexShape::ESupportMode::IncludeConvexRadius, buffer, leaf.GetShapeScale()
        );
        return up.Dot(JPH::Vec3(leaf.mShapePositionCOM)) - direction.Dot(support->GetSupport(direction));
    }

    constexpr f32 FRONT = 0.3f;
    constexpr f32 LIP = 0.05f;

    const one_way_surface *find_face(const std::vector<one_way_surface> &faces, JPH::SubShapeID shape) {
        for (const auto &face : faces) {
            if ((shape.GetValue() & face.mask) == face.prefix) {
                return &face;
            }
        }
        return nullptr;
    }
    constexpr f32 DEPTH_EPSILON = 1.0e-4f;

    template <class Actor, class Visit>
    void visit_contacts(const JPH::Body &platform, const Actor &actor, f32 distance, const Visit &visit) {
        visit_contacts(*platform.GetShape(), actor, distance, visit, platform.GetRotation(), actor.GetRotation(),
          JPH::Vec3(actor.GetCenterOfMassPosition() - platform.GetCenterOfMassPosition()));
    }
}

const one_way_filter::pose *one_way_filter::saved(const poses &table, JPH::BodyID id) {
    const auto index = id.GetIndex();
    return index < table.size() && table[index].id == id ? &table[index].value : nullptr;
}

one_way_filter::pose one_way_filter::at(const JPH::Body &body) {
    return {body.GetCenterOfMassPosition(), body.GetRotation()};
}

one_way_filter::pose one_way_filter::relative_to(const JPH::Body &actor, const JPH::Body &base) {
    const auto inverse = base.GetRotation().Conjugated();
    const auto delta = JPH::Vec3(actor.GetCenterOfMassPosition() - base.GetCenterOfMassPosition());
    return {JPH::RVec3(inverse * delta), inverse * actor.GetRotation()};
}

one_way_filter::piece one_way_filter::identify(
  const contact_parts &parts, const JPH::Body &actor, JPH::SubShapeID leaf,
  const one_way_surface &face, JPH::SubShapeID shape
) {
    piece key = {};
    key.actorPart = part_of(parts.compounds, actor, leaf).entity.to_u64();
    JPH::SubShapeID remainder;
    const auto *shapePart = actor.GetShape()->GetLeafShape(leaf, remainder);
    if (shapePart != nullptr) {
        key.actorKind = shapePart->GetSubType();
    }
    key.platformPart = face.part.to_u64();
    key.kind = face.kind;
    key.side = face.side;
    // Remove the compound prefix. Its width can change when a sibling retires.
    if (face.kind == leaf_kind::MESH) {
        key.triangle = ~shape.GetValue() >> std::countr_one(face.mask);
    }
    return key;
}

one_way_filter::sample one_way_filter::measure(
  const JPH::Shape &platform, const pose &deck, const pose &load, const one_way_surface &face,
  JPH::SubShapeID shape, JPH::RVec3Arg point, JPH::Vec3Arg normal, f32 depth
) {
    const auto axis = deck.rotation * jolt::to_jolt(face.normal);
    // Continue the actual plane, including ramps baked into mesh vertices. The penetration
    // direction can point along an internal triangle edge or flip during a crossing.
    const auto local = deck.rotation.Conjugated() * JPH::Vec3(point - deck.position);
    auto planeNormal = face.kind == leaf_kind::BOX
      ? axis : deck.rotation * platform.GetSurfaceNormal(shape, local);
    if (planeNormal.Dot(axis) < 0.0f) {
        planeNormal = -planeNormal;
    }
    // A rounded box edge or an end contact still belongs to the authored face plane.
    const auto plane = face.kind == leaf_kind::BOX
      ? deck.position + deck.rotation * (jolt::to_jolt(face.point) - platform.GetCenterOfMass()) : point;
    return {point, planeNormal, axis.Dot(normal), depth, axis.Dot(JPH::Vec3(load.position - point)) >= 0.0f, plane};
}

void one_way_filter::sample_pair(
  const JPH::Body &actor, const JPH::Body &base, const pose &load, const pose &deck, f32 distance,
  std::map<piece, sample> &result, bool previous
) const {
    const auto old = previous ? mPriorDecks.find(base.GetID().GetIndexAndSequenceNumber()) : mPriorDecks.end();
    const auto *platform = old == mPriorDecks.end() ? base.GetShape() : old->second.shape.GetPtr();
    visit_contacts(*platform, actor, distance, [&](const JPH::CollideShapeResult &hit) {
        const auto *face = old == mPriorDecks.end() ? surface(base.GetID(), hit.mSubShapeID1)
          : find_face(old->second.faces, hit.mSubShapeID1);
        if (face == nullptr) {
            return;
        }
        const auto key = identify(*mParts, actor, hit.mSubShapeID2, *face, hit.mSubShapeID1);
        const auto axis = hit.mPenetrationDepth < 0.0f
          ? hit.mContactPointOn2 - hit.mContactPointOn1 : hit.mPenetrationAxis;
        auto value = measure(*platform, deck, load, *face, hit.mSubShapeID1,
          deck.position + hit.mContactPointOn1, axis.NormalizedOr(JPH::Vec3::sZero()), hit.mPenetrationDepth);
        if (face->kind == leaf_kind::BOX || actor.IsKinematic()) {
            value.bottom = value.normal.Dot(JPH::Vec3(load.position - value.plane))
              + foot_offset(actor, hit.mSubShapeID2, load.rotation, value.normal);
        }
        result.insert_or_assign(key, value);
    }, deck.rotation, load.rotation, JPH::Vec3(load.position - deck.position));
}

void one_way_filter::before_reshape(JPH::BodyID id, const JPH::Shape *shape) {
    // Preserve the compound's earlier offsets and subshape prefixes through the next Update.
    const u32 key = id.GetIndexAndSequenceNumber();
    const auto old = mFaces.find(key);
    if (old != mFaces.end() && shape != nullptr && !mPriorDecks.contains(key)) {
        mPriorDecks.emplace(key, prior_deck{shape, old->second});
    }
}

void one_way_filter::install(JPH::BodyID id, const std::vector<one_way_surface> &faces) {
    const u32 index = id.GetIndexAndSequenceNumber();
    if (has_faces(id)) {
        for (auto &[ids, pair] : mPairs) {
            if (ids.second == index) {
                std::erase_if(pair.entries, [&](const auto &row) {
                    const auto &key = row.first;
                    return std::none_of(faces.begin(), faces.end(), [&](const one_way_surface &face) {
                        return key.platformPart == face.part.to_u64() && key.kind == face.kind && key.side == face.side;
                    });
                });
            }
        }
    }
    if (faces.empty()) {
        mFaces.erase(index);
        mPriorDecks.erase(index);
        if (mFaces.empty()) {
            mPairs.clear();
            mPrevious.clear();
            mTeleports.clear();
        }
    } else {
        mFaces.insert_or_assign(index, faces);
    }
}

void one_way_filter::forget(JPH::BodyID id) {
    hierarchy_changed();
    const u32 index = id.GetIndexAndSequenceNumber();
    mFaces.erase(index);
    if (mFaces.empty()) {
        mPrevious.clear();
        mTeleports.clear();
    }
    if (id.GetIndex() < mPrevious.size()) {
        mPrevious[id.GetIndex()].id = {};
    }
    mPriorDecks.erase(index);
    mTeleports.erase(index);
    std::erase_if(mPairs, [index](const auto &row) {
        return row.first.first == index || row.first.second == index;
    });
}

void one_way_filter::teleported(JPH::BodyID actor) {
    if (!mFaces.empty()) {
        mTeleports.insert(actor.GetIndexAndSequenceNumber());
    }
}

const one_way_surface *one_way_filter::surface(JPH::BodyID platform, JPH::SubShapeID shape) const {
    const auto at = mFaces.find(platform.GetIndexAndSequenceNumber());
    return at == mFaces.end() ? nullptr : find_face(at->second, shape);
}

void one_way_filter::remember(pair_key ids, const piece &key, const entry &value) {
    // One flat grid contributes one plane, however many triangles touch the same crate.
    auto &planes = mPlanes[ids.first];
    for (const auto &other : planes) {
        const auto &a = other.value;
        const auto &b = value.contact;
        if (other.platform == ids.second && other.key.actorPart == key.actorPart
          && other.key.actorKind == key.actorKind && other.key.platformPart == key.platformPart
          && a.state == value.state && a.drop == value.drop && a.owner == value.owner
          && a.contact.normal.Dot(b.normal) > 0.99999f
          && std::abs(a.contact.normal.Dot(JPH::Vec3(b.plane - a.contact.plane))) <= DEPTH_EPSILON) {
            return;
        }
    }
    planes.push_back({key, ids.second, value});
}

one_way_filter::entry one_way_filter::decide(
  pair_key ids, const piece &key, const sample &hit, const sample *before, bool rising, bool under,
  bool stair
) const {
    entry result{hit, answer::PASSING, true};
    const auto found = mPlanes.find(ids.first);
    bool continues = false;
    if (found != mPlanes.end()) {
        for (const auto &other : found->second) {
            const auto &value = other.value;
            const auto &planeHit = value.contact;
            if (other.key.actorPart != key.actorPart || other.key.actorKind != key.actorKind
              || (value.drop && (other.platform != ids.second
                || (!value.owner && other.key.platformPart != key.platformPart)))
              || planeHit.normal.Dot(hit.normal) < 0.5f
              || std::abs(planeHit.normal.Dot(JPH::Vec3(hit.plane - planeHit.plane))) > LIP) {
                continue;
            }
            if (value.state == answer::SUPPORTED) {
                result.state = answer::SUPPORTED;
                return result;
            }
            continues = true;
            result.drop |= value.drop;
            result.owner |= value.owner;
        }
    }
    if (continues) {
        return result;
    }

    // A moving one-way body can itself rest on an ordinary dynamic body. Only a jump
    // towards its back opens that support. Never revisit this choice halfway through.
    if ((under && !rising) || stair) {
        result.state = answer::SUPPORTED;
    } else if (before != nullptr && key.kind == leaf_kind::BOX && before->bottom < -LIP) {
        return result;
    } else if (before != nullptr && before->depth >= 0.0f) {
        // Already inside at the prior pose. A tiny sideways overlap with a new triangle is not a landing.
        return result;
    } else if (before != nullptr && before->alignment >= FRONT) {
        result.state = answer::SUPPORTED;
    } else if (hit.alignment >= FRONT && (before == nullptr || before->alignment > -FRONT)
      && (hit.depth <= LIP || (before == nullptr && hit.ahead))) {
        result.state = answer::SUPPORTED;
    }
    return result;
}

bool one_way_filter::supports(
  const JPH::Body &actor, const JPH::Body &base, const piece &key, const sample &hit, bool record,
  f32 stepHeight
) {
    const pair_key ids{actor.GetID().GetIndexAndSequenceNumber(), base.GetID().GetIndexAndSequenceNumber()};
    // Rider queries can share the closest points, but cannot add or touch a decision.
    auto &pair = mPairs[ids];
    const auto existing = pair.entries.find(key);
    const auto *character = mParts->records[actor.GetID().GetIndex()].character.GetPtr();
    const bool under = base.IsDynamic() && (actor.IsDynamic() || character != nullptr)
      && hit.alignment <= -FRONT && !has_faces(actor.GetID());
    const bool front = hit.alignment >= FRONT;
    const bool canStep = stepHeight > 0.0f && hit.normal.GetY() >= FRONT
      && hit.bottom >= -stepHeight && hit.bottom <= DEPTH_EPSILON;
    if (existing != pair.entries.end()) {
        if (record) {
            auto &value = existing->second;
            value.touched = true;
            if (front || value.state == answer::PASSING) {
                value.contact = hit;
            }
        }
        return existing->second.state == answer::SUPPORTED && (front || under || canStep);
    }

    // A cold pair has no samples from the last frame. Ask once for all its leaves at
    // that pose, including closest points up to the relative displacement of this step.
    const auto &posesBefore = mFirst ? mPrevious : mStart;
    const auto *load = saved(posesBefore, actor.GetID());
    const auto *deck = saved(posesBefore, base.GetID());
    const bool known = load != nullptr && deck != nullptr && (!mFirst || !mTeleports.contains(ids.first));
    if (known && mFirst && !pair.hasPrevious) {
        const auto travel = JPH::Vec3((actor.GetCenterOfMassPosition() - base.GetCenterOfMassPosition())
          - (load->position - deck->position));
        const f32 turn = actor.GetWorldSpaceBounds().GetExtent().Length()
          * (actor.GetRotation() * load->rotation.Conjugated()).GetXYZ().Length() * 2.0f;
        sample_pair(actor, base, *load, *deck, travel.Length() + turn + LIP, pair.previous, true);
        pair.hasPrevious = true;
    }
    if (!mFirst && !pair.sampled && known) {
        sample_pair(actor, base, *load, *deck,
          LIP + mStep * (actor.GetLinearVelocity() - base.GetLinearVelocity()).Length(), pair.current);
        pair.sampled = true;
    }
    const auto &samples = mFirst ? pair.previous : pair.current;
    const auto prior = samples.find(key);
    const auto *before = known && prior != samples.end() ? &prior->second : nullptr;
    bool rising = false;
    if (under && (character == nullptr || character->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround)) {
        // A falling crate reaches a stationary player or a slower lift. Only the load's own rise
        // can open the underside, with one gravity step of allowance for a pair moving together.
        const auto velocity = character != nullptr ? character->GetLinearVelocity() : actor.GetPointVelocity(hit.point);
        const f32 upward = velocity.Dot(hit.normal);
        const f32 platform = base.GetPointVelocity(hit.point).Dot(hit.normal);
        rising = upward > std::max(0.0f, -platform)
          && upward - platform > std::abs(mGravityStep.Dot(hit.normal)) + DEPTH_EPSILON;
    }
    const bool stair = canStep && (before != nullptr ? before->depth < 0.0f : hit.depth <= 0.0f);
    const auto value = decide(ids, key, hit, before, rising, under, stair);
    if (record) {
        // Only begin_step publishes planes to neighbours. Same-step contacts can arrive in either order.
        pair.entries.emplace(key, value);
    }
    return value.state == answer::SUPPORTED && (front || under || stair);
}

void one_way_filter::OnStep(const JPH::PhysicsStepListenerContext &context) {
    const std::lock_guard lock(mMutex);
    mFirst = context.mIsFirstStep;
}

void one_way_filter::end_step(JPH::PhysicsSystem &system) {
    if (mListening) {
        system.RemoveStepListener(this);
        mListening = false;
    }
    for (auto &[ids, pair] : mPairs) {
        if (pair.sleeping) {
            continue;
        }
        const auto *actor = mParts->bodies.TryGetBody(JPH::BodyID(ids.first));
        const auto *base = mParts->bodies.TryGetBody(JPH::BodyID(ids.second));
        if (actor != nullptr && base != nullptr) {
            pair.relative = relative_to(*actor, *base);
        }
        std::erase_if(pair.entries, [](const auto &row) {
            return !row.second.touched && row.second.state == answer::SUPPORTED;
        });
        if (pair.ground && actor != nullptr && base != nullptr) {
            const auto *character = mParts->records[actor->GetID().GetIndex()].character.GetPtr();
            if (character != nullptr) {
                const auto contact = base->GetCenterOfMassPosition() + base->GetRotation()
                  * JPH::Vec3(pair.supportPoint);
                const auto relative = character->GetLinearVelocity() - base->GetPointVelocity(contact);
                pair.departure = std::max(0.0f, relative.Dot(pair.supportNormal));
            }
        }
        pair.ground = false;
        pair.previous.swap(pair.current);
        pair.current.clear();
        pair.hasPrevious = pair.sampled;
        pair.sampled = false;
    }
    std::erase_if(mPairs, [](const auto &row) { return row.second.entries.empty(); });
    mPriorDecks.clear();
    mPrevious.swap(mStart);
    mStart.clear();
    mPlanes.clear();
    mTeleports.clear();
    mParts = nullptr;
}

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

void one_way_filter::begin_step(JPH::PhysicsSystem &system, const contact_parts &parts, f32 dt) {
    mParts = &parts;
    mStep = dt;
    mGravityStep = system.GetGravity() * dt;
    mFirst = true;
    mSlop = system.GetPhysicsSettings().mPenetrationSlop;
    if (mFaces.empty()) {
        mPairs.clear();
        return;
    }
    const auto save = [&](JPH::BodyID id) {
        if (const auto *body = parts.bodies.TryGetBody(id)) {
            if (mStart.size() <= id.GetIndex()) {
                mStart.resize(static_cast<usize>(id.GetIndex()) + 1);
            }
            mStart[id.GetIndex()] = {id, at(*body)};
        }
    };
    const auto *active = system.GetActiveBodiesUnsafe(JPH::EBodyType::RigidBody);
    const u32 count = system.GetNumActiveBodies(JPH::EBodyType::RigidBody);
    for (u32 i = 0; i < count; ++i) {
        save(active[i]);
    }
    bool moving = count != 0 || !mPriorDecks.empty();
    for (const auto &row : mFaces) {
        const JPH::BodyID id(row.first);
        save(id);
        const auto *prior = saved(mPrevious, id);
        const auto *now = saved(mStart, id);
        moving |= prior == nullptr || now == nullptr || prior->position != now->position
          || prior->rotation != now->rotation;
    }
    if (moving) {
        system.AddStepListener(this);
        mListening = true;
    }

    for (auto &[ids, pair] : mPairs) {
        pair.sleeping = false;
        const auto *actor = parts.bodies.TryGetBody(JPH::BodyID(ids.first));
        const auto *base = parts.bodies.TryGetBody(JPH::BodyID(ids.second));
        if (actor == nullptr || base == nullptr || !mFaces.contains(ids.second)) {
            pair.entries.clear();
            continue;
        }
        const auto *prior = saved(mPrevious, base->GetID());
        if (actor->IsDynamic() && !actor->IsActive() && !base->IsActive() && !mTeleports.contains(ids.first)
          && prior != nullptr && !mPriorDecks.contains(ids.second)
          && prior->position == base->GetCenterOfMassPosition() && prior->rotation == base->GetRotation()
          && std::none_of(pair.entries.begin(), pair.entries.end(), [](const auto &row) {
              return row.second.state == answer::PASSING;
          })) {
            pair.sleeping = true;
            continue;
        }
        if (mTeleports.contains(ids.first)) {
            auto now = relative_to(*actor, *base);
            const auto &support = parts.records[base->GetID().GetIndex()];
            if (support.movesWithTransform) {
                // Parent composition has already moved the passenger. MoveKinematic only
                // reaches that same target at the end of the step.
                const auto rotation = jolt::to_jolt(support.lastPulled.rotation);
                const auto origin = jolt::to_jolt(support.lastPulled.position)
                  + rotation * base->GetShape()->GetCenterOfMass();
                now.position = rotation.Conjugated() * JPH::Vec3(actor->GetCenterOfMassPosition() - origin);
                now.rotation = rotation.Conjugated() * actor->GetRotation();
            }
            if (!now.position.IsClose(pair.relative.position, 1.0e-8f)
              || !now.rotation.IsClose(pair.relative.rotation, 1.0e-8f)) {
                pair.entries.clear();
                pair.ground = false;
                system.GetBodyInterface().InvalidateContactCache(actor->GetID());
                continue;
            }
        }

        // A single narrow-phase walk refreshes all the pieces and supplies the next start pose's
        // closest points. Include character probes. A descending carrier can outrun its passenger.
        const auto &row = parts.records[actor->GetID().GetIndex()];
        const auto *character = row.character.GetPtr();
        const f32 padding = character != nullptr ? character->GetCharacterPadding() : 0.0f;
        const f32 probes = character != nullptr ? padding + std::max(row.characterMirror.stepHeight, 0.0f)
          + JPH::CharacterVirtual::ExtendedUpdateSettings{}.mWalkStairsStepForwardTest
          + JPH::CharacterVirtualSettings{}.mPredictiveContactDistance : 0.0f;
        const auto velocity = character != nullptr ? character->GetLinearVelocity() : actor->GetLinearVelocity();
        const f32 reach = probes + LIP + (velocity - base->GetLinearVelocity()).Length() * dt;
        const auto delta = JPH::Vec3(relative_to(*actor, *base).position - pair.relative.position);
        const auto increase = base->GetRotation() * delta;
        if (pair.clearance > 0.0f) {
            pair.clearance += std::max(0.0f, increase.Dot(pair.supportNormal));
        }
        sample_pair(*actor, *base, at(*actor), at(*base), std::max(reach, pair.clearance), pair.current);
        pair.sampled = true;
        // A descending lift can outrun free fall for more than half a second. Only
        // time spent held up counts towards cancelling a request.
        const auto contact = base->GetCenterOfMassPosition() + base->GetRotation() * JPH::Vec3(pair.supportPoint);
        const f32 vertical = (velocity - base->GetPointVelocity(contact)).Dot(pair.supportNormal);
        // A character can leave the descending speed behind. Allow that initial relative separation
        // while it shrinks, never a new jump away from the platform.
        pair.departure = std::clamp(vertical, 0.0f, pair.departure);
        pair.elapsed = std::abs(vertical) < 0.01f ? pair.elapsed + dt : 0.0f;
        bool dropping = false;
        bool refresh = false;
        for (auto it = pair.entries.begin(); it != pair.entries.end();) {
            auto &value = it->second;
            const auto point = pair.current.find(it->first);
            const bool present = point != pair.current.end();
            const bool touching = present && point->second.depth >= -padding - DEPTH_EPSILON;
            value.touched = touching;
            if (value.state == answer::PASSING) {
                refresh = true;
                const bool through = present && (point->second.depth > mSlop + DEPTH_EPSILON
                  || (point->second.depth >= 0.0f && point->second.alignment < FRONT));
                const bool waiting = value.drop && present && pair.elapsed < 0.5f
                  && point->second.depth >= -pair.clearance && point->second.alignment >= FRONT
                  && (pair.ground || vertical <= pair.departure + DEPTH_EPSILON);
                if ((!through && !waiting) || (value.drop && pair.elapsed >= 0.5f)) {
                    it = pair.entries.erase(it);
                    continue;
                }
                dropping |= value.drop;
            }
            if (present && (point->second.alignment >= FRONT || value.state == answer::PASSING)) {
                value.contact = point->second;
            }
            remember(ids, it->first, value);
            ++it;
        }
        if (!dropping) {
            pair.clearance = 0.0f;
            pair.departure = 0.0f;
            pair.elapsed = 0.0f;
            pair.ground = false;
        }
        if (refresh) {
            system.GetBodyInterface().InvalidateContactCache(actor->GetID());
        }
    }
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
    const std::lock_guard lock(mMutex);
    enum class decision { UNSET, BLOCK, PASS, DROP };
    const auto side = [&](const JPH::Body &base, const JPH::Body &actor, bool firstBase) {
        const auto shape = firstBase ? hit.mSubShapeID1 : hit.mSubShapeID2;
        const auto *face = surface(base.GetID(), shape);
        // A body's own setting must never open the static floor or an ordinary kinematic lift.
        const bool character = actor.IsKinematic() && actor.GetID().GetIndex() < mParts->records.size()
          && mParts->records[actor.GetID().GetIndex()].kind == record_kind::CHARACTER;
        if (face == nullptr || (!actor.IsDynamic() && !character)) {
            return decision::UNSET;
        }
        const auto key = identify(*mParts, actor, firstBase ? hit.mSubShapeID2 : hit.mSubShapeID1, *face, shape);
        const auto direction = hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
        const auto point = offset + (firstBase ? hit.mContactPointOn1 : hit.mContactPointOn2);
        const auto contact = measure(*base.GetShape(), at(base), at(actor), *face, shape, point,
          firstBase ? direction : -direction, hit.mPenetrationDepth);
        if (supports(actor, base, key, contact, record)) {
            return decision::BLOCK;
        }
        const pair_key ids{actor.GetID().GetIndexAndSequenceNumber(), base.GetID().GetIndexAndSequenceNumber()};
        const auto pair = mPairs.find(ids);
        if (pair != mPairs.end()) {
            const auto it = pair->second.entries.find(key);
            if (it != pair->second.entries.end() && it->second.drop) {
                return decision::DROP;
            }
        }
        return decision::PASS;
    };
    const decision a = side(first, second, true);
    const decision b = side(second, first, false);
    if (a == decision::DROP || b == decision::DROP) {
        return false;
    }
    return a == decision::BLOCK || b == decision::BLOCK || (a == decision::UNSET && b == decision::UNSET);
}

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
    const auto *face = surface(platform.GetID(), shape);
    if (face == nullptr || platform.IsSensor()) {
        return true;
    }
    const std::lock_guard lock(mMutex);
    const auto key = identify(*mParts, *body, {}, *face, shape);
    auto &pair = mPairs[{body->GetID().GetIndexAndSequenceNumber(), platform.GetID().GetIndexAndSequenceNumber()}];
    if (!pair.sampled) {
        const f32 movement = actor.GetLinearVelocity().Length() * mStep;
        const f32 reach = JPH::CharacterVirtualSettings{}.mPredictiveContactDistance + stairReach + movement;
        sample_pair(*body, platform, {actor.GetCenterOfMassPosition(), actor.GetRotation()}, at(platform),
          actor.GetCharacterPadding() + reach, pair.current);
        pair.sampled = true;
    }
    const auto found = pair.current.find(key);
    return found != pair.current.end() && supports(*body, platform, key, found->second, true, stepHeight);
}

bool one_way_filter::granted(JPH::BodyID actor, const JPH::Body &platform, ecs::entity target) const {
    const auto it = mPairs.find({actor.GetIndexAndSequenceNumber(), platform.GetID().GetIndexAndSequenceNumber()});
    if (it == mPairs.end()) {
        return false;
    }
    return std::any_of(it->second.entries.begin(), it->second.entries.end(), [&](const auto &row) {
        return row.second.drop
          && (target.to_u64() == platform.GetUserData() || target.to_u64() == row.first.platformPart);
    });
}

bool one_way_filter::passing_ground(const JPH::CharacterVirtual &actor, bool &released) const {
    released = false;
    const auto id = actor.GetGroundBodyID();
    if (id.IsInvalid()) {
        return false;
    }
    const auto *body = mParts->bodies.TryGetBody(actor.GetInnerBodyID());
    const auto *ground = mParts->bodies.TryGetBody(id);
    if (body == nullptr || ground == nullptr) {
        return false;
    }
    if (!mIgnored.empty() && ignored(*body, {}, *ground, actor.GetGroundSubShapeID())) {
        released = actor.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        return true;
    }
    const auto found = mPairs.find({body->GetID().GetIndexAndSequenceNumber(), id.GetIndexAndSequenceNumber()});
    if (found == mPairs.end()) {
        return false;
    }
    const auto &pair = found->second;
    released = pair.ground;
    const auto *face = surface(id, actor.GetGroundSubShapeID());
    if (released || face == nullptr) {
        return released;
    }
    const auto key = identify(*mParts, *body, {}, *face, actor.GetGroundSubShapeID());
    const auto entryIt = pair.entries.find(key);
    return entryIt != pair.entries.end() && entryIt->second.state == answer::PASSING;
}

bool one_way_filter::drop(
  const JPH::Body &actor,
  const JPH::Body &platform,
  ecs::entity target,
  const JPH::CharacterVirtual *character,
  const contact_parts &parts
) {
    if (actor.IsSensor() || platform.IsSensor() || actor.GetID() == platform.GetID()) {
        return false;
    }
    const bool owner = target.to_u64() == platform.GetUserData();
    std::vector<sample> opened = {};
    const pair_key ids{actor.GetID().GetIndexAndSequenceNumber(), platform.GetID().GetIndexAndSequenceNumber()};
    const auto add = [&](JPH::SubShapeID shape, JPH::SubShapeID leaf, JPH::Vec3Arg normal,
                         JPH::RVec3Arg point, f32 gap, bool ground) {
        const auto *face = surface(platform.GetID(), shape);
        if (face == nullptr || (!owner && target != face->part) || normal.Dot(outward(platform, *face)) < FRONT) {
            return;
        }
        const auto key = identify(parts, actor, leaf, *face, shape);
        auto &pair = mPairs[ids];
        auto &value = pair.entries[key];
        if (value.state == answer::PASSING && value.touched && !value.drop && !ground) {
            return;
        }
        if (!value.drop) {
            pair.elapsed = 0.0f;
        }
        pair.relative = relative_to(actor, platform);
        if (ground || pair.clearance == 0.0f) {
            pair.supportNormal = normal;
            pair.supportPoint = platform.GetRotation().Conjugated()
              * JPH::Vec3(point - platform.GetCenterOfMassPosition());
        }
        pair.ground |= ground;
        pair.clearance = std::max(pair.clearance, gap + mSlop + DEPTH_EPSILON);
        const auto result = measure(*platform.GetShape(), at(platform), at(actor), *face, shape, point, normal, -gap);
        value = {result, answer::PASSING, true, true, value.owner || owner};
        opened.push_back(result);
    };
    if (character != nullptr) {
        if (character->GetGroundBodyID() != platform.GetID()
          || character->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround) {
            return false;
        }
        const f32 padding = character->GetCharacterPadding();
        const auto up = character->GetGroundNormal();
        const auto ground = character->GetGroundPosition();
        const auto groundVelocity = platform.GetPointVelocity(ground);
        const f32 travel = std::max(0.0f, -groundVelocity.Dot(up) * mStep);
        add(character->GetGroundSubShapeID(), {}, up, ground, padding + travel, true);

        // A capsule can stand just to one side of a seam and still land on the other lip a moment
        // later. Include the matching surfaces across its footprint at the same support height.
        const f32 radius = character->GetShape()->GetLocalBounds().GetExtent().GetX();
        const f32 reach = padding + travel + radius;
        const f32 footprint = radius + padding;
        visit_contacts(platform, *character, reach, [&](const JPH::CollideShapeResult &hit) {
            const auto point = platform.GetCenterOfMassPosition() + hit.mContactPointOn1;
            const auto offset = JPH::Vec3(point - ground);
            const auto normal = hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
            const auto lateral = offset - offset.Dot(up) * up;
            if (lateral.LengthSq() <= footprint * footprint
              && std::abs(offset.Dot(up)) <= padding + travel + mSlop + DEPTH_EPSILON
              && normal.Dot(up) >= character->GetCosMaxSlopeAngle()) {
                add(hit.mSubShapeID1, hit.mSubShapeID2, normal, point,
                  std::max(padding, -hit.mPenetrationDepth), false);
            }
        });
    } else if (actor.IsDynamic()) {
        visit_contacts(platform, actor, mSlop + DEPTH_EPSILON, [&](const JPH::CollideShapeResult &hit) {
            add(hit.mSubShapeID1, hit.mSubShapeID2, hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()),
              platform.GetCenterOfMassPosition() + hit.mContactPointOn1, 0.0f, false);
        });
    }
    if (opened.empty()) {
        return false;
    }
    // A moving load may also have speculative contacts beyond the drop probe's resting distance.
    // Open those on the same plane too, but never extend a child request to a sibling.
    for (auto &[key, value] : mPairs.find(ids)->second.entries) {
        if (value.state != answer::SUPPORTED || (!owner && key.platformPart != target.to_u64())) {
            continue;
        }
        const auto &hit = value.contact;
        for (const auto &plane : opened) {
            if (plane.normal.Dot(hit.normal) >= 0.5f
              && std::abs(plane.normal.Dot(JPH::Vec3(hit.plane - plane.plane))) <= LIP) {
                value.state = answer::PASSING;
                value.drop = true;
                value.owner = owner;
                break;
            }
        }
    }
    return true;
}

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
