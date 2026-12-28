#pragma once

#include "physics/shape_builder.h"

#include "conjure/ecs/query.h"
#include "conjure/ecs/world.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/PhysicsStepListener.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <compare>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace conjure::physics {

    struct contact_parts;

    // The owner publishes the poses and faces before Jolt starts. Validation jobs share the
    // decisions, including those made in earlier collision steps of the same Update.
    class one_way_filter final : private JPH::PhysicsStepListener {
        private:
            struct pose {
                JPH::RVec3 position = JPH::RVec3::sZero();
                JPH::Quat rotation = JPH::Quat::sIdentity();
            };

            struct piece {
                u64 actorPart = 0;
                u64 platformPart = 0;
                u32 triangle = 0;
                leaf_kind kind = leaf_kind::BOX;
                one_way_face side = one_way_face::OFF;
                JPH::EShapeSubType actorKind = JPH::EShapeSubType::Box;

                auto operator<=>(const piece &) const = default;
            };

            struct sample {
                JPH::RVec3 point = JPH::RVec3::sZero();
                JPH::Vec3 normal = JPH::Vec3::sZero();
                f32 alignment = 0.0f;
                f32 depth = 0.0f;
                bool ahead = false;
                JPH::RVec3 plane = JPH::RVec3::sZero();
                f32 bottom = 0.0f;   // lowest point of this actor piece above the one-way plane
            };

            enum class answer { SUPPORTED, PASSING };

            struct entry {
                sample contact = {};
                answer state = answer::PASSING;
                bool touched = false;
                bool drop = false;
                bool owner = false;
            };

            struct pair_state {
                std::map<piece, entry> entries = {};
                std::map<piece, sample> previous = {};
                std::map<piece, sample> current = {};
                pose relative = {};
                JPH::Vec3 supportNormal = JPH::Vec3::sZero();
                JPH::RVec3 supportPoint = JPH::RVec3::sZero();
                f32 departure = 0.0f;
                f32 clearance = 0.0f;
                f32 elapsed = 0.0f;
                bool ground = false;
                bool hasPrevious = false;
                bool sampled = false;
                bool sleeping = false;
            };

            struct plane {
                piece key = {};
                u32 platform = 0;
                entry value = {};
            };

            using pair_key = std::pair<u32, u32>;
            struct saved_pose {
                JPH::BodyID id = {};
                pose value = {};
            };
            using poses = std::vector<saved_pose>;

            struct prior_deck {
                JPH::RefConst<JPH::Shape> shape = {};
                std::vector<one_way_surface> faces = {};
            };
            std::map<u32, prior_deck> mPriorDecks = {};
            bool mListening = false;

            const contact_parts *mParts = nullptr;
            std::set<std::pair<u64, u64>> mIgnored = {};
            std::map<u64, std::vector<u64>> mAncestors = {};
            std::set<u64> mIgnoredRoots = {};
            std::set<std::pair<u64, u64>> mChangedPairs = {};
            std::optional<ecs::query> mParentChanges = std::nullopt;
            bool mPathsDirty = false;
            std::map<u32, std::vector<one_way_surface>> mFaces = {};
            std::map<pair_key, pair_state> mPairs = {};
            std::map<u32, std::vector<plane>> mPlanes = {};
            poses mPrevious = {};
            poses mStart = {};
            std::set<u32> mTeleports = {};
            f32 mStep = 0.0f;
            JPH::Vec3 mGravityStep = JPH::Vec3::sZero();
            f32 mSlop = 0.0f;
            bool mFirst = true;
            std::mutex mMutex = {};

            void OnStep(const JPH::PhysicsStepListenerContext &context) override;
            static const pose *saved(const poses &table, JPH::BodyID id);
            static pose at(const JPH::Body &body);
            static pose relative_to(const JPH::Body &actor, const JPH::Body &base);
            static piece identify(
              const contact_parts &parts, const JPH::Body &actor, JPH::SubShapeID leaf,
              const one_way_surface &face, JPH::SubShapeID shape
            );
            static sample measure(
              const JPH::Shape &platform, const pose &deck, const pose &load, const one_way_surface &face,
              JPH::SubShapeID shape, JPH::RVec3Arg point, JPH::Vec3Arg normal, f32 depth
            );
            void sample_pair(
              const JPH::Body &actor, const JPH::Body &base, const pose &load, const pose &deck, f32 distance,
              std::map<piece, sample> &result, bool previous = false
            ) const;
            void remember(pair_key ids, const piece &key, const entry &value);
            [[nodiscard]] entry decide(
              pair_key ids, const piece &key, const sample &hit, const sample *before, bool rising, bool under,
              bool stair
            ) const;
            [[nodiscard]] bool supports(
              const JPH::Body &actor, const JPH::Body &base, const piece &key, const sample &hit, bool record,
              f32 stepHeight = 0.0f
            );

        public:
            [[nodiscard]] bool empty() const noexcept {
                return mFaces.empty() && mIgnored.empty();
            }

            [[nodiscard]] bool has_faces(JPH::BodyID id) const {
                return mFaces.contains(id.GetIndexAndSequenceNumber());
            }

            void before_reshape(JPH::BodyID id, const JPH::Shape *shape);
            void install(JPH::BodyID id, const std::vector<one_way_surface> &faces);
            void forget(JPH::BodyID id);
            void teleported(JPH::BodyID actor);
            void begin_step(JPH::PhysicsSystem &system, const contact_parts &parts, f32 dt);
            bool set_ignored(u64 a, u64 b, bool ignore);
            void check_parents(ecs::world &world, ecs::component_id parent, u64 since);
            void entity_destroyed(ecs::entity target) noexcept {
                if (!mIgnoredRoots.empty() && mIgnoredRoots.contains(target.to_u64())) {
                    mPathsDirty = true;
                }
            }
            void hierarchy_changed() noexcept {
                if (!mIgnored.empty()) {
                    mPathsDirty = true;
                }
            }
            [[nodiscard]] bool paths_dirty() const noexcept {
                return mPathsDirty;
            }
            // Supply the system only before a push applies Sleep and creates new bodies.
            void purge_ignored(const ecs::world *world, JPH::PhysicsSystem *system = nullptr,
              const contact_parts *parts = nullptr);
            void end_step(JPH::PhysicsSystem &system);

            [[nodiscard]] bool accepts(
              const JPH::Body &first,
              const JPH::Body &second,
              JPH::RVec3Arg offset,
              const JPH::CollideShapeResult &hit,
              bool record = true
            );
            [[nodiscard]] bool accepts_character(
              const JPH::CharacterVirtual &actor,
              const JPH::Body &platform,
              JPH::SubShapeID shape,
              f32 stairReach,
              f32 stepHeight
            );
            [[nodiscard]] bool passing_ground(const JPH::CharacterVirtual &actor, bool &released) const;
            [[nodiscard]] bool granted(JPH::BodyID actor, const JPH::Body &platform, ecs::entity target) const;
            [[nodiscard]] bool drop(
              const JPH::Body &actor,
              const JPH::Body &platform,
              ecs::entity target,
              const JPH::CharacterVirtual *character,
              const contact_parts &parts
            );

        private:
            [[nodiscard]] const one_way_surface *surface(JPH::BodyID platform, JPH::SubShapeID shape) const;
            [[nodiscard]] bool ignored(
              const JPH::Body &a,
              JPH::SubShapeID shapeA,
              const JPH::Body &b,
              JPH::SubShapeID shapeB
            ) const;
    };
}
