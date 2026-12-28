#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/EActivation.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <tuple>
#include <utility>

namespace conjure::physics {

namespace {
    [[nodiscard]] auto platform_position(std::vector<platform_record> &entries, ecs::entity target) {
        return std::lower_bound(entries.begin(), entries.end(), target.to_u64(),
          [](const platform_record &entry, u64 id) {
              return entry.holder.to_u64() < id;
          });
    }

    template <typename Visit>
    class rider_collector final : public JPH::CollideShapeCollector {
        private:
            const Visit &mVisit;

        public:
            explicit rider_collector(const Visit &visit) : mVisit(visit) {}

            void AddHit(const JPH::CollideShapeResult &hit) override {
                mVisit(hit);
            }
    };

    /// <summary>
    /// Leaves out, before the exact shape test, what can never be a new load of 'base': the platform, loads
    /// reached in fewer hops (the base is one or the other), and whatever is not a dynamic solid. The base
    /// overlaps itself completely, which is the most expensive test of all.
    /// </summary>
    class platform_load_filter final : public JPH::BodyFilter {
        private:
            const JPH::Body &mBase;
            JPH::BodyID mPlatform;
            const std::vector<usize> &mSlots;   // The query may grow it.
            usize mFrontier;

        public:
            platform_load_filter(
              const JPH::Body &base,
              const JPH::BodyID &platform,
              const std::vector<usize> &slots,
              usize frontier
            ) :
                mBase(base),
                mPlatform(platform),
                mSlots(slots),
                mFrontier(frontier) {
            }

        public:
            [[nodiscard]] bool ShouldCollide(const JPH::BodyID &id) const override {
                const usize slot = id.GetIndex() < mSlots.size() ? mSlots[id.GetIndex()] : 0;
                return id != mPlatform && (slot == 0 || slot > mFrontier);
            }

            [[nodiscard]] bool ShouldCollideLocked(const JPH::Body &body) const override {
                return body.IsDynamic() && !body.IsSensor()
                  && mBase.GetCollisionGroup().CanCollide(body.GetCollisionGroup());
            }
    };

    struct platform_velocity {
        JPH::Vec3 linear = JPH::Vec3::sZero();
        JPH::Vec3 angular = JPH::Vec3::sZero();

        [[nodiscard]] JPH::Vec3 at(const JPH::Vec3 &arm) const {
            return linear + angular.Cross(arm);
        }
    };

    // One cart, any number of loads. Each load takes mass times the change at its contact, including
    // the recoil of the cart. Sum the six coefficients of that unknown recoil and the free response
    // to each load. Solving once avoids both order dependence and oscillation under a heavy stack.
    struct cart_response {
        static constexpr u32 AXES = 6;
        std::array<std::array<f64, AXES + 1>, AXES> matrix = {};

        cart_response() {
            for (u32 i = 0; i < AXES; ++i) {
                matrix[i][i] = 1.0;
            }
        }

        void add(
          const JPH::Body &cart,
          const JPH::MotionProperties &load,
          const JPH::Vec3 &arm,
          const JPH::Vec3 &change
        ) {
            const auto &motion = *cart.GetMotionProperties();
            for (u32 col = 0; col <= AXES; ++col) {
                JPH::Vec3 speed = -change;
                if (col < AXES) {
                    JPH::Vec3 axis = JPH::Vec3::sZero();
                    axis.SetComponent(col % 3, 1.0f);
                    speed = col < 3 ? axis : axis.Cross(arm);
                }
                const JPH::Vec3 impulse = load.LockTranslation(speed) / load.GetInverseMass();
                const JPH::Vec3 linear = motion.LockTranslation(impulse * motion.GetInverseMass());
                const JPH::Vec3 angular = motion.MultiplyWorldSpaceInverseInertiaByVector(
                  cart.GetRotation(), arm.Cross(impulse)
                );
                for (u32 i = 0; i < 3; ++i) {
                    matrix[i][col] += static_cast<f64>(linear[i]);
                    matrix[i + 3][col] += static_cast<f64>(angular[i]);
                }
            }
        }

