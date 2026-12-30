#pragma once

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/scene.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Play-mode persist (docs/design/04_editor.md D16, 3.13). While playing or paused a user or a protocol client pins a
// field, a whole component or a whole entity; play.stop reads the pinned values before the snapshot restore and
// applies them after it as one undo entry, "Persist from play (N)". Pins are UI state like the selection: not
// undoable, cleared at play.start and after play.stop, never saved. The play_controller owns the list (main thread
// only) and announces every change with the persist.changed event.
//
// Deduplication: an ENTITY pin covers the COMPONENT and FIELD pins of its entity (and with children every pin on
// its subtree), a COMPONENT pin covers the FIELD pins inside it and a FIELD pin the FIELD pins below its path. A pin
// a wider one already covers changes nothing; a wider pin replaces the narrower ones, and unpinning it does not
// bring them back. A FIELD or COMPONENT pin on an entity created during play is promoted to ENTITY (the value has no
// entity to land on after the restore otherwise), and a FIELD pin inside a component the entity did not have before
// play to COMPONENT, for the same reason.

namespace conjure::scene {
    struct scene_records;
    struct scene_snapshot;
}

namespace conjure::editor {

    class editor_context;

    /// <summary>
    /// What a pin keeps.
    /// </summary>
    enum class persist_scope : u8 {
        FIELD = 0,      // one property path inside one component ("transform.position", "script.scripts[0].fields.x")
        COMPONENT,      // one whole component
        ENTITY          // every component, the name, the enabled state and the parent; the subtree with `children`
    };

    /// <summary>
    /// The wire name of a scope ("field", "component", "entity").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(persist_scope scope) noexcept;

    /// <summary>
    /// One pin.
    /// </summary>
    struct CONJURE_API persist_entry {
        core::uuid entity = {};                         // scene guid (D5)
        persist_scope scope = persist_scope::FIELD;
        std::string component = "";                     // registered name; empty for ENTITY
        std::string path = "";                          // FIELD only: the property path, the registered name first
        std::string pointer = "";                       // FIELD only: the JSON pointer of the path in the component
        bool children = false;                          // ENTITY only: the subtree as well
        u32 clientId = 0;                               // who pinned it (0 = the UI)
        u64 pinnedAtFrame = 0;                          // the engine frame of the pin
        std::optional<u8> playIndex = {};               // script entry at Play start, if there was one
        std::string scriptName = {};                    // retained even after the last instance is gone
        std::string scriptOwner = {};                   // fallback for a destroyed object

        u64 scriptIdentity = 0;                         // nonzero also for a Play-only attachment
        ecs::entity pinnedObject = {};                  // a kept object survives a change of root owner
        scene::scene_id level = {};                     // transient, compared by file or asset on a reload

        /// <summary>A script field with no counterpart at Play start, even if the slot held the same class.</summary>
        [[nodiscard]] bool play_only_script() const noexcept {
            return scriptIdentity != 0 && !playIndex;
        }

        /// <summary>The path in the snapshot, before Play moved or removed neighbouring scripts.</summary>
        [[nodiscard]] persist_entry at_start() const;

        [[nodiscard]] bool operator==(const persist_entry &) const = default;
    };

    /// <summary>
    /// The wire form of a pin: {entity, scope, component, path, children, clientId, pinnedAtFrame}.
    /// </summary>
    [[nodiscard]] CONJURE_API core::json::document to_json(const persist_entry &entry);

    /// <summary>
    /// The script whose section the pin keeps, or nothing for an individual field or another component.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<u32> pinned_script(const persist_entry &entry) noexcept;

    /// <summary>
    /// True when the pin keeps a place of its own entity, by the list's rules: 'component' is the registered name
    /// ("" = the entity as a whole) and 'pointer' the place inside it ("" = all of it). An ENTITY pin keeps every place
    /// of its entity; a COMPONENT pin every place of its component; a FIELD pin the places within its pointer, so a
    /// whole component is kept only by a COMPONENT or an ENTITY pin and the entity as a whole only by an ENTITY pin. A
    /// place of another entity is false: what a children pin keeps below its entity depends on the tree, which the
    /// caller walks.
    /// </summary>
    [[nodiscard]] CONJURE_API bool persist_covers(
      const persist_entry &entry,
      const core::uuid &entity,
      std::string_view component,
      std::string_view pointer,
      u64 scriptIdentity = 0
    ) noexcept;

    /// <summary>
    /// What play.persist asks for: no component and no path is ENTITY, a component without a path COMPONENT, a path
    /// FIELD (the component then is the path's first segment; one given as well must name the same type).
    /// </summary>
    struct persist_request {
        ecs::entity entity = {};
        std::string component = "";                     // a type name as component.add takes it
        std::string path = "";                          // a property path as component.set takes it
        bool children = false;                          // ENTITY only
        u32 clientId = 0;
    };

