#pragma once

#include "physics/one_way_geometry.h"
#include "physics/shape_builder.h"

#include "conjure/ecs/query.h"
#include "conjure/ecs/world.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/PhysicsStepListener.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <array>
#include <compare>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace conjure::physics {

    struct contact_parts;

    // Tells Jolt whether a contact with a One Way collider is solid. A contact is solid if the body already
    // stands on that surface, was above it one step ago, or came down onto its end. Everything else passes.
    // The filter never sets a velocity, a position, a normal, or a depth.
    //
    // It works from two things: where both bodies were at the start of the last step and of this one, and the
    // surfaces each part of a body met last. The owner thread rolls both between the collision steps. The
    // contact callbacks only read them, and append what they learn to a list of their own job slot.
    class one_way_filter final : private JPH::PhysicsStepListener {
        private:
            using pose = one_way::pose;
            using plane = one_way::plane;
            using contact = one_way::contact;

            // Poses at the start of the previous step and of this one.
            struct motion {
                pose before = {};
                pose now = {};
                u32 count = 0;

                void push(const pose &next) noexcept;
                [[nodiscard]] bool known() const noexcept {
                    return count > 1;
                }
            };

            // One convex collider of an actor. Its subshape id changes when a sibling retires, this does not.
            struct leaf_key {
                u64 part = 0;
                JPH::EShapeSubType shape = JPH::EShapeSubType::Box;

                auto operator<=>(const leaf_key &) const = default;
            };

            // A surface that a leaf met, in the space of the platform's origin.
            struct memory {
                JPH::BodyID actor = {};
                leaf_key leaf = {};
                JPH::BodyID platform = {};
                u64 part = 0;               // the one-way collider, 0 for an ordinary body
                leaf_kind kind = leaf_kind::BOX;
                bool solid = false;
                bool under = false;         // the open side of a dynamic platform
                bool inside = false;        // open, and overlapping
                bool silent = false;        // another part of the body stood on the platform when this one went in
                bool repeated = false;      // Jolt went on with a solid contact, and may name one piece for several
                u32 age = 0;                // in steps while the body was awake
                bool held = false;          // no surface: the rule would have held what a DropThrough lets pass
                plane face = {};
            };

            struct track {
                JPH::BodyID id = {};
                motion step = {};           // of each collision step
                motion update = {};         // of each whole Update, in which a character moves only once
                bool listed = false;
                bool awake = false;         // as the current collision step began
                bool near = true;           // a one-way platform is in reach, so that ordinary floors matter too
                bool renewed = false;       // met something in the current collision step
                std::vector<memory> memories = {};

                // The lists keep their room, and the row stays listed until the next roll.
                void clear() noexcept {
                    id = {};
                    step = {};
                    update = {};
                    awake = false;
                    near = true;
                    renewed = false;
                    memories.clear();
                }
            };

            // A DropThrough that has not ended.
            struct request {
                JPH::BodyID actor = {};
                JPH::BodyID platform = {};
                u64 part = 0;               // 0 for the whole platform
                plane face = {};            // what the actor stood on
                u64 stoodOn = 0;            // the collider of that face
                leaf_kind kind = leaf_kind::BOX;
                f32 age = 0.0f;
                f32 heldFor = 0.0f;
                bool held = false;          // the rule would have held the actor in the last step
                bool begun = false;

                [[nodiscard]] bool covers(JPH::BodyID load, JPH::BodyID base, u64 piece) const noexcept {
                    return actor == load && platform == base && (part == 0 || part == piece);
                }
            };

            // One leaf in front of one one-way piece, in the space of the platform's origin.
            struct meeting {
                const JPH::Body &actor;
                const JPH::Body &platform;
                const one_way_surface &piece;
                JPH::SubShapeID leaf = {};
                leaf_key key = {};
                std::span<const memory> memories = {};
                const JPH::CharacterVirtual *character = nullptr;
                plane face = {};
                JPH::Vec3 top = JPH::Vec3::sZero();    // the contact, brought onto the plane
                pose before = {};           // of the actor, one step ago
                pose now = {};
                pose platformNow = {};
                bool known = false;         // both bodies have a pose from one step ago
                f32 dt = 0.0f;
                f32 climb = 0.0f;           // how much higher a surface may lie and still go on
            };

            struct footing {
                const one_way_surface *piece = nullptr;
                JPH::Vec3 point = JPH::Vec3::sZero();
            };

            // One probe answers for all pieces of a platform that a character asks about during his update.
            struct probe {
                JPH::BodyID actor = {};
                JPH::BodyID platform = {};
                JPH::SubShapeID shape = {};
                std::optional<contact> hit = std::nullopt;     // none in the entry that says the pair was asked
            };

            const contact_parts *mParts = nullptr;
            std::set<std::pair<u64, u64>> mIgnored = {};
            std::map<u64, std::vector<u64>> mAncestors = {};
            std::set<u64> mIgnoredRoots = {};
            std::set<std::pair<u64, u64>> mChangedPairs = {};
            std::optional<ecs::query> mParentChanges = std::nullopt;
            bool mPathsDirty = false;

            std::map<u32, std::vector<one_way_surface>> mFaces = {};
            std::map<u32, std::vector<one_way_surface>> mPriorFaces = {};   // of what was reshaped since the last step
            std::map<u32, pose> mTeleports = {};                            // where each body was before
            std::vector<track> mTracks = {};                                // by body index
            std::vector<u32> mMoving = {};                                  // rows whose pose may still change
            std::vector<u32> mRenewed = {};
            std::vector<JPH::AABox> mReaches = {};                          // of the platforms, when they are few
            std::vector<std::vector<memory>> mNotes = {};                   // one list per job slot
            std::vector<memory> mCharacterNotes = {};
            std::vector<request> mRequests = {};
            std::vector<probe> mProbes = {};
            f32 mUpdateTime = 0.0f;
            f32 mStepTime = 0.0f;
            f32 mSlack = 0.0f;                                              // how deep a resting body may lie
            bool mListening = false;

            void OnStep(const JPH::PhysicsStepListenerContext &context) override;

            [[nodiscard]] static leaf_key key_of(
              const contact_parts &parts, const JPH::Body &actor, JPH::SubShapeID leaf
            );

            [[nodiscard]] const one_way_surface *piece_of(JPH::BodyID platform, JPH::SubShapeID shape) const;
            [[nodiscard]] const track *find(JPH::BodyID id) const;
            [[nodiscard]] track &track_of(JPH::BodyID id);
            [[nodiscard]] bool is_character(JPH::BodyID id) const;
            [[nodiscard]] std::span<const memory> memories_of(JPH::BodyID id) const;
            [[nodiscard]] motion motion_of(const JPH::Body &body, bool character) const;
            [[nodiscard]] bool asked(JPH::BodyID actor, JPH::BodyID platform, u64 part) const;

            [[nodiscard]] meeting meet(
              const JPH::Body &actor, JPH::SubShapeID leaf, const JPH::Body &platform,
              const one_way_surface &piece, const plane &face
            ) const;
            [[nodiscard]] std::optional<plane> seen_from(
              const meeting &here, JPH::BodyID platform, const plane &face
            ) const;
            [[nodiscard]] std::optional<bool> goes_on(const meeting &here, const contact *touch) const;
            [[nodiscard]] bool stands(const meeting &here) const;
            [[nodiscard]] bool hangs_below(const meeting &here) const;
            [[nodiscard]] std::optional<footing> ground_under(const meeting &here) const;
            [[nodiscard]] bool on_this_mesh(const meeting &here) const;
            template <class Ask>
            [[nodiscard]] bool bears(const meeting &here, const Ask &ask) const;
            [[nodiscard]] memory memory_of(const meeting &here, const contact *hit, bool solid) const;

            void note(const memory &value);
            void note_contact(
              const JPH::Body &actor, JPH::SubShapeID leaf, const JPH::Body &platform, JPH::SubShapeID shape,
              JPH::Vec3Arg normal, JPH::RVec3Arg point, std::vector<memory> &into
            ) const;
            [[nodiscard]] const contact *probe_contact(
              const JPH::Body &actor, const JPH::Body &platform, JPH::SubShapeID shape, f32 reach
            );

            void clear_tracks();
            void settle_teleports(JPH::PhysicsSystem &system);
            void roll_poses(JPH::PhysicsSystem &system, bool update);
            void find_reaches();
            void roll_requests(bool update);
            void roll_memories(bool update);
            void take(const memory &value);
            static void keep_repeated(std::vector<memory> &memories);
            void refresh_contacts(JPH::PhysicsSystem &system) const;

        public:
            [[nodiscard]] bool empty() const noexcept {
                return mFaces.empty() && mIgnored.empty();
            }

            [[nodiscard]] bool has_faces(JPH::BodyID id) const {
                return mFaces.contains(id.GetIndexAndSequenceNumber());
            }

            void before_reshape(JPH::BodyID id);
            void install(JPH::BodyID id, const std::vector<one_way_surface> &faces);
            void forget(JPH::BodyID id);
            // Call this before the body moves.
            void teleported(JPH::BodyID id, const JPH::BodyInterface &bodies);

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

            // slotCount is the number of job slots that can report a contact during the Update.
            void begin_step(
              JPH::PhysicsSystem &system, const contact_parts &parts, f32 dt, u32 collisionSteps, u32 slotCount
            );
            void end_step(JPH::PhysicsSystem &system);

            // Rider queries ask with record off: they share the answers, but leave no memory.
            [[nodiscard]] bool accepts(
              const JPH::Body &first,
              const JPH::Body &second,
              JPH::RVec3Arg offset,
              const JPH::CollideShapeResult &hit,
              bool record = true
            );
            // Jolt gives this contact to its solver, from any job.
            void touched(const JPH::Body &first, const JPH::Body &second, const JPH::ContactManifold &manifold);

            [[nodiscard]] bool accepts_character(
              const JPH::CharacterVirtual &actor,
              const JPH::Body &platform,
              JPH::SubShapeID shape,
              f32 stairReach,
              f32 stepHeight
            );
            void touched_character(const JPH::CharacterVirtual &actor);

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
            [[nodiscard]] bool ignored(
              const JPH::Body &a,
              JPH::SubShapeID shapeA,
              const JPH::Body &b,
              JPH::SubShapeID shapeB
            ) const;
    };
}
