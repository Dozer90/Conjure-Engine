#pragma once

#include "physics/body_record.h"
#include "physics/contact_collector.h"
#include "physics/jolt_include.h"
#include "physics/jolt_job_system.h"
#include "physics/jolt_layers.h"
#include "physics/jolt_runtime.h"
#include "physics/jolt_temp_allocator.h"
#include "physics/one_way_filter.h"
#include "physics/shape_builder.h"
#include "physics/shape_cache.h"
#include "physics/warn_limiter.h"

#include "conjure/physics/physics_world.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/types.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/query.h"
#include "conjure/ecs/world.h"

#include <Jolt/Geometry/AABox.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Real.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <span>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// The private state of physics_world (docs/design/14_physics.md 2.6) and the operations the
// physics_world_*.cpp files share. Every container is reserved at construction (P15) except
// liveRowByEntityIndex, which is sized by entity index rather than by body count: claim_row grows it in
// ROW_BLOCK entity-index steps when a body lands on an index beyond the table (body creation, where Jolt
// allocates the body anyway), and the pull never grows it. A reserve by body count would buy nothing, and
// the ecs world exposes no entity capacity to reserve from, so the table starts empty.
//
// A physics component that is switched off (component_flags::SWITCHABLE) is to physics as if the entity did
// not have it: a rigid_body that is off leaves colliders that make a static body, a collider that is off is
// not in the shape, a character that is off is gone. The observers get REMOVED and ADDED for the switch, the
// queries leave out what is off, and every other read goes through read_counting() or write_counting().
// All physics components of an entity that is off itself, disabled or under a disabled parent (inactive), count
// as switched off: it has no row, waits for none, and the observers of the two tags take its body away and ask
// for it again.

namespace conjure::physics {

    /// <summary>
    /// Distinguishes a completed move from velocity edits during suspension. Piece changes also
    /// preserve the previous point velocity of a platform whose body comes back before the next step.
    /// </summary>
    struct suspended_motion {
        math::vec3 linear = math::vec3(0.0f);
        math::vec3 angular = math::vec3(0.0f);
        bool expireLinear = false;
        bool expireAngular = false;
        bool wasAwake = false;
        JPH::BodyID platformId = {};
        math::vec3 platformCenter = math::vec3(0.0f);
    };

    /// <summary>
    /// An object switched off after the step must leave immediately. Finish that step's contacts before
    /// freeing the row they identify. The usual collection then leaves its EXIT for the following step.
    /// </summary>
    enum class contact_phase : u8 {
        IDLE,
        AFTER_STEP,
        COLLECTED_EARLY
    };

    /// <summary>
    /// A queued gameplay mutation (P9), applied in call order at the next push_transforms.
    /// </summary>
    struct body_command {
        enum class kind : u8 {
            ADD_FORCE,
            ADD_FORCE_AT,
            ADD_IMPULSE,
            ADD_IMPULSE_AT,
            ADD_TORQUE,
            ADD_ANGULAR_IMPULSE,
            SET_LINEAR_VELOCITY,
            SET_ANGULAR_VELOCITY,
            TELEPORT,
            MOVE_KINEMATIC,
            SET_GRAVITY,
            ACTIVATE,
            DEACTIVATE,
            CHARACTER_MOVE
        };

        kind type = kind::ADD_FORCE;
        bool kept = false;                        // already carried over one step for a pending entity
        bool scaleByMass = false;                 // vectorA is acceleration or velocity change until the push
        ecs::entity target = {};
        math::vec3 vectorA = math::vec3(0.0f);    // force / impulse / velocity / position
        math::vec3 vectorB = math::vec3(0.0f);    // application point
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
    };

    /// <summary>
    /// What a body command meets (code sweep F413): a character, or a body by its motion type, with the
    /// kinematic body that follows its transform (KINEMATIC_MOVES_WITH_TRANSFORM) told apart from the plain
    /// one that move_kinematic drives. A collider without a rigid_body is a STATIC_BODY (P8).
    /// </summary>
    enum class command_target : u8 {
        CHARACTER,
        STATIC_BODY,
        KINEMATIC_BODY,
        KINEMATIC_BODY_FOLLOWING_TRANSFORM,
        DYNAMIC_BODY
    };

    /// <summary>
    /// True when the command can act on that kind of body. This one table decides both the refusal at the
    /// call (physics_world::state::queue, with the kind the components describe) and the counted drop at
    /// the push (apply_commands, with the kind of the row), so the two can never disagree. wake and sleep
    /// are accepted everywhere: they do nothing on a static body, which is never awake (is_sleeping is true
    /// for it), and on a character, which never sleeps.
    /// </summary>
    [[nodiscard]] constexpr bool command_applies(body_command::kind type, command_target target) noexcept {
        switch (type) {
            case body_command::kind::ADD_FORCE:
            case body_command::kind::ADD_FORCE_AT:
            case body_command::kind::ADD_IMPULSE:
            case body_command::kind::ADD_IMPULSE_AT:
            case body_command::kind::ADD_TORQUE:
            case body_command::kind::ADD_ANGULAR_IMPULSE:
                return target == command_target::DYNAMIC_BODY;
            case body_command::kind::SET_LINEAR_VELOCITY:
            case body_command::kind::SET_ANGULAR_VELOCITY:
                return target != command_target::CHARACTER && target != command_target::STATIC_BODY;
            case body_command::kind::MOVE_KINEMATIC:
                return target == command_target::KINEMATIC_BODY;
            case body_command::kind::CHARACTER_MOVE:
                return target == command_target::CHARACTER;
            case body_command::kind::TELEPORT:
            case body_command::kind::SET_GRAVITY:
            case body_command::kind::ACTIVATE:
            case body_command::kind::DEACTIVATE:
                return true;
        }
        return false;
    }

    /// <summary>
    /// The public function a command came from ("add_force"), for the message of a refusal.
    /// </summary>
    [[nodiscard]] constexpr std::string_view command_name(const body_command &command) noexcept {
        switch (command.type) {
            case body_command::kind::ADD_FORCE:
                return command.scaleByMass ? "add_acceleration" : "add_force";
            case body_command::kind::ADD_FORCE_AT:
                return command.scaleByMass ? "add_acceleration" : "add_force_at";
            case body_command::kind::ADD_IMPULSE:
                return command.scaleByMass ? "add_velocity_change" : "add_impulse";
            case body_command::kind::ADD_IMPULSE_AT:
                return command.scaleByMass ? "add_velocity_change" : "add_impulse_at";
            case body_command::kind::ADD_TORQUE:
                return "add_torque";
            case body_command::kind::ADD_ANGULAR_IMPULSE:
                return "add_angular_impulse";
            case body_command::kind::SET_LINEAR_VELOCITY:
                return "set_linear_velocity";
            case body_command::kind::SET_ANGULAR_VELOCITY:
                return "set_angular_velocity";
            case body_command::kind::TELEPORT:
                return "teleport";
            case body_command::kind::MOVE_KINEMATIC:
                return "move_kinematic";
            case body_command::kind::SET_GRAVITY:
                return "set_gravity";
            case body_command::kind::ACTIVATE:
                return "wake";
            case body_command::kind::DEACTIVATE:
                return "sleep";
            case body_command::kind::CHARACTER_MOVE:
                return "character_move";
        }
        return "";
    }