    /// <summary>
    /// What pin() did.
    /// </summary>
    struct persist_pin_result {
        persist_entry entry = {};                       // the pin that now covers the request
        bool added = false;                             // false: an existing pin already covered it, nothing changed
        bool promoted = false;                          // the request was widened (play-created entity, new component)
        usize subsumed = 0;                             // narrower pins the new one replaced
    };

    /// <summary>
    /// What play.unpersist asks for: all without an entity removes every pin, all with an entity every pin on it;
    /// otherwise the entity's ENTITY, COMPONENT or FIELD pin as for persist_request.
    /// </summary>
    struct persist_unpin_request {
        std::optional<core::uuid> entity = std::nullopt;
        std::string component = "";
        std::string path = "";
        bool all = false;
    };

    /// <summary>
    /// One pin play.stop did not apply.
    /// </summary>
    struct persist_skip {
        core::uuid entity = {};
        std::string component = "";
        std::string path = "";
        // ENTITY_DESTROYED, COMPONENT_REMOVED, PATH_NOT_FOUND, REFERENCE_NOT_PERSISTED, RESTORE_FAILED, or the error
        // code of the command that failed when the value was applied.
        std::string reason = "";
        std::string message = "";
    };

    /// <summary>
    /// The outcome of the pins at play.stop.
    /// </summary>
    struct CONJURE_API persist_report {
        usize applied = 0;                              // pins whose value is in the scene after the stop
        std::vector<persist_skip> skipped = {};
        std::string undoLabel = "";                     // "" when nothing was pushed

        /// <summary>
        /// {applied, skipped:[{entity, component, path, reason, message}], undoLabel}: the persist.applied event and
        /// the matching members of the play.stop result.
        /// </summary>
        [[nodiscard]] core::json::document to_json() const;
    };

    /// <summary>
    /// An entity reference inside a captured component value.
    /// </summary>
    struct persist_reference {
        std::string pointer = "";                       // where in the value
        core::uuid guid = {};                           // the referenced entity (null: one without a guid)
    };

    /// <summary>
    /// One component as play.stop read it. A reflected component is in the protocol form (entity references are guid
    /// strings, resolved again when the value is written). A component whose serializer owns its form (the script
    /// component) holds the packed entity ids of the play session: 'retarget' is set, and the value is written with
    /// its references as component.set / add entityRefs, which rewrite them to the entities that carry their guids
    /// each time the command runs (the apply and every redo).
    /// </summary>
    struct persist_value {
        std::string component = "";                     // registered name
        core::json::document value = {};
        std::vector<persist_reference> references = {};
        bool retarget = false;
        std::optional<bool> enabled = std::nullopt;      // own switch of a whole component or one script section
    };

    /// <summary>
    /// One entity an ENTITY pin keeps: the entity, or with children each entity of its subtree at the stop.
    /// </summary>
    struct persist_member {
        core::uuid guid = {};
        core::uuid parent = {};                         // null: a scene root
        u32 index = 0;                                  // position among its siblings at the stop
        bool enabled = true;
        bool inSnapshot = true;                         // false: created during play, restored from 'archive'
        core::json::document archive = {};              // created during play: the entity alone in the prefab format
        std::vector<persist_value> components = {};     // every editable component but guid, parent and disabled
    };

    /// <summary>
    /// What capture() read for one pin.
    /// </summary>
    struct persist_captured_entry {
        persist_entry entry = {};
        std::vector<persist_entry> covered = {};        // pins inside a children pin's subtree at the stop
        std::vector<persist_member> members = {};       // ENTITY: the entity, then its subtree in pre-order
        std::vector<core::uuid> removedDescendants = {};    // ENTITY children: snapshot descendants gone in play
        persist_value value = {};                       // COMPONENT and FIELD: the whole component
        usize order = 0;                                // the entity's pre-order position at the stop
    };

    /// <summary>
    /// The pinned values read at play.stop, in the order apply() takes them (ENTITY in hierarchy order, then
    /// COMPONENT, then FIELD), and the pins that could not be read.
    /// </summary>
    struct persist_capture {
        std::vector<persist_captured_entry> entries = {};
        std::vector<persist_skip> skipped = {};
    };

    class CONJURE_API persist_list {
        public:
            /// <summary>
            /// The undo label of the applied pins; {} is their number.
            /// </summary>
            static constexpr std::string_view UNDO_LABEL_FORMAT = "Persist from play ({})";

        private:
            struct level_source {
                scene::scene_id id = {};
                core::uuid asset = {};
                std::string path = {};
            };

            std::vector<persist_entry> mEntries = {};
            std::vector<persist_entry> mRemovedScripts = {};
            std::vector<persist_entry> mDisplaced = {};
            std::vector<level_source> mLevels = {};
            std::optional<u64> mStructure = {};
            std::optional<u64> mScriptRevision = {};
            u64 mVersion = 0;

            friend class play_controller;
            void remember_levels(editor_context &context, const scene::scene_records &records);
            [[nodiscard]] scene::scene_id level_of(editor_context &context, ecs::entity target);
            [[nodiscard]] bool same_level(editor_context &context, scene::scene_id a, scene::scene_id b) const;
            void check_destinations(editor_context &context, const scene::scene_snapshot &snapshot);
            void follow_pins(editor_context &context);