        [[nodiscard]] bool solve(platform_velocity &result) {
            for (u32 col = 0; col < AXES; ++col) {
                u32 pivot = col;
                for (u32 i = col + 1; i < AXES; ++i) {
                    if (std::abs(matrix[i][col]) > std::abs(matrix[pivot][col])) {
                        pivot = i;
                    }
                }
                std::swap(matrix[pivot], matrix[col]);
                const f64 scale = matrix[col][col];
                if (std::abs(scale) < 1.0e-12) {
                    return false;
                }
                for (u32 j = col; j <= AXES; ++j) {
                    matrix[col][j] /= scale;
                }
                for (u32 i = 0; i < AXES; ++i) {
                    if (i == col) {
                        continue;
                    }
                    const f64 factor = matrix[i][col];
                    for (u32 j = col; j <= AXES; ++j) {
                        matrix[i][j] -= factor * matrix[col][j];
                    }
                }
            }
            for (u32 i = 0; i < AXES; ++i) {
                const f32 value = static_cast<f32>(matrix[i][AXES]);
                if (!std::isfinite(value)) {
                    return false;
                }
                (i < 3 ? result.linear : result.angular).SetComponent(i % 3, value);
            }
            return true;
        }
    };

    void assist(
      JPH::PhysicsSystem &system,
      JPH::Body &support,
      std::span<const platform_rider> loads,
      std::span<platform_record> platforms,
      const platform_record &previous,
      const platform_velocity &current
    ) {
        const auto &locks = system.GetBodyLockInterfaceNoLock();
        const JPH::Quat back = previous.rotation * support.GetRotation().Conjugated();
        const auto change = [&](const JPH::Body &body, const JPH::Vec3 &arm) {
            // Follow the same point in the platform's frame even at a constant angular velocity.
            const JPH::Vec3 speed = current.at(arm);
            const JPH::Vec3 delta = speed - previous.linear - previous.angular.Cross(back * arm);
            if (!support.IsDynamic()) {
                return delta;
            }
            // Friction from a sliding load also accelerates its cart. Giving that acceleration back
            // would undo the braking. Keep only the part that cannot increase the current slip speed.
            const JPH::Vec3 slip = body.GetPointVelocity(support.GetCenterOfMassPosition() + arm) - speed;
            const JPH::Vec3 after = slip + delta;
            if (after.LengthSq() > slip.LengthSq()) {
                return after * std::sqrt(slip.LengthSq() / after.LengthSq()) - slip;
            }
            return delta;
        };

        platform_velocity recoil = {};
        if (support.IsDynamic()) {
            cart_response cart = {};
            for (const auto &load : loads) {
                const JPH::Body *body = locks.TryGetBody(load.id);
                if (body != nullptr) {
                    cart.add(support, *body->GetMotionProperties(), load.arm, change(*body, load.arm));
                }
            }
            if (!cart.solve(recoil)) {
                return;
            }
        }
        auto &bodies = system.GetBodyInterfaceNoLock();
        for (const auto &load : loads) {
            JPH::Body *found = locks.TryGetBody(load.id);
            if (found == nullptr) {
                continue;
            }
            JPH::Body &body = *found;
            const auto &motion = *body.GetMotionProperties();
            const JPH::Vec3 delta = motion.LockTranslation(change(body, load.arm) + recoil.at(load.arm));
            if (delta.IsNearZero(1.0e-12f)) {
                continue;
            }
            const JPH::Vec3 impulse = delta / motion.GetInverseMass();
            const JPH::Vec3 before = body.GetLinearVelocity();
            bodies.AddImpulse(load.id, impulse);
            if (load.inner != 0) {
                // Its loads took this same outer change. Leave only the inner platform's own motion to share.
                platforms[load.inner - 1].linear += body.GetLinearVelocity() - before;
            }
            if (support.IsDynamic()) {
                bodies.AddImpulse(support.GetID(), -impulse, support.GetCenterOfMassPosition() + load.arm);
            }
        }
    }
}

void physics_world::state::track_platform(ecs::entity target, bool enabled) {
    const auto at = platform_position(platforms, target);
    if (at != platforms.end() && at->holder == target) {
        if (!enabled) {
            platforms.erase(at);
        }
    } else if (enabled) {
        platform_record entry = {};
        entry.holder = target;
        // Adding the component to a moving body must not replay its earlier acceleration.
        if (const auto *row = find_row(target); row != nullptr) {
            entry.id = row->bodyId;
            const auto *body = physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(entry.id);
            if (row->kind == record_kind::CHARACTER) {
                // The inner body reports zero even mid-walk. Only a completed, stationary sweep
                // gives a known zero baseline. Otherwise measure before lending any change.
                const bool resting = body != nullptr && row->character != nullptr && !row->firstPull
                  && !row->skipGroundCarry && !row->hasDesiredVelocity
                  && jolt::to_jolt(row->stepVelocity).IsNearZero(1.0e-12f)
                  && row->character->GetLinearVelocity().IsNearZero(1.0e-12f);
                if (!resting) {
                    entry.skip = 1;
                }
            } else if (body != nullptr && !body->IsStatic()) {
                entry.linear = body->GetLinearVelocity();
                entry.angular = body->GetAngularVelocity();
                entry.rotation = body->GetRotation();
            }
        }
        platforms.insert(at, entry);
    }
}

platform_record *physics_world::state::platform_of(ecs::entity target) {
    const auto at = platform_position(platforms, target);
    return at != platforms.end() && at->holder == target ? &*at : nullptr;
}

void physics_world::state::reset_platform(ecs::entity target, u8 steps) {
    if (auto *entry = platform_of(target); entry != nullptr) {
        entry->skip = std::max(entry->skip, steps);
    }
}

// Re-express the previous point velocity about the new centre while both shapes
// are still alive. The load's new arm is measured from this centre in gather_riders.
void physics_world::state::shift_platform_center(
  ecs::entity target, const support_state &before, const JPH::Shape &after
) {
    auto *entry = platform_of(target);
    if (entry == nullptr || entry->id != before.body || before.shape == nullptr) {
        return;
    }
    const auto shift = after.GetCenterOfMass() - before.shape->GetCenterOfMass();
    entry->linear += entry->angular.Cross(entry->rotation * shift);
}

void physics_world::state::gather_riders() {
    // Query before the character moves. Last step's listener entries omit sleeping pairs, can overflow,
    // and may still describe a surface which has since teleported away.
    platformLoads.clear();
    const auto &locks = physicsSystem->GetBodyLockInterfaceNoLock();
    const auto up = (-physicsSystem->GetGravity()).NormalizedOr(JPH::Vec3::sAxisY());
    const auto rank = [&](const platform_rider &load) {
        return std::tuple(-load.upright, load.platform, load.support, load.baseShape, load.loadShape);
    };
    const auto gather = [&](
      const JPH::Body &base,
      usize platform,
      usize frontier,
      const JPH::Vec3 &inherited
    ) {
        const auto visit = [&](const JPH::CollideShapeResult &hit) {
            const JPH::Body *load = locks.TryGetBody(hit.mBodyID2);
            if (load == nullptr) {
                return;
            }
            if (!oneWay.empty() && !oneWay.accepts(base, *load, base.GetCenterOfMassPosition(), hit, false)) {
                return;
            }
            const auto &motion = *load->GetMotionProperties();
            const JPH::Vec3 normal = hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
            const f32 upright = normal.Dot(motion.GetGravityFactor() < 0.0f ? -up : up);
            if (upright < std::numbers::sqrt2_v<f32> * 0.5f || motion.GetInverseMass() <= 0.0f) {
                return;
            }
            const usize index = hit.mBodyID2.GetIndex();
            if (index >= riderSlots.size()) {
                riderSlots.resize(index + 1);
            }
            usize &slot = riderSlots[index];
            platform_rider candidate = {};
            candidate.id = hit.mBodyID2;
            candidate.platform = platform;
            // The manifold witness on a flat face can be any corner. Project the load centre onto
            // the actual plane so a centred box never applies an arbitrary lever arm to its cart.
            const JPH::Vec3 offset(load->GetCenterOfMassPosition() - base.GetCenterOfMassPosition());
            candidate.arm = frontier == 0 ? offset - normal * normal.Dot(offset - hit.mContactPointOn1) : inherited;
            candidate.upright = upright;
            candidate.support = base.GetUserData();
            candidate.baseShape = hit.mSubShapeID1.GetValue();
            candidate.loadShape = hit.mSubShapeID2.GetValue();
            if (slot == 0) {
                platformLoads.push_back(candidate);
                slot = platformLoads.size();
            } else if (rank(candidate) < rank(platformLoads[slot - 1])) {
                platformLoads[slot - 1] = candidate;
            }
        };
        rider_collector collector(visit);
        JPH::CollideShapeSettings query = {};
        query.mMaxSeparationDistance = 0.001f;   // Rounding at a resting contact, not speculative travel.
        const auto layer = base.GetObjectLayer();
        physicsSystem->GetNarrowPhaseQuery().CollideShape(
          base.GetShape(), JPH::Vec3::sOne(), base.GetCenterOfMassTransform(), query,
          base.GetCenterOfMassPosition(), collector,
          physicsSystem->GetDefaultBroadPhaseLayerFilter(layer), physicsSystem->GetDefaultLayerFilter(layer),
          platform_load_filter(base, platforms[platform].id, riderSlots, frontier)
        );
    };
    for (usize i = 0; i < platforms.size(); ++i) {
        auto &entry = platforms[i];
        const auto *row = find_row(entry.holder);
        const auto *body = row != nullptr ? locks.TryGetBody(row->bodyId) : nullptr;
        if (body == nullptr || body->IsStatic() || body->IsSensor()) {
            entry.id = {};
            entry.skip = 1;
            continue;
        }
        if (!entry.id.IsInvalid() && entry.id != row->bodyId) {
            entry.skip = 1;
        }
        entry.id = row->bodyId;
        entry.character = row->kind == record_kind::CHARACTER;
        entry.departed = false;
        entry.start = body->GetCenterOfMassPosition();
        if (!body->IsActive()) {
            entry.linear = body->GetLinearVelocity();
            entry.angular = body->GetAngularVelocity();
            entry.rotation = body->GetRotation();
        } else if (entry.skip == 0) {
            gather(*body, i, 0, JPH::Vec3::sZero());
        }
    }
    for (usize first = 0; first < platformLoads.size();) {
        const usize end = platformLoads.size();
        for (; first < end; ++first) {
            // Gathering may grow the vector, so copy the parent before appending children.
            const platform_rider parent = platformLoads[first];
            const JPH::Body *body = locks.TryGetBody(parent.id);
            if (body != nullptr) {
                gather(*body, parent.platform, end, parent.arm);
            }
        }
    }
    // A cart may itself be riding on a ferry. Mark the winning connection to each inner platform
    // before sorting, and start the walk only at the outermost platforms. Each load has one parent,
    // so cycles (possible with opposing gravity factors) are unreachable and get no assistance.
    platformOrder.clear();
    for (usize i = 0; i < platforms.size(); ++i) {
        const auto id = platforms[i].id;
        if (id.IsInvalid()) {
            continue;
        }
        const usize slot = id.GetIndex() < riderSlots.size() ? riderSlots[id.GetIndex()] : 0;
        if (slot == 0) {
            platformOrder.push_back(i);
        } else {
            platformLoads[slot - 1].inner = i + 1;
        }
    }
    for (const auto &load : platformLoads) {
        riderSlots[load.id.GetIndex()] = 0;
    }
    std::sort(platformLoads.begin(), platformLoads.end(), [](const auto &a, const auto &b) {
        return std::tie(a.platform, a.id) < std::tie(b.platform, b.id);
    });
    usize next = 0;
    for (usize i = 0; i < platforms.size(); ++i) {
        auto &entry = platforms[i];
        entry.first = next;
        while (next < platformLoads.size() && platformLoads[next].platform == i) {
            ++next;
        }
        entry.end = next;
    }
}

bool physics_world::state::carry_riders(f32 fixedDeltaTime) {
    // No bodies can disappear between the two halves of this owner-thread step.
    bool staged = false;
    const auto &locks = physicsSystem->GetBodyLockInterfaceNoLock();
    for (usize cursor = 0; cursor < platformOrder.size(); ++cursor) {
        auto &entry = platforms[platformOrder[cursor]];
        JPH::Body &body = *locks.TryGetBody(entry.id);
        platform_velocity current = {};
        if (entry.character) {
            const auto &character = *records[entry.id.GetIndex()].character;
            const JPH::Vec3 up = character.GetUp();
            const f32 vertical = entry.departed ? entry.sweepVertical : character.GetLinearVelocity().Dot(up);
            // Stair and floor snaps change height without launching a load. Take the actual sideways
            // movement and at most the vertical motion the character was given, in its own direction.
            const JPH::Vec3 measured = JPH::Vec3(body.GetCenterOfMassPosition() - entry.start) / fixedDeltaTime;
            const f32 height = measured.Dot(up);
            const f32 limited = std::clamp(height, std::min(0.0f, vertical), std::max(0.0f, vertical));
            current.linear = measured + (limited - height) * up;
        } else {
            current.linear = body.GetLinearVelocity();
            current.angular = body.GetAngularVelocity();
        }
        const auto direct = std::span(platformLoads).subspan(entry.first, entry.end - entry.first);
        const usize before = platformOrder.size();
        for (const auto &load : direct) {
            if (load.inner != 0) {
                platformOrder.push_back(load.inner - 1);
            }
        }
        std::span<const platform_rider> loads = direct;
        if (platformOrder.size() != before) {
            // Carry the whole branch at its base contact. Expand a single platform at a time so even
            // a tall stack of carts needs only one copy of the loads in scratch space.
            nestedLoads.assign(direct.begin(), direct.end());
            for (usize i = 0; i < nestedLoads.size(); ++i) {
                const auto parent = nestedLoads[i];
                if (parent.inner != 0) {
                    const auto &inner = platforms[parent.inner - 1];
                    for (usize j = inner.first; j < inner.end; ++j) {
                        nestedLoads.push_back(platformLoads[j]);
                        nestedLoads.back().arm = parent.arm;
                    }
                }
            }
            loads = nestedLoads;
        }
        if (!loads.empty()) {
            assist(*physicsSystem, body, loads, platforms, entry, current);
            if (entry.character && !current.linear.IsNearZero(1.0e-12f)) {
                // ExtendedUpdate already put the solid capsule at the end of the sweep. Solving
                // there against a load still at the start gives even a centred box a tipping torque.
                // Run just the kinematic proxy through the physical travel, leaving snaps in place.
                const auto end = body.GetPosition();
                auto &bodies = physicsSystem->GetBodyInterfaceNoLock();
                bodies.SetPosition(entry.id, end - current.linear * fixedDeltaTime, JPH::EActivation::DontActivate);
                bodies.MoveKinematic(entry.id, end, body.GetRotation(), fixedDeltaTime);
                // The moving body now supplies the surface speed that friction would otherwise add.
                auto &row = records[entry.id.GetIndex()];
                entry.stagedSurface = std::exchange(row.stepVelocity, math::vec3(0.0f));
                staged = true;
            }
        }
        // Baseline after the counter-impulse, or the next step would feed that same recoil back to the loads.
        entry.linear = body.IsDynamic() ? body.GetLinearVelocity() : current.linear;
        entry.angular = body.IsDynamic() ? body.GetAngularVelocity() : current.angular;
        entry.rotation = body.GetRotation();
        if (entry.skip != 0) {
            --entry.skip;
        }
    }
    return staged;
}

void physics_world::state::finish_platform_characters() {
    auto &bodies = physicsSystem->GetBodyInterfaceNoLock();
    for (auto &entry : platforms) {
        if (entry.stagedSurface.has_value()) {
            bodies.SetLinearAndAngularVelocity(entry.id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
            records[entry.id.GetIndex()].stepVelocity = *entry.stagedSurface;
            entry.stagedSurface.reset();
        }
    }
}

}