    /// <summary>
    /// How a refusal names the kind of body it met ("a static body").
    /// </summary>
    [[nodiscard]] constexpr std::string_view command_target_name(command_target target) noexcept {
        switch (target) {
            case command_target::CHARACTER:
                return "a character";
            case command_target::STATIC_BODY:
                return "a static body";
            case command_target::KINEMATIC_BODY:
                return "a kinematic body";
            case command_target::KINEMATIC_BODY_FOLLOWING_TRANSFORM:
                return "a kinematic body that follows its transform";
            case command_target::DYNAMIC_BODY:
                return "a dynamic body";
        }
        return "";
    }

    /// <summary>
    /// The component ids the world observes and reads, resolved at attach.
    /// </summary>
    struct physics_component_ids {
        ecs::component_id rigidBody = {};
        ecs::component_id box = {};
        ecs::component_id sphere = {};
        ecs::component_id capsule = {};
        ecs::component_id convex = {};
        ecs::component_id mesh = {};
        ecs::component_id material = {};
        ecs::component_id character = {};
        ecs::component_id parent = {};
        ecs::component_id localTransform = {};
        ecs::component_id interpolatedTransform = {};
        ecs::component_id disabled = {};
        ecs::component_id inactive = {};
        ecs::component_id jointId = {};
        ecs::component_id platformId = {};

        [[nodiscard]] bool is_complete() const noexcept;
        [[nodiscard]] bool is_collider(ecs::component_id id) const noexcept;
        [[nodiscard]] bool is_body_defining(ecs::component_id id) const noexcept;
    };