        public:
            persist_list();
            ~persist_list();

            persist_list(const persist_list &) = delete;
            persist_list &operator=(const persist_list &) = delete;
            persist_list(persist_list &&) noexcept = default;
            persist_list &operator=(persist_list &&) noexcept = default;

        public:
            /// <summary>
            /// Validates and adds a pin. WRONG_PLAY_STATE while editing, ENTITY_NOT_FOUND for a dead entity, the path
            /// errors of component.set (INVALID_ARGS, TYPE_NOT_FOUND, PATH_NOT_FOUND, also for a path the component's
            /// JSON does not have), COMPONENT_NOT_FOUND when the entity lacks the component, INVALID_ARGS for children
            /// on a COMPONENT or FIELD pin, a path and a component that disagree, and the guid, parent and disabled
            /// components (an ENTITY pin keeps the last two). 'snapshot' tells play-created entities and components
            /// (promotion); null promotes nothing. Gives the entity a guid when it has none.
            /// </summary>
            [[nodiscard]] core::result<persist_pin_result> pin(
              editor_context &context,
              const scene::scene_snapshot *snapshot,
              const persist_request &request
            );

            /// <summary>
            /// Removes the pins the request names (persist_unpin_request) and answers how many; 0 when none matched.
            /// INVALID_ARGS without an entity and without all, for all with a component or a path, and for a path and
            /// a component that disagree; the path errors of component.set.
            /// </summary>
            [[nodiscard]] core::result<usize> unpin(editor_context &context, const persist_unpin_request &request);

            /// <summary>
            /// Removes every pin; true when there was one.
            /// </summary>
            bool clear() noexcept;

            [[nodiscard]] std::span<const persist_entry> entries() const noexcept {
                return mEntries;
            }

            [[nodiscard]] bool empty() const noexcept {
                return mEntries.empty();
            }

            [[nodiscard]] usize size() const noexcept {
                return mEntries.size();
            }

            /// <summary>
            /// Moves on every change of the list, so a UI cache (hierarchy markers, the Persist panel) can tell when to
            /// rebuild without comparing the entries.
            /// </summary>
            [[nodiscard]] u64 version() const noexcept {
                return mVersion;
            }

            /// <summary>
            /// True when a pin names the entity (any scope; a children pin covers only its own entity here).
            /// </summary>
            [[nodiscard]] bool is_pinned(const core::uuid &entity) const noexcept;

            /// <summary>
            /// Reads every pinned value from the playing scene: ENTITY first, in hierarchy order, then COMPONENT, then
            /// FIELD. It changes nothing in the scene but the guid of a play-created entity an ENTITY pin keeps when
            /// it has none (the restore throws the play scene away). A pin is skipped with a reason, never dropped: its
            /// entity is gone (ENTITY_DESTROYED), its component is (COMPONENT_REMOVED), its path no longer resolves
            /// (PATH_NOT_FOUND), or a value names an entity that will not exist after the restore: one created during
            /// play that no ENTITY pin keeps (REFERENCE_NOT_PERSISTED). Pins inside the subtree a children pin keeps at
            /// the stop are applied with it. Runs before the script runtime leaves play mode, whose OnDestroy calls may
            /// change the scene.
            /// </summary>
            [[nodiscard]] persist_capture capture(editor_context &context, const scene::scene_snapshot &snapshot) const;

            /// <summary>
            /// Applies captured values after the restore and the undo thaw, as one undo entry labelled
            /// UNDO_LABEL_FORMAT pushed past any open transaction. Each pin is all or nothing: a pin whose commands
            /// fail is rolled back and reported with the command's error code, and the others still apply. When the
            /// failed pin restores entities created during play, every step is taken back and the apply starts over
            /// without it, so a pin whose values name those entities is reported with REFERENCE_NOT_PERSISTED instead
            /// of keeping a reference to an entity that is gone. Every ENTITY pin places its entities before a children
            /// pin destroys what play destroyed below it, so the destroy never takes an entity another pin placed
            /// elsewhere; a pin whose entity it takes anyway (one with no parent of the stop to go to) is reported with
            /// ENTITY_NOT_FOUND. Only existing commands run (component.set / add /
            /// remove, entity.restore / set_parent / set_enabled / destroy), so redo replays what happened: the script
            /// component's packed entity ids travel with their guids (component.set / add entityRefs) and land on the
            /// entities the redo restores. A value already in place costs no command. Nothing is pushed when no
            /// command ran.
            /// </summary>
            [[nodiscard]] static persist_report apply(editor_context &context, const persist_capture &captured);

            /// <summary>
            /// The report of captured values that could not be applied because the snapshot restore failed: every pin
            /// skipped with RESTORE_FAILED (or its capture reason).
            /// </summary>
            [[nodiscard]] static persist_report drop(const persist_capture &captured, std::string_view message);
    };
}