    /// <summary>
    /// True when no component is NaN or infinite: what a command or query may hand Jolt.
    /// </summary>
    [[nodiscard]] inline bool is_finite(const math::vec3 &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    /// <summary>
    /// True when no component is NaN or infinite.
    /// </summary>
    [[nodiscard]] inline bool is_finite(const math::quat &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
    }

    /// <summary>
    /// What an exit event needs of a body whose row is gone (physics_world::state::destroyedBodies).
    /// </summary>
    struct destroyed_body {
        u32 body = 0;   // JPH::BodyID::GetIndexAndSequenceNumber
        u8 layer = 0;
        ecs::entity entity = {};
    };

    /// <summary>
    /// What a body is to the bodies around it (#348): where it is, the shape it has there, the layer it
    /// collides on and whether it is solid, which a trigger is not. Read from Jolt
    /// (physics_world::state::support_state_of), so it is the body before a change when it is read before the
    /// Jolt call that makes the change, and the body after it when it is read after.
    /// </summary>
    struct support_state {
        JPH::AABox bounds = {};   // of the shape, in the world
        JPH::RVec3 position = JPH::RVec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
        const JPH::Shape *shape = nullptr;
        u8 layer = 0;
        bool solid = false;       // false also for a row that has no body in the broad phase
        JPH::BodyID body = {};    // the body this is about, including a character's inner capsule
    };

    /// <summary>
    /// A space in which what bodies rest on, or lie inside, has changed (physics_world::state::supportChanges).
    /// The body that changed lies in that space itself and is left out: whatever changed it woke it where
    /// that was needed, and a sleep() queued for it in the same push has to hold.
    /// </summary>
    struct support_change {
        JPH::AABox bounds = {};
        u8 layer = 0;               // of the body that changed: only what collides with it is woken
        JPH::BodyID changed = {};   // the body that changed
    };

    // Only parented colliders need these records. Neither a body nor a shape owns an ECS pointer.
    struct part_load {
        u8 pending = 0;
        u8 failed = 0;

        [[nodiscard]] bool operator==(const part_load &) const = default;
    };

    // Geometry stays in this entity's frame. Its placement in the outer compound changes independently.
    struct part_geometry {
        shape_build_result built = {};
        math::vec3 scale = math::vec3(1.0f);
        u64 signature = 0;
        u32 convexVersion = 0;
        u32 meshVersion = 0;
        motion_type motion = motion_type::STATIC;
        bool valid = false;
    };

    struct child_collider {
        part_load load = {};
        child_collider_plan plan = {};
        u64 signature = 0;
        collider_assets sources = {};
        JPH::BodyID sensorId = {};
        JPH::BodyID ownerId = {};
        part_geometry geometry = {};
        u8 failedWarning = 0;
        bool surfaceWarning = false;
        bool shearWarning = false;
        bool invalidWarning = false;
        bool dirty = false;
    };

    // Users include dormant parts with no owner. Only link and eligibility changes revive those.
    struct folder_path {
        ecs::entity parent = {};
        std::set<u64> users = {};
        math::transform local = {};
        motion_type motion = motion_type::STATIC;
    };

    struct compound_piece {
        ecs::entity entity = {};
        math::vec3 position = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        JPH::RefConst<JPH::Shape> shape = {};
        bool retired = false;
        std::vector<one_way_surface> surfaces = {};
    };

    struct compound_body {
        part_load load = {};
        part_geometry geometry = {};
        u8 failedWarning = 0;
        math::vec3 jointScale = math::vec3(1.0f);
        std::set<u64> children = {};   // Full handle order, independent of the order of edits.
        usize retired = 0;
        std::vector<compound_piece> pieces = {};  // The shape installed in Jolt, including the owner's own piece.
    };

    using part_table = std::map<u64, compound_body>;

    struct hit_part {
        ecs::entity entity = {};
        u32 order = 0;
        bool retired = false;
    };

    [[nodiscard]] hit_part part_of(const part_table &table, const JPH::Body &body, JPH::SubShapeID id) noexcept;

    struct contact_parts {
        const part_table &compounds;
        const std::map<u64, child_collider> &children;
        const JPH::BodyLockInterface &bodies;
        std::span<const body_record> records;
    };

    // Owned by this world and referenced only by bodies in suppressed pairs. Membership
    // changes on the owner thread outside Update. Solver jobs only read the pair table.
    class joint_filter final : public JPH::GroupFilter {
        private:
            std::unordered_map<u64, u32> mPairs = {};
            std::unordered_map<u32, u32> mUses = {};

        public:
            std::set<std::pair<u64, u64>> holders = {};    // endpoint -> live joint holders in id order
            std::unordered_map<u32, f32> angularCaps = {};  // original cap per dynamic hinge endpoint

            [[nodiscard]] bool CanCollide(const JPH::CollisionGroup &a, const JPH::CollisionGroup &b) const override;
            void exclude(JPH::Body &a, JPH::Body &b, bool add);
    };

    struct platform_record {
        ecs::entity holder = {};
        JPH::BodyID id = {};
        JPH::Vec3 linear = JPH::Vec3::sZero();
        JPH::Vec3 angular = JPH::Vec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
        JPH::RVec3 start = JPH::RVec3::sZero();
        bool character = false;
        u8 skip = 0;   // Rebase a teleport, plus the following stop for a one-step transform jump.
        bool departed = false;
        f32 sweepVertical = 0.0f;   // Speed used before applying the departure policy after the sweep.
        std::optional<math::vec3> stagedSurface = std::nullopt;  // Friction speed replaced by capsule motion.
        usize first = 0;
        usize end = 0;
    };

    struct platform_rider {
        JPH::BodyID id = {};
        usize platform = 0;
        JPH::Vec3 arm = JPH::Vec3::sZero();
        f32 upright = 0.0f;
        u64 support = 0;
        u32 baseShape = 0;
        u32 loadShape = 0;
        usize inner = 0;   // Platform carried by this load, index + 1, or zero for ordinary cargo.
    };

    struct joint_record {
        ecs::entity holder = {};
        joint authored = {};
        math::vec3 firstScale = math::vec3(1.0f);
        math::vec3 secondScale = math::vec3(1.0f);
        ecs::entity first = {};
        JPH::Ref<JPH::TwoBodyConstraint> constraint = {};
        math::vec3 pivot = math::vec3(0.0f);
        math::vec3 axis = math::vec3(0.0f);
        math::vec3 normal = math::vec3(0.0f);
        bool framed = false;
        bool checkFrame = false;
        bool removed = false;
        bool warned = false;
    };

    struct physics_world::state {
        /// <summary>
        /// Marker in rowOfEntity for an entity waiting in pendingCreate.
        /// </summary>
        static constexpr u32 PENDING_ROW = 0xFFFFFFFFu;

        /// <summary>
        /// Marker in rowOfEntity for a pendingCreate entry whose body components went away before the
        /// push that would have created it: the next flush drops the entry (no O(n) erase from the
        /// vector), and a component added again before then simply turns it back into PENDING_ROW.
        /// </summary>
        static constexpr u32 WITHDRAWN_ROW = 0xFFFFFFFEu;

        /// <summary>
        /// Marker in rowOfEntity for an entity whose components ask for a body that cannot be built from them
        /// as they are (code sweep F061): a rigid_body without a collider, or colliders none of which makes a
        /// shape (a mesh_collider on a DYNAMIC body, a convex or mesh collider without an asset, a shape Jolt
        /// refused). It is not in pendingCreate, so a push does nothing for it; 'parked' holds what it failed
        /// with, and what changes that puts it back in the list (mark_pending_create). An entity that waits
        /// for an asset to load or for room under a limit stays PENDING_ROW and is tried every push.
        /// </summary>
        static constexpr u32 PARKED_ROW = 0xFFFFFFFDu;

        /// <summary>
        /// True for the three markers above (an entry that has no row).
        /// </summary>
        [[nodiscard]] static constexpr bool is_marker(u32 rowIndex) noexcept {
            return rowIndex >= PARKED_ROW;
        }

        /// <summary>
        /// Entry of liveRowByEntityIndex for an entity index without a live row.
        /// </summary>
        static constexpr u32 NO_ROW = 0xFFFFFFFFu;

        /// <summary>
        /// Rows are grown in blocks of this many entries.
        /// </summary>
        static constexpr u32 ROW_BLOCK = 1024;

        /// <summary>
        /// Position / rotation difference a push treats as a teleport.
        /// </summary>
        static constexpr f32 TELEPORT_EPSILON = 1.0e-4f;

        /// <summary>
        /// Position tolerance of parented rows relative to the largest coordinate of the pull's
        /// local = parentWorld^-1 * world round trip, whose rounding grows with the distance from the origin
        /// (TELEPORT_EPSILON stays the floor). Root rows are written bit-exactly and keep the absolute one.
        /// </summary>
        static constexpr f32 TELEPORT_RELATIVE_EPSILON = 16.0f * std::numeric_limits<f32>::epsilon();

        /// <summary>
        /// The collider components: box, sphere, capsule, convex, mesh.
        /// </summary>
        static constexpr usize COLLIDER_KIND_COUNT = 5;

        physics_settings settings = {};
        // A snapshot builds the same shapes, but leaves diagnostics and simulation work to the live world.
        bool queryOnly = false;
        core::jobs::job_system *jobs = nullptr;
        std::thread::id ownerThread = {};

        // Jolt. The runtime guard is first so it is released last.
        jolt_runtime::guard runtime = {};
        jolt_job_system jobSystem = {};
        std::unique_ptr<jolt_temp_allocator> tempAllocator = nullptr;
        // tempAllocator->heap_requests() as the last step left it (code sweep F418)
        u64 scratchHeapRequestsSeen = 0;
        std::unique_ptr<jolt::layer_tables> layerTables = nullptr;
        std::unique_ptr<JPH::PhysicsSystem> physicsSystem = nullptr;
        one_way_filter oneWay = {};
        contact_collector contacts = {};
        activation_collector activation = {};
        std::unique_ptr<std::atomic<u8>[]> awake = nullptr;     // one flag per body index

        // ECS.
        ecs::world *world = nullptr;
        physics_component_ids ids = {};
        std::vector<ecs::observer_id> observers = {};
        std::map<u64, folder_path> folderPaths = {};
        std::optional<ecs::query> folderLinks = std::nullopt;
        std::optional<ecs::query> partChanges = std::nullopt;
        std::map<u64, child_collider> childColliders = {};
        std::vector<u64> changedChildren = {};
        std::vector<u64> emptyGroups = {};
        std::set<u64> invalidPlacements = {};
        std::set<u64> waitingOwners = {};
        std::set<u64> waitingParts = {};
        std::set<u64> waitingSensors = {};
        std::set<u64> retiredGroups = {};
        // Live Jolt owner ID (index and sequence) to the full ECS handle of each sensor.
        std::set<std::pair<u32, u64>> sensorsByOwner = {};
        std::map<u64, compound_body> compounds = {};
        std::vector<joint_record> joints = {};  // ordered by full holder id, empty until the first joint
        std::vector<platform_record> platforms = {};
        std::vector<platform_rider> platformLoads = {};
        std::vector<platform_rider> nestedLoads = {};
        std::vector<usize> platformOrder = {};
        std::vector<usize> riderSlots = {};     // slot + 1 by body index, zero when not in this walk
        JPH::Ref<joint_filter> connections = {};
        // interpolated_transform edits made outside a system
        std::unique_ptr<ecs::command_buffer> ownDeferred = nullptr;
        // Persistent queries (P15): a query caches its archetype matches, so building one per step would
        // allocate; these are built at attach and refreshed in place. pullQuery matches rigid_body +
        // interpolated_transform + local_transform; the change queries match rigid_body (or
        // character_controller) + local_transform with a changed filter over both.
        std::optional<ecs::query> pullQuery = std::nullopt;
        std::optional<ecs::query> bodyChangeQuery = std::nullopt;
        std::optional<ecs::query> characterChangeQuery = std::nullopt;
        // Code sweep F058: the chunks whose colliders, physics_material or local_transform were stamped. A
        // query asks for all of its 'with' components, so "any collider" takes one query per collider kind:
        // query k asks for kind k without the kinds before it (box, sphere, capsule, convex, mesh) being on,
        // which makes the five disjoint and visits a chunk once however many colliders its entities carry.
        std::array<std::optional<ecs::query>, COLLIDER_KIND_COUNT> colliderChangeQueries = {};

        // Records. rowOfEntity holds every entity the world knows (live rows and the three markers);
        // liveRowByEntityIndex is the pull's fast path to the same live rows: indexed by entity index,
        // generation-checked against the row's entity, grown in ROW_BLOCK entity-index steps by claim_row
        // (see the file comment) and cleared, never shrunk, by destroy_all_bodies.
        std::vector<body_record> records = {};
        core::flat_hash_map<ecs::entity, u32> rowOfEntity = {};
        std::vector<u32> liveRowByEntityIndex = {};
        std::vector<ecs::entity> pendingCreate = {};
        std::vector<ecs::entity> pendingScratch = {};
        // The PARKED_ROW entities and what each failed with. Nothing walks it in a push: an entry leaves when
        // its entity's components, a collider or motion type edit or an asset reload change what it holds.
        core::flat_hash_map<ecs::entity, parked_body> parked = {};
        core::flat_hash_map<ecs::entity, suspended_motion> suspended = {};
        // What first_dropped_request has answered for, one bit for each switched_off_part. The observers clear a
        // bit when its part is on again, so nobody looks here for an entity whose parts are on.
        core::flat_hash_map<ecs::entity, u32> toldOff = {};
        std::vector<ecs::entity> pendingRebuild = {};   // rows with dirty != NONE (the row is the truth)
        u32 liveRows = 0;                                // rows holding a body or character
        std::vector<body_command> commands = {};
        std::vector<body_command> commandsScratch = {};
        // Entities whose MOVE_KINEMATIC the last push applied, once each (the row's moveExpires flags say what
        // is left to zero). At most one per applied command, so it is reserved to maxQueuedCommands.
        std::vector<ecs::entity> kinematicMoves = {};
        // The entities whose move the running push has ended (expire_kinematic_moves), until the push knows
        // which of them got no new move or velocity and so stand still (settle_ended_moves, #348). Reserved
        // like kinematicMoves, with which it swaps.
        std::vector<ecs::entity> endedMoves = {};
        // #358: the entities whose rigid_body shows a velocity a STATIC body does not have
        // (note_frozen_velocity), for the next pull to write zero into. The push leaves them here because it
        // only reads rigid_body, and the pull finds no STATIC body on its own: its view is of the entities
        // that carry interpolated_transform.
        std::vector<ecs::entity> frozenVelocities = {};
        std::vector<JPH::BodyID> activateBatch = {};
        std::vector<JPH::BodyID> sleepBatch = {};
        // #348: where a solid body was taken away, moved, reshaped, made a trigger or put on another layer,
        // or where a kinematic one starts to move, since the bodies resting there were last woken
        // (wake_resting_bodies), and the bodies that pass found. Both are emptied by the pass; a push adds
        // at most a few entries for each body it changes. The step reuses wakeScratch only after
        // Jolt joins, with at most maxContactConstraints entries for lost dynamic supports (#361).
        std::vector<support_change> supportChanges = {};
        std::vector<JPH::BodyID> wakeScratch = {};
        // push_transforms is running: it wakes for all of its changes at once, at its end. A body destroyed
        // at any other time has its neighbours woken at once.
        bool pushRunning = false;
        shape_cache shapes = {};
        u32 characterCount = 0;
        // The rows the per-step row passes act on (code sweep F417), in row order, so those passes do not
        // look at every row: hierarchyRows holds the rows that follow a transform every push (one with a
        // scene::parent, or a body with movesWithTransform), characterRows the CHARACTER rows. A row that
        // enters or leaves a list only sets rowListsStale; refresh_row_lists then rebuilds both from the rows,
        // once, before the next pass. A step in which no such row changed looks at the listed rows only.
        std::vector<u32> hierarchyRows = {};
        std::vector<u32> characterRows = {};
        bool rowListsStale = false;
        // Rows with staticSensor set: static triggers, which Jolt counts among its active bodies and
        // active_body_count() does not (code sweep F408).
        u32 staticSensors = 0;

        // Contacts. activePairs holds the pairs whose ENTER was reported and whose EXIT was not yet; it never
        // holds more than pairTableCapacity entries, so it never grows after construction (P15).
        contact_pair_table activePairs = {};
        contact_phase contactPhase = contact_phase::IDLE;
        u32 pairTableCapacity = 0;
        // Counts the entries added to and taken out of activePairs (track_pair, untrack_pair): an iterator
        // found while it had another value may be stale.
        u32 pairTableEdits = 0;
        // Counts the collects: contact_pair_state::liveStamp is compared with it.
        u32 contactStamp = 0;
        u64 contactStepEnd = 0;   // completed fixed steps, including the one whose events are being collected
        bool retryKindChange = false;
        // A pair that is in contact may be missing from the table: its ADDED record was dropped, or its
        // ENTER found no room in the event buffer or the table. While this is set and the table has room,
        // the listener hands over the PERSISTED records of the pairs the table does not hold
        // (contactsPromoting, decided before each step); a step that did so and lost nothing clears it.
        bool contactsUntracked = false;
        bool contactsPromoting = false;
        // An EXIT found no room in the event buffer: the next collect looks at every pair of the table.
        bool contactSweepDue = false;
        // The events of this collect are no longer in the order sort_events gives.
        bool eventsUnordered = false;
        std::vector<contact_event> events = {};
        std::vector<u64> eventKeys = {};
        std::vector<u32> stayEventIndices = {};   // the STAY events of this collect, by index into events
        std::vector<contact_event> eventScratch = {};
        std::vector<raw_contact> rawMerged = {};
        std::vector<u64> sortKeys = {};
        std::vector<u64> sortScratchKeys = {};
        std::vector<u32> sortValues = {};
        std::vector<u32> sortScratchValues = {};
        std::vector<u64> pairScratch = {};
        std::vector<std::pair<ecs::entity, ecs::entity>> triggerStays = {};
        // synthesised for destroyed bodies, reported by the next collect (3.3)
        std::vector<contact_event> pendingExits = {};
        std::vector<u64> pendingExitKeys = {};
        // Bodies destroyed while they were part of contact pairs (code sweep F416). Their pairs leave the
        // table, each with its exit, in one pass over the table for all of them (flush_destroyed_pairs)
        // instead of one pass per body.
        std::vector<destroyed_body> destroyedBodies = {};

        // Bookkeeping.
        physics_stats stats = {};
        // Raised for the whole of push_transforms, step and pull_transforms: every mutation of the row
        // tables and of Jolt happens inside one of them, so a query from another thread (3.8) is refused
        // with STEP_IN_PROGRESS while any of them runs.
        std::atomic<bool> busy = false;
        math::vec3 gravity = math::vec3(0.0f);
        u64 sinceVersion = 0;
        u32 addedSinceOptimise = 0;
        bool bodyLimitLoggedThisStep = false;
        // An implicit static body replaced after the push's first flush (apply_motion_type).
        bool replacedInPush = false;
        warn_limiter commandQueueWarnings = {};
        warn_limiter contactBufferWarnings = {};
        warn_limiter triggerStayWarnings = {};
        bool staysCounted = false;
        warn_limiter updateErrorWarnings = {};
        warn_limiter eventBufferWarnings = {};
        warn_limiter scratchWarnings = {};

        state(const physics_settings &settings, core::jobs::job_system &jobs);
        ~state();

        state(const state &) = delete;
        state &operator=(const state &) = delete;

        /*---------------------------------------------------------------*/
        // Threads and rows (physics_world.cpp)

        [[nodiscard]] bool is_owner_thread() const noexcept;

        /// Queue the existing bodies on first attachment, including the parts under a grouping node.
        void queue_existing();

        /// <summary>
        /// Reads a component without stamping its chunk (the const world overload).
        /// </summary>
        template <typename ComponentType>
        [[nodiscard]] const ComponentType *read(ecs::entity target) const noexcept {
            return std::as_const(*world).get<ComponentType>(target);
        }

        /// <summary>
        /// A component for writing: stamps its chunk.
        /// </summary>
        template <typename ComponentType>
        [[nodiscard]] ComponentType *write(ecs::entity target) noexcept {
            return world->get<ComponentType>(target);
        }

        /// <summary>
        /// True for an entity that is off itself: disabled, or tagged as being under a disabled parent.
        /// </summary>
        [[nodiscard]] bool is_entity_off(ecs::entity target) const noexcept {
            return world->has_raw(target, ids.disabled) || world->has_raw(target, ids.inactive);
        }

        /// <summary>
        /// Reads a physics component as far as it counts: null when the entity does not have it, when it is
        /// switched off and when the entity is off. Never stamps.
        /// </summary>
        template <typename ComponentType>
        [[nodiscard]] const ComponentType *read_counting(ecs::entity target) const noexcept {
            return is_entity_off(target) ? nullptr : std::as_const(*world).get_enabled<ComponentType>(target);
        }

        /// <summary>
        /// A physics component for writing, null (and nothing stamped) where read_counting() gives null.
        /// </summary>
        template <typename ComponentType>
        [[nodiscard]] ComponentType *write_counting(ecs::entity target) noexcept {
            return read_counting<ComponentType>(target) != nullptr ? write<ComponentType>(target) : nullptr;
        }

        [[nodiscard]] const body_record *find_row(ecs::entity target) const noexcept;
        [[nodiscard]] body_record *find_row(ecs::entity target) noexcept;

        /// <summary>
        /// True when the entity has no body yet although its components ask for one: it waits in
        /// pendingCreate or is parked.
        /// </summary>
        [[nodiscard]] bool is_pending(ecs::entity target) const noexcept;
        [[nodiscard]] u32 sweep_shape(
          const cast_shape_desc &shape,
          const math::transform &start,
          const math::vec3 &direction,
          f32 maxDistance,
          const query_filter &filter,
          std::span<shape_cast_hit> out,
          bool closest
        ) const;

        [[nodiscard]] body_record *row_of_body(u32 bodyIdValue) noexcept;
        [[nodiscard]] const body_record *row_of_body(u32 bodyIdValue) const noexcept;
        [[nodiscard]] bool is_awake(const body_record &row) const noexcept;

        /// <summary>
        /// The kind of body the entity's components describe: the kind its row has once the next push has
        /// applied them. queue() refuses by this and not by the row, because that push applies a motion type
        /// written into rigid_body, and a rigid_body added to or taken from colliders, before it applies the
        /// commands: the row would refuse a force sent in the frame that makes a body dynamic.
        /// </summary>
        [[nodiscard]] command_target target_of_components(ecs::entity target) const noexcept;

        /// <summary>
        /// The kind of body a live row is.
        /// </summary>
        [[nodiscard]] static command_target target_of_row(const body_record &row) noexcept;

        /// <summary>
        /// Whether a command may be queued for its target: NO_BODY (NOT_A_CHARACTER for character_move) when
        /// the entity has no body and is not pending, WRONG_BODY_KIND (NOT_A_CHARACTER for character_move)
        /// when the body exists and command_applies says no for the kind its components describe. A pending
        /// entity has no kind yet and passes: the push drops its command, counted, if it does not apply.
        /// Reads ECS components, so owner thread only.
        /// </summary>
        [[nodiscard]] core::result<void> check_command_target(const body_command &command) const;

        /// <summary>
        /// Queues a command for the next push, or refuses it: WRONG_THREAD, INVALID_ARGUMENT (core) for a
        /// non-finite value, what check_command_target reports, COMMAND_QUEUE_FULL.
        /// </summary>
        [[nodiscard]] core::result<void> queue(body_command command);

        /*---------------------------------------------------------------*/
        // Bodies (physics_world_bodies.cpp)

        void install_observers();

        void track_joint(ecs::entity holder, bool switchedOff = false);
        void disconnect_joint(joint_record &link, bool wake, ecs::entity leaving = {});
        void suspend_joints(ecs::entity target);
        void wake_joint_partners(ecs::entity target);
        void refresh_angular_cap(ecs::entity target, JPH::Body &body);
        void release_joints(ecs::entity target, bool remove, bool checkFrame = false);
        void update_joint_shape(const body_record &row, const JPH::Shape &next);
        void push_joints();
        void track_platform(ecs::entity target, bool enabled);
        [[nodiscard]] platform_record *platform_of(ecs::entity target);
        void reset_platform(ecs::entity target, u8 steps = 1);
        void shift_platform_center(ecs::entity target, const support_state &before, const JPH::Shape &after);
        void gather_riders();
        [[nodiscard]] bool carry_riders(f32 fixedDeltaTime);
        void finish_platform_characters();
        void remove_observers();
        void on_component_added(ecs::entity target, ecs::component_id id, ecs::command_buffer &deferred);
        void on_component_removed(ecs::entity target, ecs::component_id id, ecs::command_buffer &deferred);
        void on_entity_destroyed(ecs::entity target, ecs::command_buffer &deferred);

        /// <summary>
        /// The part was on: the next request that is dropped because it is off is a first one again.
        /// </summary>
        void forget_told_off(ecs::entity target, switched_off_part part) noexcept;

        /// <summary>
        /// Forgets it for the entity itself when it has only one of the two tags: one that arrives switches off an
        /// entity that was on, and one that leaves switches it on.
        /// </summary>
        void forget_told_entity_off(ecs::entity target) noexcept;

        /// The entity was disabled, or a parent of it was: its body or character goes at once, as when its
        /// components are removed, and it waits for none.
        /// </summary>
        void on_entity_switched_off(ecs::entity target, ecs::command_buffer &deferred);
        void suspend_motion(const body_record &row, bool piecesChanged);
        void destroy_for_piece_change(const body_record &row, ecs::command_buffer *deferred);

        /// <summary>
        /// One of the two tags leaves the entity: the next push looks at what it has then. Not here, because the
        /// tag is still there, and the other one may stay or leave with the same command buffer.
        /// </summary>
        void on_entity_switched_on(ecs::entity target);

        // Only active child solids are included in their owner's Jolt shape.
        void track_child(ecs::entity target, ecs::component_id added);
        void watch_folder_path(ecs::entity target);
        void revisit_path(ecs::entity target);
        void check_folder_links(u64 since);
        void queue_child(u64 key, child_collider &child);
        void check_part_changes(u64 since);
        void remove_part(ecs::entity owner, u64 key);
        void resolve_children(ecs::command_buffer &deferred, u64 since);
        void change_owner(ecs::entity owner);
        void retire_child(ecs::entity target, ecs::command_buffer &deferred, ecs::component_id removed = {});
        void flush_retired();
        void connect_sensors();
        void disconnect_sensor(u64 key, child_collider &child);
        void disconnect_sensors(const body_record &row);
        [[nodiscard]] shape_build_result body_shape(const shape_build_input &input, bool creating);

        /// <summary>
        /// Puts the entity in pendingCreate: the next flush builds its body from its components. An entity
        /// that was withdrawn or parked is taken back; one that already waits or has a row is left as it is.
        /// </summary>
        void mark_pending_create(ecs::entity target);

        /// <summary>
        /// The entity's components no longer ask for a body: a waiting entry is dropped by the next flush, a
        /// parked one at once.
        /// </summary>
        void withdraw_pending(ecs::entity target);

        /// <summary>
        /// Takes the entity out of pendingCreate until what the build read changes (code sweep F061). Called
        /// by create_body, whose caller (the flush) then leaves the entity out of the list it carries over.
        /// Queues the removal of the entity's interpolated_transform (#349): scene propagation draws an
        /// entity that carries one from it alone, and without a body nothing writes it again. create_body
        /// adds it back with the body.
        /// </summary>
        void park(ecs::entity target, const shape_build_input &input, ecs::command_buffer &deferred);

        /// <summary>
        /// Puts a parked entity back in pendingCreate when its colliders or its motion type are no longer the
        /// ones it was parked with. Does nothing for an entity that is not parked.
        /// </summary>
        void retry_parked(ecs::entity target, const shape_build_input &colliders, motion_type motion);
        void mark_rebuild(ecs::entity target, record_dirty_flags flags);
        void flush_pending_creates(ecs::command_buffer &deferred);
        void apply_rebuilds(ecs::command_buffer &deferred);
        [[nodiscard]] bool create_body(ecs::entity target, ecs::command_buffer &deferred);
        /// <summary>
        /// Destroys the body or character of a row and frees the row. 'worldLivesOn' is false only for the
        /// teardown of destroy_all_bodies: there the body's contact pairs end without an EXIT event and no
        /// neighbour is woken, since every body goes.
        /// </summary>
        void destroy_body(u32 row, ecs::command_buffer *deferred, bool worldLivesOn);
        void destroy_all_bodies();

        /// <summary>
        /// What supports neighbours at this moment. The inner capsule of a character is solid too.
        /// The owner reads the body without a lock, outside PhysicsSystem::Update.
        /// </summary>
        [[nodiscard]] support_state support_state_of(const body_record &row) const noexcept;

        /// <summary>
        /// Notes that the body 'before' describes is leaving the place it is in (#348): removed, or a
        /// kinematic body that starts to move. A sleeping body is woken by Jolt only through a contact with
        /// a body that is awake, and no contact follows when what it rests on is gone.
        /// </summary>
        void note_support_gone(const support_state &before);

        /// <summary>
        /// Notes what a change to a body took from the bodies resting on it and put in the way of the ones
        /// asleep where it is now (#348): the space it left when it was solid, the space it takes up when it
        /// is solid, as one box when the two overlap. Nothing is noted when the body is as it was, nor for a
        /// body that was a trigger and still is one: nothing rests on a trigger.
        /// </summary>
        void note_support_change(const support_state &before, const support_state &after);

        /// <summary>
        /// Notes the space of a KINEMATIC body in the push in which it starts to move (#348); does nothing
        /// for any other row. 'linearSpeed' (m/s) and 'angularSpeed' (rad/s) are those the body is about to
        /// get, from a move or from the caller; a negative one leaves that half as it was. A body moves when
        /// a point of it is faster than twice pointVelocitySleepThreshold: slower than that, what rides on it
        /// can go calm, so its sleep timer may have run out, and it would fall asleep in the air when the body
        /// then leaves faster than it falls. What rides on a body that keeps going one way is not calm, so
        /// only the start is noted and a body that keeps moving costs the wake pass nothing. A body that
        /// shakes back and forth counts as moving too, although what rides on it can go calm: its drop is
        /// not noted (README, "Not covered"). Call it before the row's pose changes.
        /// </summary>
        void note_kinematic_start(body_record &row, f32 linearSpeed, f32 angularSpeed);

        /// <summary>
        /// Ends the push's look at the moves it ended: a body whose move was not followed by a new move or
        /// a velocity stands still from here on, so its next move is a start again.
        /// </summary>
        void settle_ended_moves();

        /// <summary>
        /// Wakes the DYNAMIC bodies within reach of a noted space that collide with the layer noted for it,
        /// then forgets the notes. The body a note is about is not woken for it. A body that is awake is
        /// woken too, which starts its sleep timer anew: one that is calm and awake only through what it
        /// rests on would fall asleep as soon as that is gone. One call wakes them in the order of their
        /// body ids, whatever order the changes and the broad phase gave, so a run repeats (P16). Nothing is
        /// allocated once the two lists have grown to the most a push changes.
        /// </summary>
        void wake_resting_bodies();

        /// <summary>
        /// After Update joins, restart sleep timers of bodies left behind by a departing dynamic
        /// support. No contact callback may inspect a removed pair's bodies.
        /// </summary>
        void wake_after_separation(std::span<const u64> pairs);

        /// <summary>
        /// Wake every body in wakeScratch once, in body ID order, then empty it.
        /// </summary>
        void activate_wake_list();

        /// <summary>
        /// Wakes one body whose own state changed so that it may have to move (#348). A body that is awake
        /// has its sleep timer started anew.
        /// </summary>
        void wake_body(const JPH::BodyID &bodyId);

        /// <summary>
        /// Wakes every DYNAMIC body, in the order of their body ids: for a change that reaches all of them
        /// (a new gravity).
        /// </summary>
        void wake_dynamic_bodies(physics_layer_mask layers = physics_layer_mask::all());
        [[nodiscard]] body_record &claim_row(const JPH::BodyID &bodyId, ecs::entity target);
        [[nodiscard]] shape_build_input gather_colliders(
          ecs::entity target,
          motion_type motion,
          const math::vec3 &scale
        ) const;
        void apply_body_properties(body_record &row, const rigid_body &body);
        void apply_mass_properties(body_record &row, const rigid_body &body);
        void apply_motion_type(body_record &row, const rigid_body &body, ecs::command_buffer &deferred);

        /// <summary>
        /// Brings the Jolt body of a BODY row in line with row.motion and row.isTrigger: the sensor flag,
        /// mCollideKinematicVsNonDynamic (kinematic triggers only) and the motion type, which is the row's
        /// except for a static trigger: that one is a kinematic sensor in Jolt, active and without velocity,
        /// so it keeps seeing bodies that fall asleep inside it (code sweep F408). A body that becomes static
        /// is put to sleep, one that starts to move is woken, any other keeps its sleep state. Updates
        /// row.staticSensor and the staticSensors count.
        /// Returns false, with the body untouched, when the row asks for a moving Jolt body and the body was
        /// created without motion properties (an implicit static body that was no trigger): the caller
        /// replaces the body.
        /// </summary>
        [[nodiscard]] bool sync_jolt_motion(body_record &row);
        void add_interpolated(ecs::entity target, ecs::command_buffer &deferred);

        /// <summary>
        /// Queues the removal of the entity's interpolated_transform, and nothing when it has none, so it may
        /// be asked at every push. An entity that goes on waiting for a body or a character (an asset that is
        /// not loaded, a limit) may not carry the component (#349), for the reason given at park():
        /// create_body and create_character call this where they return without one, whatever motion type
        /// was asked for, and add the component back with the body.
        /// </summary>
        void remove_interpolated(ecs::entity target, ecs::command_buffer &deferred);

        /// <summary>
        /// Queues the removal of every interpolated_transform physics added (detach).
        /// </summary>
        void queue_interpolated_removals(ecs::command_buffer &deferred);
        [[nodiscard]] std::optional<math::transform> compose_world_pose(ecs::entity target);

        /// <summary>
        /// True when a parent of the entity is disabled. An entity in the scene's hierarchy has the inactive tag
        /// then. The children of a prefab that a script made while it went over a query get theirs only when the
        /// frame links the hierarchy, after its fixed steps.
        /// </summary>
        [[nodiscard]] bool has_disabled_parent(ecs::entity target) const noexcept;
        [[nodiscard]] u8 resolve_layer(ecs::entity target, u8 requested) const;

        /*---------------------------------------------------------------*/
        // Characters (physics_world_characters.cpp)

        [[nodiscard]] bool create_character(
          ecs::entity target,
          const character_controller &controller,
          const math::transform &pose,
          ecs::command_buffer &deferred
        );
        void rebuild_character(body_record &row, const character_controller &controller);
        void step_characters(f32 fixedDeltaTime);
        void pull_characters();

        /*---------------------------------------------------------------*/
        // Sync (physics_world_sync.cpp)

        /// <summary>
        /// Finds the collider and physics_material edits made since 'since' (code sweep F058) and marks their
        /// rows for a SHAPE or PROPERTIES rebuild, which apply_rebuilds then makes in the same push. A stamped
        /// column says a chunk was written, not which row, so each row of a stamped chunk is compared against
        /// what its body was built from (body_record::colliderSignature, body_record::surface): only a row
        /// that differs is rebuilt. Also where a body made of colliders alone follows its local_transform: no
        /// other query sees a chunk without a rigid_body.
        /// </summary>
        void push_collider_changes(u64 since);

        /// <summary>
        /// Diffs the rigid_body and character_controller rows of the chunks stamped since 'since' against
        /// their mirrors and applies what changed; a root row's pose and scale follow its local_transform.
        /// </summary>
        void push_changed_components(ecs::command_buffer &deferred, u64 since);

        /// <summary>
        /// What a root BODY row takes from its local_transform: a pose that differs from the last pulled one
        /// teleports the body, a new scale marks its shape for a rebuild. Not for the rows push_hierarchy_rows
        /// re-poses every step (parented ones, kinematic ones that follow their transform).
        /// </summary>
        void follow_root_transform(body_record &row);
        void push_hierarchy_rows(f32 fixedDeltaTime);
        void apply_commands(f32 fixedDeltaTime);

        /// <summary>
        /// After a step: when it needed more scratch memory than tempAllocatorBytes, counts the requests that
        /// came from the heap in stats.tempAllocatorOverflows and says so in a WARN (code sweep F418).
        /// </summary>
        void report_scratch_overflow();

        /// <summary>
        /// True when the row belongs in hierarchyRows / characterRows.
        /// </summary>
        [[nodiscard]] static bool follows_hierarchy(const body_record &row) noexcept {
            return !row.is_free() && (row.hasParent || (row.kind == record_kind::BODY && row.movesWithTransform));
        }
        [[nodiscard]] static bool is_character_row(const body_record &row) noexcept {
            return !row.is_free() && row.kind == record_kind::CHARACTER;
        }

        /// <summary>
        /// Marks the row lists stale when 'row' is in one of them. Called while the row still has, or once it
        /// has, the fields that put it there: before it is destroyed or loses them, after it is created or
        /// gains them. A plain body never marks them.
        /// </summary>
        void listed_row_changed(const body_record &row) noexcept {
            rowListsStale = rowListsStale || follows_hierarchy(row) || is_character_row(row);
        }

        /// <summary>
        /// Rebuilds hierarchyRows and characterRows from the rows when they are stale. Allocates nothing: both
        /// are reserved with the rows. Called at the start of each pass that walks one of them.
        /// </summary>
        void refresh_row_lists();

        /// <summary>
        /// Ends the moves of the last push's MOVE_KINEMATIC commands (L-hands-1). Jolt's MoveKinematic sets
        /// the velocity that reaches the pose in one step and keeps it, so without this the body would go on
        /// past the pose on every later step: the move promises one step. Runs after push_changed_components
        /// and before apply_commands, so a velocity written into rigid_body or queued since the move, and a new
        /// move, win over the zero. A body made dynamic since the move is not zeroed: it keeps its velocity.
        /// </summary>
        void expire_kinematic_moves();

        /// <summary>
        /// The commands a character takes (apply_commands has checked command_applies): the desired velocity
        /// of character_move, a teleport, and wake / sleep, which do nothing.
        /// </summary>
        void apply_character_command(body_record &row, const body_command &command);

        /// <summary>
        /// Moves a body or character to the pose at once (SetPositionAndRotation), records it as the
        /// last pulled pose and resets the interpolated pose so nothing interpolates across the jump.
        /// 'positionChanged' says whether the position is a new one or only the rotation: a character that
        /// was only turned is not repositioned (reposition_character), so its ground goes on carrying it.
        /// </summary>
        void teleport_row(body_record &row, const math::transform &pose, bool positionChanged);

        /// <summary>
        /// Puts a character (row.character is not null) at the pose and ends what the ground carried it with:
        /// carriedVelocity is cleared and the step that follows adds no horizontal ground velocity (code sweep
        /// F421; the vertical rule of that step still reads the ground the character left). Both teleports of
        /// a character go through here: the teleport command and a new position written into its
        /// local_transform, which is also how a character parented to a moving entity follows its parent. A
        /// rotation alone written into local_transform does not (teleport_row).
        /// </summary>
        void reposition_character(body_record &row, const math::vec3 &position, const math::quat &rotation);

        /// <summary>
        /// Writes a world pose into the entity's local_transform: as is for a root, relative to the
        /// parent's composed pose otherwise (the serial tail of 3.7). Scale is left untouched.
        /// </summary>
        void write_local_pose(ecs::entity target, const math::transform &worldPose);
        void pull_chunk(ecs::chunk_view &chunk);
        void pull_parented_rows();

        /// <summary>
        /// Called when a STATIC row's mirror was set from its component (#358). A STATIC body has no
        /// velocity, so one the component shows is taken out of the mirror, which then says what the body
        /// has, and the entity is noted for the next pull. A velocity written with a later change from
        /// STATIC so differs from the mirror and reaches the body, also when it is the one the component
        /// showed all along.
        /// </summary>
        void note_frozen_velocity(body_record &row);

        /// <summary>
        /// The pull's part of note_frozen_velocity: writes zero into the velocities of the noted entities
        /// whose body is still STATIC. One that moves again is left to the pull's own pass.
        /// </summary>
        void clear_frozen_velocities();

        /*---------------------------------------------------------------*/
        // Contacts (physics_world_contacts.cpp)

        void collect_events();

        /// <summary>
        /// Puts the records [first, last) of one body pair, as sortValues lists them, in order where two or
        /// more are of the same sub-shape pair: by rank, kind and values (ranks_before). The two sorts of
        /// collect_events leave such records in the order the threads recorded them. An event takes its point
        /// and normal from the first of them and its impulse from their sum, so without this the events of a
        /// step differed between runs (#349).
        /// </summary>
        void order_repeated_records(usize first, usize last);

        /// <summary>
        /// Every insertion into the pair table and every removal from it: they keep the rows'
        /// activePairCount (code sweep F416). A body without a row (destroyed) has no count to keep.
        /// </summary>
        void track_pair(u64 key, const contact_pair_state &pairState);
        void untrack_pair(u64 key);

        /// <summary>
        /// Called for a body that is being destroyed: when it is part of contact pairs it is noted, and
        /// flush_destroyed_pairs ends them. O(1).
        /// </summary>
        void synthesise_exits(const body_record &row);

        /// <summary>
        /// Ends the pairs of the bodies destroyed since the last call: each leaves the table and gets its
        /// exit in pendingExits, in order of pair key. One pass over the table however many bodies were
        /// destroyed. Runs before anything reads the table for a step (step) and for its events
        /// (collect_events).
        /// </summary>
        void flush_destroyed_pairs();

        /// <summary>
        /// Appends a STAY, or drops and counts it when the buffer is full.
        /// </summary>
        void emit_stay(const contact_event &event, u64 key);

        /// <summary>
        /// Makes room for 'count' ENTER or EXIT events, which come before every STAY: when the buffer is full,
        /// STAY events of this collect give way (dropped and counted). False when there are not enough of
        /// them; the caller then leaves the pair as it is and a later collect reports the transition.
        /// </summary>
        [[nodiscard]] bool reserve_transitions(u32 count);

        /// <summary>
        /// Appends an ENTER or EXIT into room reserve_transitions made.
        /// </summary>
        void emit_transition(const contact_event &event, u64 key);

        /// <summary>
        /// Reports the exits synthesised for destroyed bodies; the ones that find no room wait for the next
        /// collect.
        /// </summary>
        void emit_pending_exits();

        /// <summary>
        /// True when the two bodies had a contact at the end of the last update, as Jolt's contact cache
        /// says. The cache does not link a contact that continuous collision detection alone found to its
        /// body pair, so with one collision step a live record of the update ('liveRecord': an ADDED or
        /// PERSISTED of the pair) answers first: a manifold reported in the update's only step is there
        /// at its end.
        /// </summary>
        [[nodiscard]] bool contact_is_live(u32 bodyA, u32 bodyB, bool liveRecord) const;

        /// <summary>
        /// Checks every pair of the table against Jolt (code sweep F063): the pairs that are no longer in
        /// contact get their EXIT and leave the table. With 'countsSuspect' (this step dropped ADDED or
        /// REMOVED records) the pairs that stay are marked approximate. Walks the whole table, which costs
        /// its capacity and not the pairs it holds, so it only runs after a step that lost a transition
        /// record or an EXIT.
        /// </summary>
        void sweep_pairs(bool countsSuspect);
        void sort_events();
    };
}
